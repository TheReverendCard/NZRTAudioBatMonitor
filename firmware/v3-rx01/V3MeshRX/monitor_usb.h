#pragma once
#include "profile.h"
#include "USB.h"
#include "USBAudioCard.h"
#include "listen.h"
namespace batmic {
#if BAT_USB_SD_EXPORT
static USBAudioCard& micInstance(){static USBAudioCard card(BAT_USB_RATE,UAC_BPS_16,UAC_SPK_NONE,UAC_MIC_MONO);return card;}
#define mic (micInstance())
#else
static USBAudioCard mic(BAT_USB_RATE,UAC_BPS_16,UAC_SPK_NONE,UAC_MIC_MONO);
#endif
static std::atomic<bool> enabled{false},muted{false},suspended{false};
static std::atomic<unsigned> tune{40000},lost{0},sent{0},epoch{0};
static QueueHandle_t queue=nullptr;
struct Block{unsigned generation; int16_t data[FRAME];};
static Listen filter;
static void event(void*,esp_event_base_t base,int32_t id,void* value){
    if(base==ARDUINO_USB_AUDIO_CARD_EVENTS){
        auto *v=(arduino_usb_audio_card_event_data_t*)value;
        if(id==ARDUINO_USB_AUDIO_CARD_INTERFACE_ENABLE_EVENT && v->interface_enable.interface==UAC_INTERFACE_MIC){
            enabled=v->interface_enable.enable; ++epoch;
        }
        if(id==ARDUINO_USB_AUDIO_CARD_MUTE_EVENT){muted=v->mute.muted;++epoch;}
    }else if(base==ARDUINO_USB_EVENTS){
        if(id==ARDUINO_USB_STOPPED_EVENT)enabled=false;
        suspended=id==ARDUINO_USB_SUSPEND_EVENT;
        ++epoch;
    }
}
static bool active(){return queue && enabled && !suspended && bool(USB);}
static void feed(const int16_t* samples){
    if(!active())return;
    Block block;
    block.generation=epoch;
    memcpy(block.data,samples,sizeof block.data);
    if(xQueueSend(queue,&block,0)!=pdTRUE){lost+=FRAME;++epoch;}
}
static void sendTask(void*){
    Block block;
    unsigned generation=~0u;
    for(;;){
        if(xQueueReceive(queue,&block,portMAX_DELAY)!=pdTRUE)continue;
        if(!active()||block.generation!=epoch)continue;
        if(generation!=block.generation){filter.reset();generation=block.generation;}
        unsigned samples=FRAME;
#if BAT_USB_RATE==48000
        samples=FRAME/4;
        unsigned hz=tune;
        for(unsigned i=0;i<samples;++i)block.data[i]=filter.next(block.data+i*4,hz);
#endif
        if(muted)memset(block.data,0,sizeof block.data);
        unsigned pos=0;
        while(pos<samples*2 && active() && generation==epoch){
            unsigned wrote=mic.write(((uint8_t*)block.data)+pos,samples*2-pos);
            if(!wrote){vTaskDelay(1);continue;}
            pos+=wrote;
            sent+=wrote;
        }
    }
}
static void begin(){
    filter.init();
    mic.onEvent(event);USB.onEvent(event);
    if(!mic.begin())return;
    queue=xQueueCreate(8,sizeof(Block));
    if(queue && xTaskCreatePinnedToCore(sendTask,"usb_mic",5120,nullptr,3,nullptr,0)!=pdPASS){
        vQueueDelete(queue);queue=nullptr;
    }
}
#if BAT_USB_SD_EXPORT
#undef mic
#endif
static void command(const char* cmd){
    if(!strncmp(cmd,"utc ",4)){
        const char *digits=cmd+4;
        if(strlen(digits)!=13 || strspn(digits,"0123456789")!=13){Serial.println("USB_TIME invalid");return;}
        int64_t ms=strtoll(digits,nullptr,10);
        if(!streamclock::validEpoch(ms/1000)){Serial.println("USB_TIME invalid");return;}
        if(anchor.source!=streamclock::Source::unknown){Serial.println("USB_TIME clock already set");return;}
        acceptTime({uptimeMs(),ms,streamclock::Source::usb});
    }
#if BAT_USB_RATE==48000
    if(!strcmp(cmd,"divide")){tune=0;++epoch;}
    if(!strncmp(cmd,"tune ",5)){
        char *end=nullptr; long hz=strtol(cmd+5,&end,10);
        if(!*end && hz>=20000 && hz<=80000){tune=hz;++epoch;}
    }
#endif
    if(!strcmp(cmd,"mic")||!strcmp(cmd,"divide")||!strncmp(cmd,"tune ",5))
        Serial.printf("V3USB1 rate=%u ready=%d active=%d mute=%d tune=%u bytes=%u queue_lost_input=%u dma=%u\n",
            BAT_USB_RATE,queue!=nullptr,active(),muted.load(),BAT_USB_RATE==48000?tune.load():0,sent.load(),lost.load(),unsigned(rxOverflow));
}
}
