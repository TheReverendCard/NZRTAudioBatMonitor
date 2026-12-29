#pragma once
// Included from clock_service.h. All radio calls run in the existing loop.
#include "mesh_protocol.h"
#ifndef V3_MOCK
#include "USB.h"
#include "USBCDC.h"
#include <esp_random.h>
#include "src/ed25519/ed_25519.h"
#endif
namespace meshbench {
#if BAT_USB_SD_EXPORT
static USBCDC& companionInstance(){static USBCDC port(1);return port;}
#define companion (companionInstance())
#else
static USBCDC companion(1);
#endif
static Reader reader;
static Output out;
static Stats stats;
static bool acquired=false, connected=false, subscribed=false, byPort=false;
static int64_t deadline=0;
static int16_t lastRc=0;
static uint32_t requests=0, starts=0, restores=0;
static uint8_t pub[32];
static bool haveId=false;
static std::atomic<bool> unplugged{false};
static void disconnect(void*,esp_event_base_t,int32_t event,void*){
    if(event==ARDUINO_USB_STOPPED_EVENT||event==ARDUINO_USB_SUSPEND_EVENT)unplugged=true;
}
static void begin(){
    companion.enableReboot(false);
    companion.setTxTimeoutMs(0);
    companion.begin(115200);
    USB.onEvent(disconnect);
}
static void identity(){
    if(haveId)return;
    // Only the public identifier survives. Never sign or advertise.
    uint8_t seed[32],secret[64];
    esp_fill_random(seed,sizeof seed);
    ed25519_create_keypair(pub,secret,seed);
    for(volatile uint8_t *p=secret;p!=secret+sizeof secret;++p)*p=0;
    for(volatile uint8_t *p=seed;p!=seed+sizeof seed;++p)*p=0;
    haveId=true;
}
static void request(bool fromPort){
    if(!bool(USB))return;
    if(!deadline && !acquired){
        stats=Stats{};lastRc=0;out.dropped=0;
        deadline=uptimeMs()+300000;byPort=fromPort;
    }
}
static void usbPoll(int64_t now){
    bool lost=unplugged.exchange(false);
    bool present=bool(USB);
    bool up=present && bool(companion);
    if(!present || lost || (byPort && !up) || now>=deadline)deadline=0;
    if(!up || lost){
        reader.reset();out.clear();connected=subscribed=false;
        return;
    }
    connected=true;
    for(int i=0;i<64 && companion.available();++i){
        int c=companion.read(); if(c<0)break;
        if(!reader.put(uint8_t(c),uint32_t(now)))continue;
        const uint8_t *p=reader.data;
        size_t n=reader.size;
        ++requests;
        if((p[0]==22 && n==2)||(p[0]==1 && n>=8)){
            if(!subscribed)request(true);
            subscribed=true;
            if(p[0]==1)identity();
        }
        respond(p,n,stats,haveId?pub:nullptr,uint32_t(anchor.at(now)/1000),uint32_t(now/1000),out);
    }
    out.drain(companion);
}
static void clearIrq(){
    portENTER_CRITICAL(&irqLock);haveIrq=false;portEXIT_CRITICAL(&irqLock);
}
static void status(){
    Serial.printf("MC01 mode=%s left_ms=%ld rc=%d cdc2=%u queries=%lu starts=%lu restores=%lu rx=%lu adv=%lu invalid=%lu rf_errors=%lu oversize=%lu usb_drop=%lu last_type=%u hops=%u rssi=%d snr4=%d\n",
        acquired?(deadline?"NZ_RX":"restoring"):(deadline?"pending":"clock"),long(deadline?deadline-uptimeMs():0),int(lastRc),
        unsigned(connected),(unsigned long)requests,(unsigned long)starts,(unsigned long)restores,
        (unsigned long)stats.good,(unsigned long)stats.adverts,(unsigned long)stats.invalid,
        (unsigned long)stats.rxerr,(unsigned long)stats.oversize,(unsigned long)out.dropped,
        unsigned(stats.last.type),unsigned(stats.last.hops),int(stats.rssi),int(stats.snr4));
}
static void command(const char* cmd){
    if(!strcmp(cmd,"mesh on")){
        request(false);byPort=false;status();
    }else if(!strcmp(cmd,"mesh off")){
        deadline=0;status();
    }else if(!strcmp(cmd,"mesh"))status();
}
// true means the clock receiver must not touch the radio in this iteration.
static bool service(int64_t now){
    usbPoll(now);
    if(!deadline && !acquired)return false;
    if(awakeUntil<now+30000)awakeUntil=now+30000;
    if(acquired && deadline && !haveIrq)return true;
    if(xSemaphoreTake(bus,0)!=pdTRUE)return true;
    int16_t rc=RADIOLIB_ERR_NONE;
    bool report=false;
    if(!deadline){
        // Restore even when the usual clock window has already closed.
        clockRadio.standby();clearIrq();
        rc=clockRadio.beginClock();
        if(rc==RADIOLIB_ERR_NONE){
            clockRadio.setDio1Action(radioIrq);clearIrq();
            rc=clockRadio.startReceive();
        }
        rx=rc==RADIOLIB_ERR_NONE?Rx::listening:Rx::absent;
        radioRetry=rc==RADIOLIB_ERR_NONE?0:now+RETRY_MS;
        if(rc==RADIOLIB_ERR_NONE)++restores;
        else lastRc=rc;
        acquired=false;byPort=false;rxChecked=now;report=true;
    }else if(!acquired){
        if(rx==Rx::listening)clockRadio.standby();
        clearIrq();rx=Rx::cold;
        rc=clockRadio.beginClock(true);
        if(rc==RADIOLIB_ERR_NONE){
            clockRadio.setDio1Action(radioIrq);clearIrq();
            rc=clockRadio.startReceive();
        }
        if(rc==RADIOLIB_ERR_NONE)rx=Rx::mesh;
        acquired=true;++starts;report=true;
    }else{
        clearIrq();
        uint8_t data[255];
        size_t n=clockRadio.getPacketLength();
        int16_t readRc=n && n<=sizeof data?clockRadio.readData(data,n):RADIOLIB_ERR_PACKET_TOO_LONG;
        if(readRc==RADIOLIB_ERR_NONE){
            int rssi=int(clockRadio.getRSSI());
            int snr4=int(clockRadio.getSNR()*4);
            stats.packet(data,n,rssi,snr4,(connected && subscribed)?&out:nullptr);
        }else ++stats.rxerr;
        rc=clockRadio.startReceive();
    }
    xSemaphoreGive(bus);
    if(rc!=RADIOLIB_ERR_NONE){lastRc=rc;deadline=0;report=true;}
    if(report)status();
    return true;
}
}

#if BAT_USB_SD_EXPORT
#undef companion
#endif
