// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef ARDUINO_ARCH_ESP32
#include <atomic>
#include <driver/temp_sensor.h>
#endif

// Called on the MeshCore task only. Never touch radio_driver in the TLS task.
bool siteAdminPathOK();
void sitePacketTotals(uint32_t &rx, uint32_t &tx);

namespace r12 {
#ifdef ARDUINO_ARCH_ESP32
// Arduino posts events from another task. Retain a reason, never an SSID or MAC.
static std::atomic<unsigned> joinReason{0};
static std::atomic<bool> associated{false};
inline void joinEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event==ARDUINO_EVENT_WIFI_STA_CONNECTED) associated.store(true);
  if (event==ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
    joinReason.store(info.wifi_sta_disconnected.reason);
}
#endif
struct Diagnostic {
  uint32_t boots=0, rx=0, tx=0, freeFs=0, minHeap=0;
  int previous=0, temp=INT16_MIN, signal=1;
  unsigned reset=0, wifiFail=0;
  void init() {
#ifdef ARDUINO_ARCH_ESP32
    reset=unsigned(esp_reset_reason());
    WiFi.onEvent(joinEvent);
#endif
  }
  void joining() {
    signal=1;
#ifdef ARDUINO_ARCH_ESP32
    joinReason.store(0);
    associated.store(false);
#endif
  }
  void timeout() {
    // 254/255 are local timeout stages when no driver reason is available.
#ifdef ARDUINO_ARCH_ESP32
    wifiFail=joinReason.load();
    if (!wifiFail) wifiFail=associated.load()?254u:255u;
#else
    wifiFail=255;
#endif
  }
  void connected() {
#ifdef ARDUINO_ARCH_ESP32
    signal=int(WiFi.RSSI());
#endif
  }
  void sample(bool storageAvailable) {
    sitePacketTotals(rx,tx);
    minHeap=ESP.getMinFreeHeap();
    freeFs=0;
    if (storageAvailable) {
      const size_t full=SPIFFS.totalBytes(), used=SPIFFS.usedBytes();
      if (used<=full) freeFs=uint32_t(full-used);
    }
    temp=INT16_MIN;
#ifdef ARDUINO_ARCH_ESP32
    // Same IDF sensor as MeshCore, serialised on its loop before powering Wi-Fi.
    // Check the driver result before conversion, including negative temperatures.
    temp_sensor_config_t conf=TSENS_CONFIG_DEFAULT();
    if (temp_sensor_set_config(conf)==ESP_OK && temp_sensor_start()==ESP_OK) {
      float value=0;
      const bool ok=temp_sensor_read_celsius(&value)==ESP_OK;
      if (temp_sensor_stop()==ESP_OK && ok && value>=-10 && value<=80)
        temp=int(value*10+(value<0?-0.5f:0.5f));
    }
#endif
  }
  bool append(char *dst, size_t size,const char *fault) const {
    const size_t len=strnlen(dst,size);
    if (!len || len>=size || dst[len-1]!='}') return false;
    char optional[64]={};
    if (temp>=-100 && temp<=800)
      snprintf(optional,sizeof optional,",\"temp_c10\":%d",temp);
    const size_t pos=strlen(optional);
    if (signal>=-127 && signal<0)
      snprintf(optional+pos,sizeof optional-pos,",\"wifi_dbm\":%d",signal);
    const int n=snprintf(dst+len-1,size-len+1,
        ",\"fw\":\"D5-01-r12\",\"reset\":%u,\"boots\":%lu,\"lora_rx\":%lu,\"lora_tx\":%lu,"
        "\"heap_min\":%lu,\"fs_free\":%lu,\"wifi_fail\":%u,\"last_result\":%d,"
        "\"fault\":\"%s\"%s}",reset,(unsigned long)boots,(unsigned long)rx,(unsigned long)tx,
        (unsigned long)minHeap,(unsigned long)freeFs,wifiFail,
        previous>=-32768 && previous<=32767 ? previous : -1,fault,optional);
    return n>0 && size_t(n)<size-len+1;
  }
};
} // namespace r12
