#pragma once
// Adapted from this project's V3-DaySleep-01 monitor_usb.h. The recorder
// publishes copies only. Never let a slow or absent host stall the sampler.
#include <Arduino.h>
#include <atomic>
#include <cstring>

#if !ARDUINO_USB_MODE && SOC_USB_OTG_SUPPORTED && CONFIG_TINYUSB_AUDIO_ENABLED
#define V1USB_MIC 1
#include <USB.h>
#include <USBCDC.h>
#include "USBAudioCard.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#else
#define V1USB_MIC 0
#endif

#if V1USB_MIC && (ARDUINO_USB_MSC_ON_BOOT || ARDUINO_USB_DFU_ON_BOOT)
#error "V1 requires USB MSC and DFU on boot disabled."
#endif

// Only a manually started USB stack can choose an exclusive MSC-only boot.
// Auto-CDC builds retain serial and microphone, without !export.
#if V1USB_MIC && !ARDUINO_USB_CDC_ON_BOOT && CONFIG_TINYUSB_MSC_ENABLED
#define V1USB_CAN_EXPORT 1
#include "V1SDExport.h"
#else
#define V1USB_CAN_EXPORT 0
#endif

#if V1USB_MIC && !ARDUINO_USB_CDC_ON_BOOT
namespace V1USB {
inline USBCDC& console(){static USBCDC port(0); return port;}
}
#ifdef Serial
#undef Serial
#endif
#define Serial (V1USB::console())
#endif

namespace V1USB {
constexpr bool exportSupported(){return V1USB_CAN_EXPORT != 0;}
constexpr bool micSupported(){return V1USB_MIC != 0;}
static bool recovery=false;
inline bool exporting(){return recovery;}

// Call after SPI.begin and chip deselect, before any filesystem, serial,
// microphone or worker initialisation. A failed export also parks until reset.
inline bool exportBoot(uint8_t cs){
#if V1USB_CAN_EXPORT
  if(recovery)return true;
  if(V1SDExport::consumeBootRequest()){
    recovery=true;
    if(!V1SDExport::openRaw(cs,SPI) || !USB.begin())V1SDExport::requestExit();
  }
#else
  (void)cs;
#endif
  return recovery;
}
inline void exportLoop(){
#if V1USB_CAN_EXPORT
  if(recovery)V1SDExport::serviceParked();
#endif
  delay(20);
}

#if V1USB_MIC
// ESPUSB::operator bool reports a configured host. It stays true through
// selective suspend, even without an open CDC console or microphone client.
inline bool mounted(){return !recovery && bool(USB);}
inline bool holdAwake(){return mounted();}
namespace Audio {
constexpr unsigned rate=192000;
constexpr size_t chunk=512;
struct Block { uint32_t generation; uint16_t count; int16_t pcm[chunk]; };
#if ARDUINO_USB_CDC_ON_BOOT
// USB.begin() runs before setup in the auto-CDC compatibility build.
static USBAudioCard card(rate,UAC_BPS_16,UAC_SPK_NONE,UAC_MIC_MONO);
inline USBAudioCard& mic(){return card;}
#else
inline USBAudioCard& mic(){
  static USBAudioCard card(rate,UAC_BPS_16,UAC_SPK_NONE,UAC_MIC_MONO);
  return card;
}
#endif
static QueueHandle_t queue=nullptr;
static std::atomic<bool> ready{false},enabled{false},muted{false},suspended{false};
static std::atomic<uint32_t> epoch{0},lost{0},sent{0},discarded{0};
static std::atomic<uint32_t> opens{0},offered{0},writes{0},zeroWrites{0};
inline void event(void*,esp_event_base_t base,int32_t id,void *value){
  if(base==ARDUINO_USB_AUDIO_CARD_EVENTS && value){
    const auto *v=static_cast<const arduino_usb_audio_card_event_data_t*>(value);
    if(id==ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT &&
       v->interface_enable.interface==UAC_INTERFACE_MIC){
      const bool on=v->interface_enable.enable;
      if(!enabled.exchange(on) && on)++opens;
      ++epoch;
    }else if(id==ARDUINO_USB_AUDIO_CARD_MUTE_EVENT){
      muted=v->mute.muted;
      ++epoch;
    }
  }else if(base==ARDUINO_USB_EVENTS){
    if(id==ARDUINO_USB_STOPPED_EVENT)enabled=false;
    suspended=id==ARDUINO_USB_SUSPEND_EVENT;
    ++epoch;
  }
}
inline bool streaming(){return ready.load() && enabled.load() && !suspended.load() && mounted();}
inline void sendTask(void*){
  Block b;
  for(;;){
    if(xQueueReceive(queue,&b,portMAX_DELAY)!=pdTRUE)continue;
    if(muted.load())std::memset(b.pcm,0,sizeof b.pcm);
    const unsigned total=unsigned(b.count)*sizeof(int16_t);
    unsigned pos=0;
    while(pos<total && streaming() && b.generation==epoch.load()){
      const auto n=mic().write(reinterpret_cast<uint8_t*>(b.pcm)+pos,uint16_t(total-pos));
      if(!n){++zeroWrites;vTaskDelay(1);continue;}
      ++writes;
      pos+=n;
      sent+=n;
    }
    discarded+=total-pos; // bytes retired after the host changed stream state
  }
}
} // namespace Audio

inline bool begin(){
  if(recovery)return false;
  if(Audio::ready.load())return true;
  Serial.enableReboot(false);
  Serial.begin(115200);
  Audio::mic().onEvent(Audio::event);
  USB.onEvent(Audio::event);
  const bool audioOK=Audio::mic().begin();
  if(!USB.begin() || !audioOK)return false; // still start the console on audio failure
  Audio::queue=xQueueCreate(8,sizeof(Audio::Block));
  if(!Audio::queue)return false;
  if(xTaskCreatePinnedToCore(Audio::sendTask,"v1usb",5120,nullptr,3,nullptr,0)!=pdPASS){
    vQueueDelete(Audio::queue);
    Audio::queue=nullptr;
    return false;
  }
  Audio::ready=true;
  return true;
}
inline bool hostPresent(){return mounted() && !Audio::suspended.load();}
inline bool active(){return Audio::streaming();}
inline bool ready(){return Audio::ready.load();}
// Single producer. A V1 1,024-sample block is copied in two pieces.
inline void feed(const int16_t *pcm,size_t samples){
  if(!pcm || !samples || !active())return;
  Audio::offered+=uint32_t(samples);
  static Audio::Block b{}; // keep the 1 KiB staging copy off the recorder stack
  b.generation=Audio::epoch.load();
  while(samples){
    b.count=uint16_t(samples>Audio::chunk ? Audio::chunk : samples);
    std::memcpy(b.pcm,pcm,size_t(b.count)*sizeof(*pcm));
    if(xQueueSend(Audio::queue,&b,0)!=pdTRUE){Audio::lost+=uint32_t(samples);return;}
    pcm+=b.count;
    samples-=b.count;
  }
}
inline void status(){
  Serial.printf("V1_USB rate=%u ready=%d active=%d mute=%d bytes=%u queue_lost_input=%u retired_bytes=%u sd_export=%d"
                " mounted=%d host=%d suspended=%d opens=%u input_samples=%u writes=%u zero_writes=%u\n",
      Audio::rate,ready(),active(),Audio::muted.load(),unsigned(Audio::sent.load()),
      unsigned(Audio::lost.load()),unsigned(Audio::discarded.load()),exportSupported(),
      mounted(),hostPresent(),Audio::suspended.load(),unsigned(Audio::opens.load()),
      unsigned(Audio::offered.load()),unsigned(Audio::writes.load()),unsigned(Audio::zeroWrites.load()));
}
#else
// Serial-only fallback for a hardware CDC build.
inline bool begin(){Serial.begin(115200);return false;}
inline bool mounted(){return false;}
inline bool hostPresent(){return false;}
inline bool holdAwake(){return bool(Serial);}
inline bool active(){return false;}
inline bool ready(){return false;}
inline void feed(const int16_t*,size_t){}
inline void status(){Serial.println("V1_USB ready=0 active=0 sd_export=0 serial_only=1");}
#endif

// Caller accepts the exact command only while idle, with the card unmounted
// and all recording, SPI and network jobs drained. Success restarts the MCU.
inline bool exportRequest(){
#if V1USB_CAN_EXPORT
  if(!hostPresent() || active() || !Serial)return false;
  Serial.println("V1_USB exporting read-only SD on the next boot");
  Serial.flush();
  V1SDExport::restartForExport();
  return true;
#else
  return false;
#endif
}
} // namespace V1USB
