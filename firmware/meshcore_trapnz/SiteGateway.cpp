// SPDX-License-Identifier: GPL-3.0-only
// Upgrade for a configured Heltec v3 repeater. No builds contain site secrets.
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <nvs.h>
#include <SPIFFS.h>
#include "Gateway.h"
#include <mbedtls/md.h>
#include "ReceiverChange.h"
#include "BatActivity.h"
#include "BenchTransport.h"
#ifdef SITE_R8
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <new>
#ifdef ARDUINO_ARCH_ESP32
#include <lwip/apps/sntp.h>
#include <esp_arduino_version.h>
#if ESP_ARDUINO_VERSION != ESP_ARDUINO_VERSION_VAL(2,0,17)
#error Review the TLS socket cleanup guard when changing Arduino-ESP32
#endif
#endif
#include "R8Types.h"
#include "R8Radio.h"
#ifdef SITE_R11
#include "R11Telemetry.h"
#ifdef SITE_R12
#include "R12Boot.h"
#include "R12Diagnostics.h"
#include "R12Policy.h"
#endif
#endif
static_assert(SitePeers==r8::MaxStations,"radio registry mismatch");
#endif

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
#ifdef SITE_R12
r12::Diagnostic diag;
#endif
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
// One opt-in bench sender borrows the first unused runtime lane.  Its own
// NVS item holds the state and the complete journal in one commit.  Never
// resize the r6 Config or reuse a permanent j0..j3 for a trial.
constexpr uint32_t TrialOn=0x74370101u, TrialPaused=0x74370102u;
struct TrialRecord { uint32_t mode; Journal data; };
uint32_t trialMode=0;
unsigned laneCount() { return cfg.count+unsigned(trialMode==TrialOn); }

bool trialName(const char *id) {
  return id && !strncmp(id,"bench-",6) && id[6] && strlen(id)<=24 && sensorId(id);
}
bool distinctTrial(const Journal &j,const Peer *permanent,unsigned count) {
  if (lookup(permanent,count,j.owner)>=0) return false;
  for (unsigned i=0;i<count;i++) if (!strcmp(j.sensor,permanent[i].id)) return false;
  return true;
}
bool validTrial(const TrialRecord &r) {
  const Journal &j=r.data;
  if ((r.mode!=TrialOn && r.mode!=TrialPaused) ||
      (r.mode==TrialPaused && j.count) || j.sensor[48] || !trialName(j.sensor) ||
      j.phase!=READY || j.magic!=Magic || j.live || j.count>Capacity ||
      (j.high && !(j.seen&1)) || (!j.high && (j.count || j.seen)) ||
      j.lastState>2) return false;
  uint8_t nz=0;
  for (uint8_t v : j.owner) nz|=v;
  return nz!=0;
}
void mountTrial(const TrialRecord &r) {
  trialMode=r.mode;
  if (r.mode!=TrialOn) return;
  const unsigned i=cfg.count;
  journal[i]=r.data;
  memcpy(peers[i].key,journal[i].owner,32);
  peers[i].id=journal[i].sensor;
  retryAt[i]=millis();
  backoff[i]=0;
}
bool restoreTrial() {
  trialMode=0;
  TrialRecord r={};
  ReadResult result=loadItem("trial7",r);
  if (result==MISSING) return true;
  if (result!=GOOD || !validTrial(r) || !distinctTrial(r.data,peers,cfg.count) ||
      (r.mode==TrialOn && cfg.count>=MaxSensors)) return false;
  mountTrial(r);
  return true;
}
bool saveTrialJournal(const Journal &next) {
  TrialRecord r={TrialOn,next};
  return saveItem("trial7",r);
}
bool canProvision(const Peer *pending,unsigned count) {
  if (!trialMode) return true;
  if (trialMode==TrialOn) return false;
  TrialRecord r={};
  return loadItem("trial7",r)==GOOD && validTrial(r) &&
         r.mode==TrialPaused && distinctTrial(r.data,pending,count);
}

#ifdef SITE_R8
#include "R8Runtime.h"
#endif
void resources(const char *prefix,char *reply,size_t n) {
  nvs_stats_t stats={};
  const int entries=nvs_get_stats(nullptr,&stats)==ESP_OK ? int(stats.free_entries) : -1;
  const size_t total=SPIFFS.totalBytes(), used=SPIFFS.usedBytes();
  const int fs=(total && used<=total) ? int(total-used) : -1;
  const uint32_t stack=worker ? uxTaskGetStackHighWaterMark(worker) : 0;
  snprintf(reply,n,"%s heap=%u min=%u block=%u fs=%d nvs=%d stack=%u io=%u",
           prefix,unsigned(ESP.getFreeHeap()),unsigned(ESP.getMinFreeHeap()),
           unsigned(ESP.getMaxAllocHeap()),fs,entries,unsigned(stack),failures);
}

// Under Guard, after USB dispatch or authenticated, non-shared admin checks.
// Trial enrolment never grants MeshCore permissions or changes the NAS.
void trialCommand(char *s,char *reply,size_t n,bool usb) {
  const char *ok=usb ? "SITE OK" : "RX";
  const char *err=usb ? "SITE ERR" : "RX error";
  snprintf(reply,n,"%s trial",err);
  if (!ready || saved) return;
  TrialRecord r={};
  if (trialMode && (loadItem("trial7",r)!=GOOD || !validTrial(r) || r.mode!=trialMode)) {
    snprintf(reply,n,"%s trial storage",err);
    return;
  }
  if (!strcmp(s,"trial")) {
    if (!trialMode) snprintf(reply,n,"%s trial=none",ok);
    else snprintf(reply,n,"%s trial=%s id=%s q=%u high=%lu",ok,
                  trialMode==TrialOn?"active":"paused",r.data.sensor,
                  unsigned(r.data.count),static_cast<unsigned long>(r.data.high));
    return;
  }
  if (provisioning || uploading || window.active || change.phase!=ReceiverChange::IDLE ||
      !writable || failures) {
    snprintf(reply,n,"%s trial busy or fault",err);
    return;
  }
  if (!strncmp(s,"trial on ",9)) {
    char *key=s+9;
    char *id=strchr(key,' ');
    if (!id || id-key!=64 || !trialName(id+1) || cfg.count>=MaxSensors) return;
    *id++=0;
    const Binding entry={key,id};
    Peer p={};
    if (!configure(&p,&entry,1)) return;
    if (!trialMode) {
      initialise(r.data,p,false);
    } else if (!matches(r.data,p,false)) {
      // Only an unused and explicitly paused trial can be corrected.
      if (trialMode!=TrialPaused || r.data.high || r.data.count) return;
      initialise(r.data,p,false);
    }
    if (!distinctTrial(r.data,peers,cfg.count)) return;
    r.mode=TrialOn;
  } else if (!strncmp(s,"trial off ",10) && trialMode && !strcmp(s+10,r.data.sensor)) {
    if (r.data.count || (trialMode==TrialOn && journal[cfg.count].count)) {
      snprintf(reply,n,"%s trial queue not empty",err);
      return;
    }
    r.mode=TrialPaused;
  } else return;
  if (trialMode!=r.mode) {
    if (!saveItem("trial7",r)) {
      ++failures;
      snprintf(reply,n,"%s trial write failed, verify after reboot",err);
      return;
    }
    mountTrial(r);
  }
  snprintf(reply,n,"%s trial=%s id=%s q=%u high=%lu",ok,
           trialMode==TrialOn?"active":"paused",r.data.sensor,
           unsigned(r.data.count),static_cast<unsigned long>(r.data.high));
}

bool install(unsigned i, const Journal &next) {
  if (i>=laneCount() ||
      !(i==cfg.count ? saveTrialJournal(next) : saveItem(slots[i],next))) {
    ++failures;
    return false;
  }
  journal[i]=next;
  return true;
}

// Only the worker touches Wi-Fi during delivery or a challenge. No queue lock
// spans network I/O. The candidate is frozen throughout the PROBE phase.
bool needsClock() {
  const time_t utc=time(nullptr);
#ifdef SITE_R8
  return utc<1796083200 || utc>=2145916800;
#else
  return utc<1796083200;
#endif
}
#ifdef SITE_R8
// The first network job after a cold boot normally sets the clock. On a
// quiet gateway allow one time-only attempt, never a periodic Wi-Fi loop.
bool bootClockPending=false, clockOnly=false;
uint32_t bootClockDue=0;
void pollBootClock() {
  if (!bootClockPending || uploading || line::fault || int32_t(millis()-bootClockDue)<0) return;
  bootClockPending=false;
  if (!needsClock()) return;
  clockOnly=uploading=true;
  xTaskNotifyGive(worker);
}
#endif
int connectSite(const char *ssid=cfg.ssid,const char *password=cfg.wifi) {
#ifdef SITE_R12
  diag.joining();
#endif
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA)) return -101;
  WiFi.setAutoReconnect(false);
  WiFi.begin(ssid,password);
  uint32_t start=millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-start<12000) delay(100);
  if (WiFi.status()!=WL_CONNECTED) {
#ifdef SITE_R12
    diag.timeout();
#endif
    return -102;
  }
#ifdef SITE_R12
  diag.connected();
#endif
  // Upstream's cold boot fallback is March 2026. Catch that as well as epoch.
  if (needsClock()) {
#ifdef SITE_R8
    if (line::active && *line::policy.ntp) configTime(0,0,line::policy.ntp,"pool.ntp.org");
    else
#endif
    configTime(0,0,"pool.ntp.org","time.cloudflare.com");
    start=millis();
    while (needsClock() && millis()-start<9000) delay(100);
#if defined(SITE_R8) && defined(ARDUINO_ARCH_ESP32)
    sntp_stop();
#endif
    if (needsClock()) return -103;
  }
  return 0;
}

#ifdef SITE_R8
// Arduino-ESP32 2.0.17 (espressif/arduino-esp32#13284). HTTPClient can
// stop its borrowed client before the client's own destructor calls stop().
// stop_ssl_socket zeroes the context, making a later stop close VFS fd 0,
// which may now belong to the queue. Keep the base class's invalid sentinel
// after every virtual stop, including error paths. The base destructor then
// sees -1. Do not change certificate checks or patch the installed framework.
class SiteTlsClient final : public WiFiClientSecure {
 public:
  void stop() override {
    WiFiClientSecure::stop();
    sslclient->socket=-1;
  }
};
#else
using SiteTlsClient=WiFiClientSecure;
#endif

int request(bool probe, char *body, char *receipt, size_t &len, size_t capacity=72) {
  SiteTlsClient tls;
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
  if ((status==200 || status==201) && n>0 && size_t(n)<capacity) {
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

#ifdef SITE_R8
#include "R8Delivery.h"
#ifdef SITE_R12
#include "R12Wifi.h"
#endif
#endif
void runUpload() {
#ifdef SITE_R12
  if (wifi12::run()) return;
#endif
#ifdef SITE_R8
  // All real jobs call connectSite(), including checks and shared batches.
  // Retries for real work remain governed by the normal backoff.
  {
    Guard lock;
    bootClockPending=false;
  }
  if (clockOnly) {
    connectSite();
    WiFi.mode(WIFI_OFF);
    Guard lock;
    clockOnly=uploading=false;
    return;
  }
  if (line::active && change.phase!=ReceiverChange::PROBE) { line::runBatch(); return; }
#endif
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
#ifdef SITE_R12
  r12boot::workerReady();
#endif
  for (;;) {
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    runUpload();
  }
}

bool saveConfig() {
  Peer pending[MaxSensors];
  if (!valid(draft,pending) || !canProvision(pending,draft.count) || (ready && !compatible(cfg,draft))) return false;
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
#ifdef SITE_R12
bool siteWifiSubmit(const char *s,size_t sn,const char *p,size_t pn) {
  return wifi12::submit(s,sn,p,pn);
}
#endif

void trapGatewayBegin() {
  mutex=xSemaphoreCreateMutex();
  if (!mutex || nvs_open("d501",NVS_READWRITE,&storeHandle)!=ESP_OK) return;
  ReadResult result=loadItem("cfg",cfg);
#ifdef SITE_R8
  line::loadIncident();
#ifdef SITE_R12
  // This upgrade is for an existing shared gateway. Do not generate keys or
  // provision a new identity on a trial whose persistent state is missing.
  if (r12boot::pending() && (result!=GOOD || line::pristine())) return;
#endif
  // Never provision a blank gateway or rotate keys over a live/partial store.
  if (!line::pristine() && (result!=GOOD || loadItem("ap",otaKey)!=GOOD ||
      loadItem("upload",uploadKey)!=GOOD)) {
    otaKey[0]=uploadKey[0]=0;
    line::stopLine();
    return;
  }
#endif
  if (!prepareKey("ap",otaKey) || !prepareKey("upload",uploadKey) || !strcmp(otaKey,uploadKey)) {
    otaKey[0]=uploadKey[0]=0;
    Serial.println("D5-01-r7 OTA keys unavailable");
  }
  if (result==MISSING) {
    TrialRecord orphan={};
    if (loadItem("trial7",orphan)!=MISSING) return;
    writable=true;
    Serial.println("D5-01-r7 waiting for USB configuration");
    return;
  }
  if (result!=GOOD || !valid(cfg,peers)) return;
  for (unsigned i=0;i<cfg.count;++i) {
    if (loadItem(slots[i],journal[i])!=GOOD || !matches(journal[i],peers[i],false) ||
        journal[i].phase!=READY) return;
    retryAt[i]=millis();
  }
  if (!restoreTrial()) return;
#ifdef SITE_R8
  if (!line::restore()) return;
#endif
  if (xTaskCreate(uploader,"site-tls",16384,nullptr,1,&worker)!=pdPASS) return;
#ifdef SITE_R8
  bootClockPending=!line::stage.state && needsClock();
  bootClockDue=millis()+30000u;
#endif
  ready=writable=true;
#ifdef SITE_R12
  diag.init();
  line::loadTiming();
  wifi12::begin();
#endif
  trapGatewayStatus();
}

#ifdef SITE_R8

// Site-only peers never enter the upstream login or command handler.
static bool sharedLocked() { return line::active || line::fault || line::stage.state; }
bool siteLineActive() {
  if (!mutex) return false;
  Guard lock;
  return sharedLocked();
}
int siteCandidates(uint8_t hash,int *out,int base) {
  if (!mutex) return 0;
  Guard lock;
  if (!line::online()) return 0;
  int n=0;
  for (unsigned i=0;i<line::pool.registered();++i)
    if (line::enabled[i] && line::prefix[i]==hash) out[n++]=base+int(i);
  return n;
}
bool siteKey(unsigned index,uint8_t *key) {
  if (!mutex) return false;
  Guard lock;
  if (!line::online()) return false;
  linestore::Station st={};
  if (!line::good(line::pool.describe(index,st)) || st.paused) return false;
  memcpy(key,st.key,32);
  return true;
}
bool siteRecord(const uint8_t *key,const uint8_t *data,size_t size,bool direct,
                char *response,size_t cap
#ifdef SITE_R12
                ,float rssi,float snr,uint32_t heardAt
#endif
                ) {
#ifdef SITE_R12
  if (r12boot::pending()) return false;
#endif
  if (!mutex || !ready || !key || !data || size<9 || data[4]>>2) return false;
  Guard lock;
  if (!line::online() || window.active || saved || provisioning) return false;
  size_t n=size;
  while (n>5 && data[n-1]==0) --n;
  char text[96];
  if (size-n>15 || n<=5 || n-5>=sizeof text || memchr(data+5,0,n-5)) return false;
  memcpy(text,data+5,n-5); text[n-5]=0;
  linestore::Station st={};
  if (!line::good(line::pool.lookup(key,st)) || st.paused) { ++rejected; return false; }
  const bool first=!line::pending();
  if (st.role==linestore::Role::tank) {
    const time_t utc=time(nullptr);
    if (!line::tanks[st.index] || !line::tanks[st.index]->accept(text,direct,millis(),
            utc>=1796083200?uint32_t(utc):0)) { ++rejected; return false; }
    ++received;
    line::cooldown[st.index].reset();
#ifdef SITE_R12
    line::links[st.index].note(heardAt,rssi,snr,direct);
#endif
    line::schedule(true,first);
    return false; // latest-value RAM cache is never a durable acknowledgement
  }
  linestore::Result rc=line::pool.ingest(key,text);
  Event event={};
  if (rc==linestore::Result::duplicate) ++duplicates;
  else if (line::good(rc)) ++received;
  else { ++rejected; ++line::refused; return false; }
  if (!parseField(text,event)) return false;
#ifdef SITE_R12
  line::links[st.index].note(heardAt,rssi,snr,direct);
  if (rc!=linestore::Result::duplicate) {
    line::spans[st.index].observe(st,event,millis());
    line::scheduleEvent(event.kind,first);
  }
#else
  if (rc!=linestore::Result::duplicate) line::schedule(event.kind==SPRUNG || event.kind==BatActivity,first);
#endif
  if (!direct || !response || !cap) return false;
  int len=snprintf(response,cap,"R8 STORED %s %lu",st.id,(unsigned long)event.seq);
  return len>0 && size_t(len)<cap;
}

#endif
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
#ifdef SITE_R8
  if (siteLineActive()) return;
#endif
  if (!ready) return;
  Event event={};
  Guard lock;
#ifdef SITE_R8
  if (sharedLocked()) return;
#endif
  const int i=lookup(peers,laneCount(),peer);
  if (i<0 || !parseField(text,event) || event.kind==BAIT) { ++rejected; return; }
  Journal next=journal[i];
  Intake intake=append(next,event);
  if (intake==DUPLICATE) ++duplicates;
  else if (intake==ACCEPTED && install(unsigned(i),next)) ++received;
  else ++rejected;
}

void sitePoll() {
#ifdef SITE_R12
  if (r12boot::pending() && !r12boot::poll(ready && worker && mutex && line::online() &&
      !line::stage.state && failures==line::recovered && otaKey[0] && uploadKey[0] &&
      siteAdminPathOK())) return;
#endif
  if (!mutex) return;
  if (provisioning && millis()-stagedAt>60000) clearDraft();
  bool expired=false;
  {
    Guard lock;
#ifdef SITE_R12
    if (ready && line::active) line::countBoot();
    if (wifi12::poll()) return;
#endif
    expired=window.expired(millis());
  }
  if (expired) {
    // Resume normal repeating and delivery with a fresh Wi-Fi stack.
    Serial.println("D5-01-r7 OTA session expired");
    ESP.restart();
    return;
  }
  if (!ready || provisioning || saved) return;
  Guard lock;
  if (uploading || window.active) return;
#ifdef SITE_R8
  if (line::fault) {
    if (change.expired(millis())) change.clear();
    if (change.phase==ReceiverChange::IDLE) line::recoverIdle();
#ifdef SITE_R12
    if (line::fault && change.phase==ReceiverChange::IDLE) line::pollFault();
#endif
    return;
  }
  if (line::stage.state) return;
#endif
  if (change.expired(millis())) change.clear();
  if (change.phase==ReceiverChange::PROBE) {
    uploading=true;
    xTaskNotifyGive(worker);
    return;
  }
  if (change.phase!=ReceiverChange::IDLE) return;
#ifdef SITE_R8
  if (line::active) { line::poll(); pollBootClock(); return; }
#endif
  const unsigned lanes=laneCount();
  for (unsigned offset=0;offset<lanes;++offset) {
    const unsigned i=(cursor+offset)%lanes;
    if (!journal[i].count) { retryAt[i]=millis(); continue; }
    if (int32_t(millis()-retryAt[i])>=0) {
      cursor=(i+1)%lanes;
      chosen=i;
      uploading=true;
      xTaskNotifyGive(worker);
      return;
    }
  }
#ifdef SITE_R8
  pollBootClock();
#endif
}

const char *siteOtaPassword() { return otaKey[0] ? otaKey : nullptr; }
const char *siteUploadPassword() { return uploadKey[0] ? uploadKey : nullptr; }
bool siteOtaChunk() {
  if (!mutex) return false;
  Guard lock;
#ifdef SITE_R12
  if (!wifi12::otaChunk()) return false;
#endif
  return window.chunk(millis());
}
bool siteStartOta() {
#ifdef SITE_R12
  if (r12boot::pending()) return false;
#endif
  if (!mutex || !siteOtaPassword() || !siteUploadPassword()) return false;
  Guard lock;
  if (window.active || uploading || provisioning || saved || change.phase!=ReceiverChange::IDLE) return false;
#ifdef SITE_R8
  if (!ready || line::fault || line::stage.state || failures!=line::recovered || (line::active && line::pending())) return false;
  for (unsigned i=0;i<laneCount();++i) if (journal[i].count) return false;
#endif
  window.active=true;
  window.last=millis();
  return true;
}
bool siteBusy() {
#ifdef SITE_R12
  if (r12boot::pending()) return true;
#endif
  if (!mutex) return false;
  Guard lock;
  return uploading || provisioning || window.active || change.phase!=ReceiverChange::IDLE;
}

void siteCommand(char *command, char *reply, size_t n) {
  snprintf(reply,n,"SITE ERR");
  if (strncmp(command,"site ",5)) return;
#ifdef SITE_R12
  if (r12boot::pending()) return;
#endif
  char *s=command+5;
  if (!strcmp(s,"version")) { snprintf(reply,n,"SITE OK D5-01-r7"); return; }
  if (!mutex) return;
  Guard lock;
  if (!strcmp(s,"status")) {
#ifdef SITE_R8
    if (sharedLocked()) {
      snprintf(reply,n,"SITE OK %s peers=%u q=%u rx=%u sent=%u dup=%u reject=%u io=%u last=%d busy=%d ota=%d",
               !ready || !line::online()?"fault":"ready",line::pool.registered(),line::pending(),
               received,delivered,duplicates,rejected,failures,lastResult,int(uploading),int(window.active));
      return;
    }
#endif
    snprintf(reply,n,"SITE OK %s q=%u,%u,%u,%u rx=%u sent=%u dup=%u reject=%u io=%u last=%d busy=%d ota=%d",
             saved?"reboot":ready?"ready":writable?"setup":"fault",
             unsigned(journal[0].count),unsigned(journal[1].count),
             unsigned(journal[2].count),unsigned(journal[3].count),
             received,delivered,duplicates,rejected,failures,lastResult,int(uploading),int(window.active));
#ifdef SITE_R8
  } else if (!strcmp(s,"fault")) {
    line::report("SITE OK",reply,n);
#endif
  } else if (!strcmp(s,"resources")) {
    resources("SITE OK",reply,n);
  } else if (!strcmp(s,"trial") || !strncmp(s,"trial ",6)) {
#ifdef SITE_R8
    if (sharedLocked()) { snprintf(reply,n,"SITE ERR use site line"); return; }
#endif
    trialCommand(s,reply,n,true);
  } else if (!strcmp(s,"ota-key")) {
    if (siteOtaPassword()) snprintf(reply,n,"SITE OK %s",otaKey);
  } else if (!strcmp(s,"upload-key")) {
    if (siteUploadPassword()) snprintf(reply,n,"SITE OK %s",uploadKey);
#ifdef SITE_R8
  } else if (!strcmp(s,"line") || !strncmp(s,"line ",5)) {
    line::command(s,reply,n,true);
  } else if (sharedLocked()) {
    snprintf(reply,n,"SITE ERR line mode");
#endif
  } else if (!writable || window.active || saved || uploading || change.phase!=ReceiverChange::IDLE) {
    snprintf(reply,n,"SITE ERR unavailable");
  } else if (!strcmp(s,"begin") && trialMode==TrialOn) {
    snprintf(reply,n,"SITE ERR pause trial first");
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
#ifdef SITE_R12
  if (r12boot::pending()) return;
  if (!strcmp(s,"wifi")) { wifi12::status(reply,n); return; }
#endif
#ifdef SITE_R8
  // Authenticated, read-only diagnostics stay available while writes are frozen.
  if (!strcmp(s,"fault")) { line::report("RX",reply,n); return; }
  if (line::fault) {
    if (!strcmp(s,"resources")) resources("RX",reply,n);
    else if (!strcmp(s,"line")) line::command(command+3,reply,n,false);
    else snprintf(reply,n,"RX storage fault, use rx fault");
    return;
  }
#endif
  if (!ready || saved) {
    snprintf(reply,n,"D5-01-r7 %s",saved?"reboot":writable?"USB setup required":"fault");
    return;
  }
  if (!uploading && change.expired(millis())) change.clear();
  unsigned queued=0;
  for (unsigned i=0;i<laneCount();++i) queued+=journal[i].count;
#ifdef SITE_R8
  if (line::active) queued=line::pending();
  if (line::stage.state && strcmp(s,"line") && strcmp(s,"resources")) {
    snprintf(reply,n,"RX line=pending, USB recovery required");
    return;
  }
#endif
  if (change.phase!=ReceiverChange::IDLE && !change.owned(admin)) {
    snprintf(reply,n,"RX busy with another admin");
    return;
  }
  if (!strcmp(s,"resources")) {
    resources("RX",reply,n);
    return;
  }
#ifdef SITE_R8
  if (!strcmp(s,"line") || !strncmp(s,"line ",5)) {
    line::command(command+3,reply,n,false);
    return;
  }
#endif
  if (!strcmp(s,"trial") || !strncmp(s,"trial ",6)) {
#ifdef SITE_R8
    if (line::active) { snprintf(reply,n,"RX use rx line show 0"); return; }
#endif
    trialCommand(command+3,reply,n,false);
    return;
  }
  if (!strcmp(s,"status")) {
    if (change.phase==ReceiverChange::IDLE) {
      char hash[65]={};
      fingerprint(cfg.ca,hash);
      snprintf(reply,n,"D5-01-r7 active %s:%u CA %.16s peers=%u q=%u check=%d",
               cfg.host,unsigned(cfg.port),hash,
#ifdef SITE_R8
               line::active?line::pool.registered():
#endif
               laneCount(),queued,lastCheck);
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
    for (unsigned i=0;i<laneCount();++i) {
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
