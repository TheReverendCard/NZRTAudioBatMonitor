"""Exercise V1's actual USB glue with synthetic TinyUSB, RTOS and SD boundaries.

This runs on a desktop. It cannot establish device enumeration or timing.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


MOCK = r'''
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>
#define CHECK(e) do { if(!(e)){std::fprintf(stderr,"USB test %d: %s\n",__LINE__,#e);std::exit(1);} } while(0)
#define SOC_USB_OTG_SUPPORTED 1
#define CONFIG_TINYUSB_AUDIO_ENABLED 1
#define CONFIG_TINYUSB_MSC_ENABLED 1
#define RTC_NOINIT_ATTR
#define ESP_RST_SW 3
int reason=ESP_RST_SW, reboots=0, consoles=0, mics=0, drives=0, unmounted=0;
bool card=true, writable=true, present=false, connected=true, consoleOpen=false, stack=true;
unsigned blockedWrites=0;
uint32_t ms=0;
int esp_reset_reason(){return reason;}
uint32_t millis(){return ms;}
void delay(unsigned n){ms+=n;}
struct {void restart(){++reboots;}} ESP;
struct SPIClass{} SPI;
int disk_initialize(uint8_t){return card ? 0:1;}
uint8_t sdcard_init(uint8_t cs,SPIClass* s,int hz){CHECK(cs==43&&s==&SPI&&hz==10000000);return 1;}
int sdcard_uninit(uint8_t d){CHECK(d==1);++unmounted;return 0;}
uint32_t sdcard_sector_size(uint8_t){return 512;}
uint32_t sdcard_num_sectors(uint8_t){return 2;}
bool sd_read_raw(uint8_t d,uint8_t* b,uint32_t sector){
  CHECK(d==1 && sector<2);std::memset(b,sector+1,512);return true;
}
struct USBMSC {
  USBMSC(){++drives;}
  void vendorID(const char*){} void productID(const char*){} void productRevision(const char*){}
  void onRead(int32_t(*)(uint32_t,uint32_t,void*,uint32_t)){}
  void onWrite(int32_t(*)(uint32_t,uint32_t,uint8_t*,uint32_t)){}
  void onStartStop(bool(*)(uint8_t,bool,bool)){}
  void isWritable(bool v){writable=v;} void mediaPresent(bool v){present=v;}
  bool begin(uint32_t n,uint16_t size){CHECK(n==2 && size==512);return true;}
};
using esp_event_base_t=int;
using Callback=void(*)(void*,int,int32_t,void*);
enum {ARDUINO_USB_EVENTS=1, ARDUINO_USB_STOPPED_EVENT, ARDUINO_USB_SUSPEND_EVENT,
      ARDUINO_USB_STARTED_EVENT, ARDUINO_USB_RESUME_EVENT,
      ARDUINO_USB_AUDIO_CARD_EVENTS, ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT,
      ARDUINO_USB_AUDIO_CARD_MUTE_EVENT,UAC_BPS_16,UAC_SPK_NONE,UAC_MIC_MONO,UAC_INTERFACE_MIC};
struct arduino_usb_audio_card_event_data_t{
  struct { int interface; bool enable; } interface_enable;
  struct { bool muted; } mute;
};
struct USBCDC{
  explicit USBCDC(int i){CHECK(i==0);++consoles;}
  void enableReboot(bool){} void begin(int){} void flush(){} void println(const char*){}
  void printf(const char*,...){} explicit operator bool()const{return consoleOpen;}
};
#if ARDUINO_USB_CDC_ON_BOOT
USBCDC Serial(0);
#endif
struct {
  bool begin(){return stack;} void onEvent(Callback){}
  explicit operator bool()const{return connected;}
} USB;
std::vector<uint8_t> sent;
struct USBAudioCard{
  USBAudioCard(int r,int b,int s,int m){
    CHECK(r==192000&&b==UAC_BPS_16&&s==UAC_SPK_NONE&&m==UAC_MIC_MONO);++mics;
  }
  void onEvent(Callback){} bool begin(){return true;}
  uint16_t write(const void* src,uint16_t n){
    if(blockedWrites){--blockedWrites;return 0;}
    auto data=static_cast<const uint8_t*>(src);n=std::min<uint16_t>(n,128);
    sent.insert(sent.end(),data,data+n);return n;
  }
};
using QueueHandle_t=void*;
constexpr int pdTRUE=1,pdPASS=1,portMAX_DELAY=-1;
using Bytes=std::vector<uint8_t>;
std::deque<Bytes> packets;
size_t capacity=0, blockSize=0;
QueueHandle_t xQueueCreate(unsigned n,size_t b){capacity=n;blockSize=b;return &packets;}
void vQueueDelete(QueueHandle_t){}
int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void*,int){return pdPASS;}
int xQueueSend(QueueHandle_t,const void* src,unsigned timeout){
  CHECK(timeout==0);
  if(packets.size()>=capacity)return 0;
  auto p=static_cast<const uint8_t*>(src);packets.emplace_back(p,p+blockSize);return pdTRUE;
}
struct Empty{};
int xQueueReceive(QueueHandle_t,void* dst,int){
  if(packets.empty())throw Empty{};
  std::memcpy(dst,packets.front().data(),blockSize);packets.pop_front();return pdTRUE;
}
void vTaskDelay(int){}
#include "V1USB.h"
'''

CASES = r'''
#if V1USB_MIC
void drain(){try{V1USB::Audio::sendTask(nullptr);}catch(Empty&){}}
#endif
int main(int argc,char** argv){
  CHECK(argc==2);
  using namespace V1USB;
#if V1USB_CAN_EXPORT
  if(std::strcmp(argv[1],"normal")){
    CHECK(!consoles && !mics && !drives);
    using namespace V1SDExport;
    restartForExport();reason=0;CHECK(!consumeBootRequest());reason=ESP_RST_SW;
    CHECK(!consumeBootRequest());restartForExport();
    if(!std::strcmp(argv[1],"absent"))card=false;
    if(!std::strcmp(argv[1],"usb_error"))stack=false;
    CHECK(exportBoot(43)&&exporting()&&!consumeBootRequest());
    CHECK(!mounted()&&!hostPresent()&&!holdAwake());
    CHECK(!begin()&&!consoles&&!mics);
    if(!card || !stack){exportLoop();CHECK(!present&&unmounted==1&&reboots==3);return 0;}
    CHECK(drives==1&&present&&!writable);
    uint8_t b[4]={};
    CHECK(V1SDExport::read(0,510,b,4)==4&&b[0]==1&&b[1]==1&&b[2]==2&&b[3]==2);
    CHECK(V1SDExport::read(1,510,b,4)==-1 && V1SDExport::read(0,512,b,1)==-1);
    CHECK(V1SDExport::read(UINT32_MAX,0,b,4)==-1 && reject(0,0,b,4)==-1);
    if(!std::strcmp(argv[1],"timeout"))ms=300000;
    else if(!std::strcmp(argv[1],"detach"))usbEvent(nullptr,ARDUINO_USB_EVENTS,ARDUINO_USB_STOPPED_EVENT,nullptr);
    else CHECK(startStop(0,false,true));
    ++readers;exportLoop();CHECK(!present&&!unmounted&&reboots==2);
    CHECK(V1SDExport::read(0,0,b,4)==-1);--readers;exportLoop();
    CHECK(unmounted==1&&reboots==3);return 0;
  }
#endif
  CHECK(!exportBoot(43)&&!exporting());
  connected=false; // power alone, without an enumerated host
  CHECK(begin()==micSupported()&&consoles==1&&!drives&&!active());
  CHECK(!mounted()&&!holdAwake()&&!hostPresent());
  status();
#if V1USB_MIC
  CHECK(ready()&&mics==1);
  connected=true;
  Audio::event(nullptr,ARDUINO_USB_EVENTS,ARDUINO_USB_STARTED_EVENT,nullptr);
  CHECK(!Serial&&mounted()&&hostPresent()&&holdAwake()&&!active()&&!exportRequest());
  int16_t pcm[1024];for(int i=0;i<1024;++i)pcm[i]=int16_t(i-511);
  feed(pcm,1024);CHECK(packets.empty()&&Audio::offered==0);
  arduino_usb_audio_card_event_data_t state{{UAC_INTERFACE_MIC,true},{false}};
  Audio::event(nullptr,ARDUINO_USB_AUDIO_CARD_EVENTS,ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT,&state);
  CHECK(active()&&!Serial&&!exportRequest()&&Audio::opens==1);
  blockedWrites=2; // initial driver backpressure, followed by 128-byte partial writes
  feed(pcm,1024);feed(pcm,7);CHECK(packets.size()==3);
  const int16_t first=pcm[0];pcm[0]=0;drain();pcm[0]=first;
  CHECK(sent.size()==2062&&!std::memcmp(sent.data(),pcm,sizeof pcm)&&!std::memcmp(sent.data()+2048,pcm,14));
  CHECK(Audio::offered==1031&&Audio::sent==2062&&Audio::writes==17&&Audio::zeroWrites==2);
  sent.clear();feed(pcm,1);state.mute.muted=true;
  Audio::event(nullptr,ARDUINO_USB_AUDIO_CARD_EVENTS,ARDUINO_USB_AUDIO_CARD_MUTE_EVENT,&state);
  feed(pcm,1024);drain();CHECK(Audio::discarded==2 && sent==Bytes(2048,0));
  for(int i=0;i<5;++i)feed(pcm,1024);
  CHECK(packets.size()==8&&Audio::lost==1024);
  Audio::event(nullptr,ARDUINO_USB_EVENTS,ARDUINO_USB_SUSPEND_EVENT,nullptr);
  CHECK(!active()&&mounted()&&!hostPresent()&&holdAwake());
  drain();CHECK(sent.size()==2048);
  Audio::event(nullptr,ARDUINO_USB_EVENTS,ARDUINO_USB_RESUME_EVENT,nullptr);
  CHECK(active()&&mounted()&&hostPresent()&&holdAwake()&&Audio::opens==1);
  state.interface_enable.enable=false;
  Audio::event(nullptr,ARDUINO_USB_AUDIO_CARD_EVENTS,ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT,&state);
  CHECK(!active()&&holdAwake());
  state.interface_enable.enable=true;
  Audio::event(nullptr,ARDUINO_USB_AUDIO_CARD_EVENTS,ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT,&state);
  CHECK(active()&&Audio::opens==2);
  connected=false;
  Audio::event(nullptr,ARDUINO_USB_EVENTS,ARDUINO_USB_STOPPED_EVENT,nullptr);
  CHECK(!active()&&!mounted()&&!hostPresent()&&!holdAwake());
#else
  CHECK(!ready()&&!mics);
  consoleOpen=true;CHECK(holdAwake()&&!hostPresent()&&!mounted());
#endif
  consoleOpen=true;connected=false;CHECK(!exportRequest());connected=true;
  CHECK(exportRequest()==exportSupported());
  CHECK(reboots==int(exportSupported()));return 0;
}
'''


def main():
    source = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent / "xiao_bat_overnight"
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name in ("V1USB.h", "V1SDExport.h"):
            shutil.copyfile(source / name, work / name)
        (work / "freertos").mkdir()
        for name in ("Arduino", "USB", "USBMSC", "USBCDC", "USBAudioCard", "esp_attr", "esp_system",
                     "SPI", "diskio", "sd_diskio", "freertos/FreeRTOS", "freertos/queue", "freertos/task"):
            (work / (name + ".h")).write_text("#pragma once\n", encoding="ascii")
        for hw, auto in ((0, 0), (0, 1), (1, 1)):
            prefix = f"#define ARDUINO_USB_MODE {hw}\n#define ARDUINO_USB_CDC_ON_BOOT {auto}\n"
            (work / "usb.cpp").write_text(prefix + MOCK + CASES, encoding="ascii")
            exe = work / ("usb.exe" if os.name == "nt" else "usb")
            if os.name == "nt":
                cmd = ["cl", "/nologo", "/std:c++17", "/EHsc", "/I.", "usb.cpp", "/Fe:usb.exe"]
            else:
                cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-I.", "usb.cpp", "-o", "usb"]
            subprocess.run(cmd, check=True, cwd=work)
            scenarios = ("normal",) if auto else ("normal", "eject", "timeout", "detach", "absent", "usb_error")
            for case in scenarios:
                subprocess.run([str(exe), case], check=True, cwd=work, timeout=10)
    print("USB desk tests passed for manual CDC, auto CDC and hardware serial.")


if __name__ == "__main__":
    main()
