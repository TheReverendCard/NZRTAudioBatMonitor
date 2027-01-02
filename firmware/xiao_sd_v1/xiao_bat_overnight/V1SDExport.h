#pragma once
// Adapted from the V3-DaySleep-01 one-shot read-only USB SD recovery boot.
// This module owns the entire SPI bus exclusively on that boot.
#if V1USB_CAN_EXPORT
#include <Arduino.h>
#include <atomic>
#include <algorithm>
#include <esp_attr.h>
#include <esp_system.h>
#include <cstring>
#include <SPI.h>
#include "USB.h"
#include "USBMSC.h"
#include "sd_diskio.h"
#include "diskio.h"
namespace V1SDExport {
static constexpr uint32_t bootMagic=0xB170E35Cu;
RTC_NOINIT_ATTR static volatile uint32_t requestWord;
RTC_NOINIT_ATTR static volatile uint32_t requestCheck;
static bool consumeBootRequest(){
    const bool requested=esp_reset_reason()==ESP_RST_SW && requestWord==bootMagic && requestCheck==~bootMagic;
    requestWord=0;requestCheck=0;return requested;
}
static void restartForExport(){requestCheck=~bootMagic;requestWord=bootMagic;ESP.restart();}
static USBMSC& disk(){static USBMSC device;return device;}
static std::atomic<bool> media{false}, ending{false};
static std::atomic<unsigned> readers{0};
static uint8_t drive=0xff;
static uint32_t sectors=0;
static constexpr uint32_t sectorBytes=512;
static uint32_t armedAt=0;
static bool initialized=false, owned=false;
static int32_t reject(uint32_t,uint32_t,uint8_t*,uint32_t){return -1;}
static int32_t read(uint32_t lba,uint32_t offset,void* dst,uint32_t len) {
    readers.fetch_add(1);
    struct Ticket { ~Ticket(){readers.fetch_sub(1);} } ticket;
    if(!media.load() || !dst || offset>=sectorBytes || len>INT32_MAX) return -1;
    const uint64_t pos=uint64_t(lba)*sectorBytes+offset;
    const uint64_t capacity=uint64_t(sectors)*sectorBytes;
    if(pos>capacity || len>capacity-pos)return -1;
    alignas(4) uint8_t block[sectorBytes];
    auto* out=static_cast<uint8_t*>(dst);
    for(uint32_t done=0;done<len;){
        uint64_t at=pos+done;
        auto in=uint32_t(at%sectorBytes);
        auto n=std::min(sectorBytes-in,len-done);
        if(!media.load() || !sd_read_raw(drive,block,uint32_t(at/sectorBytes)))return -1;
        std::memcpy(out+done,block+in,n);
        done+=n;
    }
    return int32_t(len);
}
static void requestExit(){media.store(false);ending.store(true);}
static bool startStop(uint8_t,bool start,bool eject) {
    if(!start && eject && media.load())requestExit();
    return true;
}
static void usbEvent(void*,esp_event_base_t base,int32_t id,void*) {
    if(base==ARDUINO_USB_EVENTS && id==ARDUINO_USB_STOPPED_EVENT && media.load())requestExit();
}
// Caller must have parked all SPI/SD users, flushed writers, closed all Files,
// unmounted Arduino SD, and deselected radio. Never calls filesystem mount.
static bool openRaw(uint8_t cs,SPIClass& spi) {
    if(owned)return false;
    owned=true;
    drive=sdcard_init(cs,&spi,10000000);
    if(drive==0xff || disk_initialize(drive)!=0){requestExit();return false;}
    sectors=sdcard_num_sectors(drive);
    if(!sectors || sdcard_sector_size(drive)!=sectorBytes){requestExit();return false;}
    disk().vendorID("BatMon");
    disk().productID("V1 SD Recovery");
    disk().productRevision("1.0");
    disk().onRead(read);disk().onWrite(reject);disk().onStartStop(startStop);
    disk().isWritable(false);
    disk().mediaPresent(false);
    initialized=disk().begin(sectors,sectorBytes);
    if(!initialized){requestExit();return false;}
    USB.onEvent(usbEvent);
    armedAt=millis();
    media.store(true);disk().mediaPresent(true);
    return true;
}
// Call only from the parked loop, never concurrently with firmware SPI users.
// After five minutes, reject new reads and let in-flight reads finish.
static void serviceParked() {
    if(owned && uint32_t(millis()-armedAt)>=300000)requestExit();
    if(!ending.load())return;
    if(initialized)disk().mediaPresent(false);
    if(readers.load()!=0)return;
    if(drive!=0xff){sdcard_uninit(drive);drive=0xff;}
    ESP.restart();
}
}
#endif


