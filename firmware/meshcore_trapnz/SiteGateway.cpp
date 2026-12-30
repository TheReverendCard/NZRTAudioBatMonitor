// SPDX-License-Identifier: GPL-3.0-only
// Upgrade for a configured Heltec v3 repeater. No builds contain site secrets.
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <nvs.h>
#include "Gateway.h"
#include "SiteCore.h"

namespace {
using namespace site;
Config cfg={}, draft={};
Peer peers[MaxSensors];
Journal journal[MaxSensors];
const char *const slots[MaxSensors]={"j0","j1","j2","j3"};
nvs_handle_t storeHandle;
char otaKey[25]={}, uploadKey[25]={};
Maintenance window={};
TaskHandle_t worker=nullptr;
SemaphoreHandle_t mutex=nullptr;
bool ready=false, provisioning=false, saved=false, writable=false;
bool uploading=false;
unsigned received=0, delivered=0, rejected=0, duplicates=0, failures=0;
int lastResult=0;
uint32_t retryAt[MaxSensors]={}, backoff[MaxSensors]={};
unsigned cursor=0, chosen=0;
uint32_t stagedAt=0;

struct Guard {
  Guard() { xSemaphoreTake(mutex,portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(mutex); }
};

enum ReadResult { MISSING, GOOD, BAD };
template<class T> ReadResult loadItem(const char *key, T &value) {
  size_t len=sizeof value;
  esp_err_t r=nvs_get_blob(storeHandle,key,&value,&len);
  if (r==ESP_ERR_NVS_NOT_FOUND) return MISSING;
  return r==ESP_OK && len==sizeof value ? GOOD : BAD;
}
template<class T> bool saveItem(const char *key, const T &value) {
  return nvs_set_blob(storeHandle,key,&value,sizeof value)==ESP_OK &&
         nvs_commit(storeHandle)==ESP_OK;
}
bool prepareKey(const char *slot, char (&out)[25]) {
  char key[25]={};
  const ReadResult r=loadItem(slot,key);
  if (r==BAD) return false;
  if (r==MISSING) {
    WiFi.persistent(false);
    if (!WiFi.mode(WIFI_STA)) return false; // enable hardware entropy source
    uint8_t bytes[12];
    esp_fill_random(bytes,sizeof bytes);
    WiFi.mode(WIFI_OFF);
    for (unsigned i=0;i<sizeof bytes;++i) snprintf(key+2*i,3,"%02x",unsigned(bytes[i]));
    if (!saveItem(slot,key)) return false;
  }
  if (key[24]) return false;
  for (unsigned i=0;i<24;++i) if (hexDigit(key[i])<0) return false;
  memcpy(out,key,sizeof key);
  return true;
}
bool install(unsigned i, const Journal &next) {
  if (!saveItem(slots[i],next)) {
    ++failures;
    return false;
  }
  journal[i]=next;
  return true;
}

// Only the worker touches Wi-Fi during delivery. No queue lock spans network I/O.
int post(const Event &event, const char *id, char *receipt, size_t &len) {
  char body[320];
  if (!payload(event,id,body,sizeof body)) return -100;
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA)) return -101;
  WiFi.setAutoReconnect(false);
  WiFi.begin(cfg.ssid,cfg.wifi);
  uint32_t start=millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-start<12000) delay(100);
  if (WiFi.status()!=WL_CONNECTED) return -102;
  // MeshCore's ESP32 clock uses system time. Never disable certificate checking.
  if (time(nullptr)<1704067200) {
    configTime(0,0,"pool.ntp.org","time.cloudflare.com");
    start=millis();
    while (time(nullptr)<1704067200 && millis()-start<9000) delay(100);
    if (time(nullptr)<1704067200) return -103;
  }
  WiFiClientSecure tls;
  tls.setCACert(cfg.ca);
  tls.setHandshakeTimeout(10);
  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(6000);
  http.setTimeout(6000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  String url=String("https://")+cfg.host+":"+String(cfg.port)+"/mesh-event";
  if (!http.begin(tls,url)) return -104;
  http.addHeader("Authorization",String("Bearer ")+cfg.token);
  http.addHeader("Content-Type","application/json");
  const int status=http.POST(reinterpret_cast<uint8_t*>(body),strlen(body));
  const int n=http.getSize();
  if ((status==200 || status==201) && n>0 && n<72) {
    WiFiClient *stream=http.getStreamPtr();
    if (stream && stream->readBytes(receipt,size_t(n))==size_t(n)) len=size_t(n);
  }
  http.end();
  return status;
}

void uploader(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    Event event;
    unsigned i;
    {
      Guard lock;
      i=chosen;
      event=journal[i].events[0];
    }
    char reply[72]={};
    size_t len=0;
    int code=post(event,peers[i].id,reply,len);
    WiFi.mode(WIFI_OFF);
    Guard lock;
    Journal next=journal[i]; // includes records added while the request was in flight
    if (acceptReceipt(next,event.seq,code,reply,len) && install(i,next)) {
      ++delivered;
      backoff[i]=0;
    } else {
      if (code==200 || code==201) code=-105;
      backoff[i]=backoff[i] ? min(backoff[i]*2,900000u) : 30000u;
    }
    lastResult=code;
    retryAt[i]=millis()+(backoff[i] ? backoff[i] : 1000);
    uploading=false;
  }
}

bool saveConfig() {
  Peer pending[MaxSensors];
  if (!valid(draft,pending) || (ready && !compatible(cfg,draft))) return false;
  // Pre-create empty slots before making new bindings visible. Existing slots
  // are never replaced during provisioning, even after an interrupted save.
  for (unsigned i=ready ? cfg.count : 0;i<draft.count;++i) {
    Journal j;
    switch (loadItem(slots[i],j)) {
      case BAD: return false;
      case GOOD:
        if (!matches(j,pending[i],false) || j.count || j.high) return false;
        break;
      case MISSING:
        initialise(j,pending[i],false);
        if (!saveItem(slots[i],j)) return false;
        break;
    }
  }
  return saveItem("cfg",draft);
}
void clearDraft() {
  memset(&draft,0,sizeof draft);
  provisioning=false;
}
} // namespace

void trapGatewayBegin() {
  mutex=xSemaphoreCreateMutex();
  if (!mutex || nvs_open("d501",NVS_READWRITE,&storeHandle)!=ESP_OK) return;
  if (!prepareKey("ap",otaKey) || !prepareKey("upload",uploadKey) || !strcmp(otaKey,uploadKey)) {
    otaKey[0]=uploadKey[0]=0;
    Serial.println("D5-01-r3 OTA keys unavailable");
  }
  ReadResult result=loadItem("cfg",cfg);
  if (result==MISSING) {
    writable=true;
    Serial.println("D5-01-r3 waiting for USB configuration");
    return;
  }
  if (result!=GOOD || !valid(cfg,peers)) return;
  for (unsigned i=0;i<cfg.count;++i) {
    if (loadItem(slots[i],journal[i])!=GOOD || !matches(journal[i],peers[i],false) ||
        journal[i].phase!=READY) return;
    retryAt[i]=millis();
  }
  if (xTaskCreate(uploader,"site-tls",16384,nullptr,1,&worker)!=pdPASS) return;
  ready=writable=true;
  trapGatewayStatus();
}

void trapGatewayReceive(const uint8_t *peer, const char *text) {
  if (!ready) return;
  const int i=lookup(peers,cfg.count,peer);
  Event event={};
  Guard lock;
  if (i<0 || !parse(text,event) || event.kind==BAIT) { ++rejected; return; }
  Journal next=journal[i];
  Intake intake=append(next,event);
  if (intake==DUPLICATE) ++duplicates;
  else if (intake==ACCEPTED && install(unsigned(i),next)) ++received;
  else ++rejected;
}

void sitePoll() {
  if (!mutex) return;
  if (provisioning && millis()-stagedAt>60000) clearDraft();
  bool expired=false;
  {
    Guard lock;
    expired=window.expired(millis());
  }
  if (expired) {
    // Resume normal repeating and delivery with a fresh Wi-Fi stack.
    Serial.println("D5-01-r3 OTA session expired");
    ESP.restart();
    return;
  }
  if (!ready || provisioning || saved) return;
  Guard lock;
  if (uploading || window.active) return;
  for (unsigned offset=0;offset<cfg.count;++offset) {
    const unsigned i=(cursor+offset)%cfg.count;
    if (!journal[i].count) { retryAt[i]=millis(); continue; }
    if (int32_t(millis()-retryAt[i])>=0) {
      cursor=(i+1)%cfg.count;
      chosen=i;
      uploading=true;
      xTaskNotifyGive(worker);
      return;
    }
  }
}

const char *siteOtaPassword() { return otaKey[0] ? otaKey : nullptr; }
const char *siteUploadPassword() { return uploadKey[0] ? uploadKey : nullptr; }
bool siteOtaChunk() {
  if (!mutex) return false;
  Guard lock;
  return window.chunk(millis());
}
bool siteStartOta() {
  if (!mutex || !siteOtaPassword() || !siteUploadPassword()) return false;
  Guard lock;
  if (window.active || uploading || provisioning || saved) return false;
  window.active=true;
  window.last=millis();
  return true;
}
bool siteBusy() {
  if (!mutex) return false;
  Guard lock;
  return uploading || provisioning || window.active;
}

void siteCommand(char *command, char *reply, size_t n) {
  snprintf(reply,n,"SITE ERR");
  if (strncmp(command,"site ",5)) return;
  char *s=command+5;
  if (!strcmp(s,"version")) { snprintf(reply,n,"SITE OK D5-01-r3"); return; }
  if (!mutex) return;
  Guard lock;
  if (!strcmp(s,"status")) {
    snprintf(reply,n,"SITE OK %s q=%u,%u,%u,%u rx=%u sent=%u dup=%u reject=%u io=%u last=%d busy=%d ota=%d",
             saved?"reboot":ready?"ready":writable?"setup":"fault",
             unsigned(journal[0].count),unsigned(journal[1].count),
             unsigned(journal[2].count),unsigned(journal[3].count),
             received,delivered,duplicates,rejected,failures,lastResult,int(uploading),int(window.active));
  } else if (!strcmp(s,"ota-key")) {
    if (siteOtaPassword()) snprintf(reply,n,"SITE OK %s",otaKey);
  } else if (!strcmp(s,"upload-key")) {
    if (siteUploadPassword()) snprintf(reply,n,"SITE OK %s",uploadKey);
  } else if (!writable || window.active || saved || uploading) {
    snprintf(reply,n,"SITE ERR unavailable");
  } else if (!strcmp(s,"begin")) {
    clearDraft();
    draft.version=Version;
    provisioning=true;
    stagedAt=millis();
    snprintf(reply,n,"SITE OK");
  } else if (provisioning && !strcmp(s,"commit")) {
    saved=saveConfig();
    clearDraft();
    if (saved) snprintf(reply,n,"SITE OK saved reboot");
  } else if (provisioning && stage(draft,s)) {
    stagedAt=millis();
    snprintf(reply,n,"SITE OK");
  } else {
    clearDraft();
  }
}
void trapGatewayStatus() {
  char cmd[]="site status", reply[160];
  siteCommand(cmd,reply,sizeof reply);
  Serial.println(reply);
}
