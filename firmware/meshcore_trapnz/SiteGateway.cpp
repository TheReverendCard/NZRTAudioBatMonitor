// SPDX-License-Identifier: GPL-3.0-only
// Upgrade for a configured Heltec v3 repeater. No builds contain site secrets.
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <nvs.h>
#include "Gateway.h"
#include <mbedtls/md.h>
#include "ReceiverChange.h"
#include "BatActivity.h"
#include "BenchTransport.h"

namespace {
using namespace site;
Config cfg={}, draft={};
Peer peers[MaxSensors];
Journal journal[MaxSensors];
const char *const slots[MaxSensors]={"j0","j1","j2","j3"};
nvs_handle_t storeHandle;
char otaKey[25]={}, uploadKey[25]={};
Maintenance window={};
ReceiverChange change={};
int lastCheck=0;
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

// Only the worker touches Wi-Fi during delivery or a challenge. No queue lock
// spans network I/O. The candidate is frozen throughout the PROBE phase.
int connectSite() {
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA)) return -101;
  WiFi.setAutoReconnect(false);
  WiFi.begin(cfg.ssid,cfg.wifi);
  uint32_t start=millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-start<12000) delay(100);
  if (WiFi.status()!=WL_CONNECTED) return -102;
  // Upstream's cold boot fallback is March 2026. Catch that as well as epoch.
  const time_t floorTime=1796083200; // 2026-12-01 UTC
  if (time(nullptr)<floorTime) {
    configTime(0,0,"pool.ntp.org","time.cloudflare.com");
    start=millis();
    while (time(nullptr)<floorTime && millis()-start<9000) delay(100);
    if (time(nullptr)<floorTime) return -103;
  }
  return 0;
}

int request(bool probe, char *body, char *receipt, size_t &len) {
  WiFiClientSecure tls;
  tls.setCACert(probe ? change.ca : cfg.ca);
  tls.setHandshakeTimeout(10);
  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(6000);
  http.setTimeout(6000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  String url=String("https://")+(probe ? change.host : cfg.host)+":"+
             String(probe ? change.port : cfg.port)+(probe ? "/mesh-check" : "/mesh-event");
  if (!http.begin(tls,url)) return -104;
  if (!probe) http.addHeader("Authorization",String("Bearer ")+cfg.token);
  http.addHeader("Content-Type",probe ? "text/plain" : "application/json");
  const int status=http.POST(reinterpret_cast<uint8_t*>(body),strlen(body));
  const int n=http.getSize();
  if ((status==200 || status==201) && n>0 && n<72) {
    WiFiClient *stream=http.getStreamPtr();
    if (stream && stream->readBytes(receipt,size_t(n))==size_t(n)) len=size_t(n);
  }
  http.end();
  return status;
}

void hexText(const uint8_t *data, size_t len, char *out) {
  static const char digits[]="0123456789abcdef";
  for (size_t i=0;i<len;++i) {
    *out++=digits[data[i]>>4];
    *out++=digits[data[i]&15];
  }
  *out=0;
}
bool fingerprint(const char *pem, char *hash) {
  uint8_t digest[32];
  const auto *info=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!info || mbedtls_md(info,reinterpret_cast<const uint8_t*>(pem),strlen(pem),digest)) return false;
  hexText(digest,sizeof digest,hash);
  return true;
}

// Only the fresh challenge crosses the proposed connection. Bind the proof to
// the actual listener and CA so a different server cannot relay it unchanged.
int proveReceiver(char *hash, char *confirmation) {
  uint8_t random[20], mac[32];
  char nonce[33], message[160], expected[65], response[72]={};
  esp_fill_random(random,sizeof random); // Wi-Fi active
  hexText(random,16,nonce);
  if (!fingerprint(change.ca,hash)) return -106;
  // The receiver proof is a wire protocol. Keep the r4 domain across firmware updates.
  const int n=snprintf(message,sizeof message,"D5-01-r4 receiver %s %s %s:%u",
                       nonce,hash,change.host,unsigned(change.port));
  const auto *info=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!info || n<=0 || size_t(n)>=sizeof message ||
      mbedtls_md_hmac(info,reinterpret_cast<const uint8_t*>(cfg.token),64,
                      reinterpret_cast<const uint8_t*>(message),size_t(n),mac)) return -106;
  hexText(mac,sizeof mac,expected);
  size_t len=0;
  const int status=request(true,nonce,response,len);
  if (status!=200) return status;
  if (len!=64) return -107;
  unsigned diff=0;
  for (size_t i=0;i<64;++i) diff|=unsigned(expected[i]^response[i]);
  if (diff) return -107;
  hexText(random+16,4,confirmation);
  return 200;
}

void runUpload() {
  Event event={};
  unsigned i;
  bool probe;
  {
    Guard lock;
    probe=change.phase==ReceiverChange::PROBE;
    i=chosen;
    if (!probe) event=journal[i].events[0];
  }
  char reply[72]={}, hash[65]={}, confirmation[9]={};
  size_t len=0;
  int code=connectSite();
  if (!code) {
    if (probe) code=proveReceiver(hash,confirmation);
    else {
      char body[320];
      code=fieldPayload(event,peers[i].id,body,sizeof body) ? request(false,body,reply,len) : -100;
    }
  }
  WiFi.mode(WIFI_OFF);
  Guard lock;
  uploading=false;
  if (probe) {
    if (change.checkOnly) {
      lastCheck=code;
      change.clear();
    } else change.finishProbe(code,hash,confirmation,millis());
    return;
  }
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
}

void uploader(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    runUpload();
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
    Serial.println("D5-01-r6 OTA keys unavailable");
  }
  ReadResult result=loadItem("cfg",cfg);
  if (result==MISSING) {
    writable=true;
    Serial.println("D5-01-r6 waiting for USB configuration");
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

void site::receiveFieldPlain(const uint8_t *peer, const uint8_t *data, size_t len) {
  if (!peer || !data || len<9) return;
  if (memcmp(data+5,"BA1,",4)) {
    trapbridge::receivePlain(peer,data,len);
    return;
  }
  // Skip MeshCore's timestamp and flags. Only trailing zero padding is valid.
  while (len>9 && !data[len-1]) --len;
  char text[BatFrameSize];
  if (len-5>=sizeof text || memchr(data+5,0,len-5)) return;
  memcpy(text,data+5,len-5);
  text[len-5]=0;
  trapGatewayReceive(peer,text);
}

void trapGatewayReceive(const uint8_t *peer, const char *text) {
  if (!ready) return;
  const int i=lookup(peers,cfg.count,peer);
  Event event={};
  Guard lock;
  if (i<0 || !parseField(text,event) || event.kind==BAIT) { ++rejected; return; }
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
    Serial.println("D5-01-r6 OTA session expired");
    ESP.restart();
    return;
  }
  if (!ready || provisioning || saved) return;
  Guard lock;
  if (uploading || window.active) return;
  if (change.expired(millis())) change.clear();
  if (change.phase==ReceiverChange::PROBE) {
    uploading=true;
    xTaskNotifyGive(worker);
    return;
  }
  if (change.phase!=ReceiverChange::IDLE) return;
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
  if (window.active || uploading || provisioning || saved || change.phase!=ReceiverChange::IDLE) return false;
  window.active=true;
  window.last=millis();
  return true;
}
bool siteBusy() {
  if (!mutex) return false;
  Guard lock;
  return uploading || provisioning || window.active || change.phase!=ReceiverChange::IDLE;
}

void siteCommand(char *command, char *reply, size_t n) {
  snprintf(reply,n,"SITE ERR");
  if (strncmp(command,"site ",5)) return;
  char *s=command+5;
  if (!strcmp(s,"version")) { snprintf(reply,n,"SITE OK D5-01-r6"); return; }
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
  } else if (!writable || window.active || saved || uploading || change.phase!=ReceiverChange::IDLE) {
    snprintf(reply,n,"SITE ERR unavailable");
  } else if (!strcmp(s,"begin")) {
    clearDraft();
    draft.version=Version;
    provisioning=true;
    stagedAt=millis();
    snprintf(reply,n,"SITE OK");
  } else if (provisioning && (!strcmp(s,"commit") || !strcmp(s,"commit receiver-only"))) {
    saved=(!strcmp(s,"commit receiver-only") == (draft.count==0)) && saveConfig();
    clearDraft();
    if (saved) snprintf(reply,n,"SITE OK saved reboot");
  } else if (provisioning && stage(draft,s)) {
    stagedAt=millis();
    snprintf(reply,n,"SITE OK");
  } else {
    clearDraft();
  }
}
void siteAdmin(const uint8_t *admin, char *command, char *reply, size_t n) {
  snprintf(reply,n,"RX error");
  if (!mutex || !admin || strncmp(command,"rx ",3)) return;
  Guard lock;
  const char *s=command+3;
  if (!ready || saved) {
    snprintf(reply,n,"D5-01-r6 %s",saved?"reboot":writable?"USB setup required":"fault");
    return;
  }
  if (!uploading && change.expired(millis())) change.clear();
  unsigned queued=0;
  for (unsigned i=0;i<cfg.count;++i) queued+=journal[i].count;
  if (change.phase!=ReceiverChange::IDLE && !change.owned(admin)) {
    snprintf(reply,n,"RX busy with another admin");
    return;
  }
  if (!strcmp(s,"status")) {
    if (change.phase==ReceiverChange::IDLE) {
      char hash[65]={};
      fingerprint(cfg.ca,hash);
      snprintf(reply,n,"D5-01-r6 active %s:%u CA %.16s peers=%u q=%u check=%d",
               cfg.host,unsigned(cfg.port),hash,unsigned(cfg.count),queued,lastCheck);
    } else if (change.phase==ReceiverChange::VERIFIED) {
      snprintf(reply,n,"RX verified %s:%u -> %s:%u CA %.16s q=%u confirm: rx %s %s",
               cfg.host,unsigned(cfg.port),change.host,unsigned(change.port),change.digest,
               queued,queued?"move":"apply",change.code);
    } else {
      const char *phase=change.phase==ReceiverChange::EDIT?"editing":
                        change.phase==ReceiverChange::PROBE?"testing":"failed";
      snprintf(reply,n,"RX %s %s:%u -> %s:%u lines=%u q=%u result=%d",
               phase,cfg.host,unsigned(cfg.port),change.host,unsigned(change.port),
               change.lines,queued,change.result);
    }
    return;
  }
  if (provisioning || window.active || uploading || change.phase==ReceiverChange::PROBE) {
    snprintf(reply,n,"RX busy, retry later");
    return;
  }
  if (!strcmp(s,"cancel")) {
    change.clear();
    snprintf(reply,n,"RX cancelled, active receiver unchanged");
  } else if (!strcmp(s,"check")) {
    if (!change.begin(admin,cfg.host,cfg.port,millis(),true) || !change.probe(cfg)) return;
    lastCheck=0;
    snprintf(reply,n,"RX checking active receiver, use rx status");
  } else if (!strncmp(s,"begin ",6)) {
    char *ip=command+9;
    char *port=strchr(ip,' ');
    if (!port) return;
    *port++=0;
    uint32_t p;
    if (!number(port,p) || !change.begin(admin,ip,p,millis())) return;
    snprintf(reply,n,"RX editing %s:%u for 10 min, q=%u",ip,unsigned(p),queued);
  } else if (!strncmp(s,"ca ",3)) {
    char *index=command+6;
    char *line=strchr(index,' ');
    if (!line) return;
    *line++=0;
    uint32_t idx;
    if (!number(index,idx) || !change.addLine(idx,line)) {
      snprintf(reply,n,"RX invalid CA line, next=%u",change.lines);
      return;
    }
    snprintf(reply,n,"RX CA lines=%u",change.lines);
  } else if (!strcmp(s,"test")) {
    if (change.probe(cfg)) snprintf(reply,n,"RX testing, use rx status");
  } else if (!strncmp(s,"apply ",6) || !strncmp(s,"move ",5)) {
    const bool move=s[0]=='m';
    if (!change.permits(admin,s+(move ? 5 : 6),move,queued,millis())) {
      snprintf(reply,n,"RX unconfirmed, use rx status");
      return;
    }
    draft=cfg;
    change.copyEndpoint(draft);
    Peer checked[MaxSensors];
    if (!valid(draft,checked) || !saveItem("cfg",draft)) {
      ++failures;
      clearDraft();
      change.clear();
      snprintf(reply,n,"RX save failed, verify after reboot");
      return;
    }
    change.copyEndpoint(cfg);
    clearDraft();
    change.clear();
    lastCheck=200;
    for (unsigned i=0;i<cfg.count;++i) {
      backoff[i]=0;
      retryAt[i]=millis();
    }
    snprintf(reply,n,"RX saved %s:%u q=%u",cfg.host,unsigned(cfg.port),queued);
  }
}

void trapGatewayStatus() {
  char cmd[]="site status", reply[160];
  siteCommand(cmd,reply,sizeof reply);
  Serial.println(reply);
}
