// SPDX-License-Identifier: GPL-3.0-only
#include "Gateway.h"
#include "BridgeCore.h"
#include "GatewayConfig.local.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
using namespace trapbridge;

namespace {
Preferences store;
Journal journal={};
uint8_t peerKey[32]={};
QueueHandle_t inbox=nullptr;
const char *const kSlot="journal-v1";
// Retain counts in RAM for a bench debugger; do not log text, keys or credentials.
volatile uint32_t mailboxFull=0, rejected=0;
volatile int lastHttp=0;
int hexDigit(char c) {
  if (c>='0' && c<='9') return c-'0';
  if (c>='a' && c<='f') return c-'a'+10;
  if (c>='A' && c<='F') return c-'A'+10;
  return -1;
}
bool save(const Journal &next) {
  if (store.putBytes(kSlot,&next,sizeof next)!=sizeof next) return false;
  journal=next; return true;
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
#endif
  while (true) {
    Event event;
    if (xQueueReceive(inbox,&event,pdMS_TO_TICKS(250))==pdTRUE) {
      Journal next=journal;
      if (append(next,event)==ACCEPTED) {
        if (!save(next)) ++rejected;
      } else { ++rejected; }
    }
#if TN_LIVE
    const time_t now=time(nullptr);
    if (journal.phase!=READY || !journal.count || WiFi.status()!=WL_CONNECTED ||
        now<1704067200 || journal.events[0].utc>now+300) continue;
    char body[300];
    Journal next=journal;
    if (!payload(journal.events[0],journal.sensor,body,sizeof body)) {
      next.phase=NEEDS_REVIEW;
      save(next);
      continue;
    }
    next.phase=IN_FLIGHT;
    if (!save(next)) continue;
    lastHttp=submit(body);
    next=journal;
    finish(next,lastHttp);
    // If the result cannot be journaled, leave the durable IN_FLIGHT marker.
    // Never resubmit without operator reconciliation.
    save(next);
#endif
  }
}
}

void trapGatewayBegin() {
  const char *peer=TN_PEER_HEX;
  if (strlen(peer)!=64 || !sensorId(TN_SENSOR_ID)) return;
  uint8_t any=0;
  for (unsigned i=0;i<32;++i) {
    int hi=hexDigit(peer[2*i]), lo=hexDigit(peer[2*i+1]);
    if (hi<0 || lo<0) return;
    peerKey[i]=uint8_t(hi*16+lo); any|=peerKey[i];
  }
  if (!any) return;
#if TN_LIVE
  if (!strlen(TN_WIFI_SSID) || !strlen(TN_ACCESS_TOKEN) || !strlen(TN_ROOT_CA) ||
      strpbrk(TN_ACCESS_TOKEN,"\r\n")) return;
#endif
  if (!store.begin("trapmesh",false)) return;
  if (store.isKey(kSlot)) {
    if (store.getBytes(kSlot,&journal,sizeof journal)!=sizeof journal ||
        journal.magic!=Magic || journal.count>8 || journal.phase>NEEDS_REVIEW ||
        memcmp(journal.owner,peerKey,32) ||
        memcmp(journal.sensor,TN_SENSOR_ID,strlen(TN_SENSOR_ID)+1)) return;
  } else {
    Journal next={}; next.magic=Magic;
    memcpy(next.owner,peerKey,32);
    strcpy(next.sensor,TN_SENSOR_ID);
    if (!save(next)) return;
  }
  inbox=xQueueCreate(8,sizeof(Event));
  if (inbox && xTaskCreate(worker,"trapnz",10120,nullptr,1,nullptr)!=pdPASS) {
    vQueueDelete(inbox); inbox=nullptr;
  }
}
void trapGatewayReceive(const uint8_t *peer, const char *text) {
  if (!inbox || memcmp(peerKey,peer,32)) return;
  Event e;
  if (!parse(text,e) || (e.kind==BAIT && !TN_ALLOW_BAIT_PERCENT)) return;
  if (xQueueSend(inbox,&e,0)!=pdTRUE) ++mailboxFull;
}
