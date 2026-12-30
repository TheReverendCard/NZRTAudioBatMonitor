// SPDX-License-Identifier: GPL-3.0-only
#include "Gateway.h"
#include "BridgeCore.h"
#include "GatewayConfig.local.h"
#include <Arduino.h>
#include <nvs.h>
#include <atomic>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
using namespace trapbridge;


#ifndef TN_BINDINGS
// Existing one-peer local configuration remains valid on an empty bench unit.
#define TN_BINDINGS { { TN_PEER_HEX, TN_SENSOR_ID } }
#endif

namespace {
const Binding bindings[]=TN_BINDINGS;
constexpr size_t Count=sizeof(bindings)/sizeof(bindings[0]);
static_assert(Count>0 && Count<=MaxSensors, "Configure one to four peers");
Peer peers[Count]={};
struct Incoming { Event event; uint8_t slot; };
Journal journals[Count]={};
const char *const slots[MaxSensors]={"tn2-a","tn2-b","tn2-c","tn2-d"};
nvs_handle_t storage;
QueueHandle_t inbox=nullptr;
std::atomic<unsigned> mailboxFull{0}, rejected{0}, duplicates{0}, full{0}, errors{0};
const char *startup="inactive";

bool save(size_t slot,const Journal &next) {
  if (nvs_set_blob(storage,slots[slot],&next,sizeof next)!=ESP_OK ||
      nvs_commit(storage)!=ESP_OK) {
    ++errors;
    return false;
  }
  journals[slot]=next;
  return true;
}
bool restore() {
  if (nvs_open("trapmesh",NVS_READWRITE,&storage)!=ESP_OK) return false;
  size_t size=0;
  // Never discard v1 state or unwittingly replay dry-run data under live credentials.
  if (nvs_get_blob(storage,"journal-v1",nullptr,&size)!=ESP_ERR_NVS_NOT_FOUND) return false;
  bool missing[MaxSensors]={};
  for (size_t i=0;i<MaxSensors;++i) {
    size=0;
    esp_err_t rc=nvs_get_blob(storage,slots[i],nullptr,&size);
    if (rc==ESP_ERR_NVS_NOT_FOUND) { missing[i]=true; continue; }
    if (rc!=ESP_OK || i>=Count || size!=sizeof(Journal) ||
        nvs_get_blob(storage,slots[i],&journals[i],&size)!=ESP_OK ||
        !matches(journals[i],peers[i],TN_LIVE)) return false;
  }
  for (size_t i=0;i<Count;++i) {
    if (!missing[i]) continue;
    Journal next;
    initialise(next,peers[i],TN_LIVE);
    if (!save(i,next)) return false;
  }
  return true;
}
#if TN_LIVE
int submit(const char *body) {
  WiFiClientSecure tls;
  tls.setCACert(TN_ROOT_CA);
  HTTPClient http;
  http.setConnectTimeout(3500);
  http.setTimeout(4500);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  if (!http.begin(tls,"https://api2.trap.nz/sensorRecords")) return -1;
  http.addHeader("Content-Type","application/json");
  http.addHeader("Authorization",String("Bearer ")+TN_ACCESS_TOKEN);
  const int code=http.POST(String(body));
  http.end();
  return code;
}
#endif
void worker(void *) {
#if TN_LIVE
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(TN_WIFI_SSID,TN_WIFI_PASS);
  configTime(0,0,"pool.ntp.org");
  size_t cursor=0;
#endif
  while (true) {
    Incoming item;
    if (xQueueReceive(inbox,&item,pdMS_TO_TICKS(250))==pdTRUE) {
      Journal next=journals[item.slot];
      switch (append(next,item.event)) {
        case ACCEPTED: save(item.slot,next); break;
        case DUPLICATE: ++duplicates; break;
        case FULL: ++full; break;
        default: ++rejected;
      }
    }
#if TN_LIVE
    const time_t now=time(nullptr);
    if (WiFi.status()!=WL_CONNECTED || now<1704067200) continue;
    // One submission per pass. A review or bad clock on one peer cannot
    // monopolise the network or prevent another peer's progress.
    for (size_t checked=0;checked<Count;++checked) {
      size_t i=cursor;
      cursor=(cursor+1)%Count;
      Journal next=journals[i];
      if (next.phase!=READY || !next.count || next.events[0].utc>now+300) continue;
      char body[300];
      if (!startSubmission(next) || !payload(next.events[0],next.sensor,body,sizeof body)) {
        next.phase=NEEDS_REVIEW;
        save(i,next);
        continue;
      }
      if (!save(i,next)) continue;
      finish(next,submit(body));
      // If this save fails, IN_FLIGHT remains blocked in RAM and on restart.
      save(i,next);
      break;
    }
#endif
  }
}
} // namespace

void trapGatewayBegin() {
  startup="binding error";
  if (!configure(peers,bindings,Count)) return;
#if TN_LIVE
  startup="live config error";
  if (!strlen(TN_WIFI_SSID) || !strlen(TN_ACCESS_TOKEN) || !strlen(TN_ROOT_CA) ||
      strpbrk(TN_ACCESS_TOKEN,"\r\n")) return;
#endif
  startup="storage or binding mismatch";
  if (!restore()) return;
  startup="worker unavailable";
  inbox=xQueueCreate(16,sizeof(Incoming));
  if (!inbox) return;
  if (xTaskCreate(worker,"trapnz",12288,nullptr,1,nullptr)!=pdPASS) {
    vQueueDelete(inbox); inbox=nullptr;
    return;
  }
  startup="ready";
}
void trapGatewayReceive(const uint8_t *peer, const char *text) {
  if (!inbox) return;
  const int slot=lookup(peers,Count,peer);
  Incoming item={};
  if (slot<0 || !parse(text,item.event) ||
      (item.event.kind==BAIT && !TN_ALLOW_BAIT_PERCENT)) { ++rejected; return; }
  item.slot=uint8_t(slot);
  if (xQueueSend(inbox,&item,0)!=pdTRUE) ++mailboxFull;
}

// Local Heltec serial only. No keys, credentials, text or event details.
// Read flash snapshots so an enqueued RAM message never looks persisted.
void trapGatewayStatus() {
  Serial.printf("TN %s live=%d mailbox_full=%u rejected=%u duplicate=%u full=%u errors=%u\n",
    startup,int(TN_LIVE),mailboxFull.load(),rejected.load(),duplicates.load(),full.load(),errors.load());
  if (!inbox) return;
  for (size_t i=0;i<Count;++i) {
    Journal j;
    size_t size=sizeof j;
    if (nvs_get_blob(storage,slots[i],&j,&size)!=ESP_OK || size!=sizeof j ||
        !matches(j,peers[i],TN_LIVE)) {
      Serial.printf("TN slot=%u read error\n",unsigned(i));
      continue;
    }
    Serial.printf("TN slot=%u pending=%u high=%lu state=%u phase=%u late_mask=%08lx\n",
      unsigned(i),unsigned(j.count),(unsigned long)j.high,unsigned(j.lastState),
      unsigned(j.phase),(unsigned long)j.late);
  }
}
