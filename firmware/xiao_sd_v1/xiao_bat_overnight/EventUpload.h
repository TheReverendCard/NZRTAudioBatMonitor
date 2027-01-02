#pragma once
#include "HybridPolicy.h"
#include "EventPriority.h"
#include "NightPolicy.h"
#include "Settings.h"
#include "RTBoundedClient.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>

// Posted jobs are legacy/bench transfers. During monitoring the same task
// owns the filesystem and optional network work under the writing flag.
namespace EventUpload {
using Hybrid::Mode;
using Hybrid::Route;
static_assert(!WIFI_BACKUP_HEALTHY_SD && !ENABLE_WIFI_ACTIVITY_NOTICES && ENABLE_DAY_BULK,
              "Use SD primary + daytime recovery. Leave old synchronous backup/notice switches off.");
enum Phase { Idle, Posted, Active, Done };
struct Slot {
  int16_t *pcm=nullptr;
  char wav[200]={};
  DayDelivery::Meta meta{};
  bool bench=false, poll=false, tried=false, ack=false, selected=true;
  float score=NAN;
  uint32_t elapsed=0, classifyUs=0;
  uint64_t finished=0, polled=0;
  bool sendNow=false;
  Mode applied=Mode::Near, requested=Mode::Unchanged;
  int http=-1;
};
static Slot slot;
static std::atomic<int> phase{Idle};
static std::atomic<bool> cancel{false};
static TaskHandle_t workerHandle=nullptr;
static std::atomic<bool> writing{false};
static void (*writeJob)()=nullptr;
static bool network=false;

static Hybrid::Policy policy;
inline void reflect(){
  policy.mode=Settings::current.mode==Settings::Mode::Morning?Mode::Morning:Mode::Near;
}
inline bool strict(){return PRIORITISE_PULSEMIX || Settings::current.mode==Settings::Mode::Strict;}
inline void pollPolicy(){
  const auto next=Settings::fetch(Settings::current,cancel);
  if(next.revision>Settings::current.revision && Settings::apply(next))reflect();
}
static bool classifier=false;
static uint64_t lastPoll=0;
static unsigned submitted=0, delivered=0, marked=0, failed=0, skippedBusy=0, cooling=0;
static unsigned scored=0, flagged=0, deferred=0;
inline bool busy(){return phase.load(std::memory_order_acquire)!=Idle;}
inline void apply(Mode requested) {
  if(Settings::current.revision || requested==Mode::Unchanged||requested==policy.mode)return;
  Preferences p;
  if(!p.begin("v1delivery",false)){Serial.println("V1_MODE storage_unavailable");return;}
  bool stored=p.putUChar("timing",uint8_t(requested))==1;
  p.end();
  if(stored){
    policy.mode=requested;
    Settings::current.mode=requested==Mode::Morning?Settings::Mode::Morning:Settings::Mode::Near;
  }
  Serial.printf("V1_MODE persisted=%d mode=%s\n",stored,Hybrid::label(policy.mode));
}
inline Mode fetch(Mode current) {
  char url[168],id[16];
  if(!Hybrid::controlURL(BACKUP_BASE_URL,url,sizeof(url)))return Mode::Unchanged;
  snprintf(id,sizeof(id),"%012llx",(unsigned long long)ESP.getEfuseMac());
  RTBoundedClient client(2200,&cancel);
  HTTPClient http;
  http.setConnectTimeout(900);http.setTimeout(1100);
  if(!http.begin(client,url))return Mode::Unchanged;
  http.addHeader("Authorization",String("Bearer ")+BACKUP_TOKEN);
  http.addHeader("X-Device",id);
  http.addHeader("X-Upload-Applied",Hybrid::label(current));
  Mode change=Mode::Unchanged;
  if(http.GET()==200){
    int n=http.getSize();
    if(n==7||n==10){
      String token=http.getString();
      if(int(token.length())==n)change=Hybrid::decode(token.c_str(),token.length());
    }
  }
  http.end();
  return change;
}
// Use an existing connection only. Callback is invoked on the main task
// with acquisition stopped, outside transfer and pre-night deadlines.
inline void checkConnected(){
  if(!REMOTE_DELIVERY_CONTROL || busy() || WiFi.status()!=WL_CONNECTED)return;
  cancel.store(false);
  lastPoll=esp_timer_get_time();
  pollPolicy();
  if(!Settings::current.revision && !cancel.load())apply(fetch(policy.mode));
}
inline void transfer(Slot &j) {
  uint64_t t=esp_timer_get_time();
  if(classifier){
    j.selected=EventPriority::priority(j.pcm,j.meta.bytes/sizeof(int16_t),j.score);
    j.selected=!std::isfinite(j.score)||j.score>=Settings::scoreThreshold();
    j.classifyUs=uint32_t(esp_timer_get_time()-t);
  }
  if(!j.sendNow || (strict() && !j.selected) || cancel.load())return;
  char name[224];
  if(!DayDelivery::makeName(name,sizeof(name),j.wav))return;
  j.tried=true;
  WiFi.mode(WIFI_STA);WiFi.setHostname(Resilience::hostname());
  DayLink::prepareStation();
  WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
  WiFi.setScanMethod(WIFI_FAST_SCAN);
  uint32_t start=millis();
  while(!cancel.load() && WiFi.status()!=WL_CONNECTED && uint32_t(millis()-start)<12000)delay(50);
  if(!cancel.load() && WiFi.status()==WL_CONNECTED){
    String url=String(BACKUP_BASE_URL)+"/clip";
    const auto result=DayLink::request(url.c_str(),BACKUP_TOKEN,name,
        reinterpret_cast<const uint8_t*>(j.pcm),j.meta.bytes,j.meta.hash,
        !j.bench && j.meta.valid,j.meta.utc,j.meta.rate,true,DayLink::ms()+20000,&cancel);
    j.ack=result.ok;j.http=result.code;
    if(j.poll && !cancel.load() && WiFi.status()==WL_CONNECTED){
      j.polled=esp_timer_get_time();
      j.requested=fetch(j.applied);
    }
  }
  WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
}
inline void worker(void*) {
  for(;;){
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    if(writing.load(std::memory_order_acquire)){
      writeJob();
      writing.store(false,std::memory_order_release);
      continue;
    }
    if(phase.load(std::memory_order_acquire)!=Posted)continue;
    phase.store(Active,std::memory_order_release);
    uint64_t t=esp_timer_get_time();
    transfer(slot);
    slot.finished=esp_timer_get_time();
    slot.elapsed=uint32_t((slot.finished-t)/1000);
    phase.store(Done,std::memory_order_release);
  }
}
inline void begin(bool configured) {
  network=configured;
  Settings::begin();
  Preferences p;
  if(p.begin("v1delivery",true)){
    if(p.getUChar("timing",uint8_t(Mode::Near))==uint8_t(Mode::Morning))policy.mode=Mode::Morning;
    p.end();
  }
  if(Settings::current.revision)reflect();
  constexpr size_t bytes=CLIP*RECORD_RATIO*sizeof(int16_t);
  constexpr uint32_t caps=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT;
  if(heap_caps_get_free_size(caps)<bytes+320*1024)return;
  slot.pcm=static_cast<int16_t*>(heap_caps_malloc(bytes,caps));
  if(!slot.pcm)return;
  if(xTaskCreatePinnedToCore(worker,"v1event",16384,nullptr,1,&workerHandle,0)!=pdPASS){
    heap_caps_free(slot.pcm);slot.pcm=nullptr;workerHandle=nullptr;return;
  }
  classifier=EventPriority::begin();
}
inline void status(){
  Serial.printf("V1_HYBRID mode=%s slot=%d phase=%d shadow_ready=%d priority_enabled=%d capture_hold=%d submitted=%u ack=%u marked=%u failed=%u busy_deferred=%u cooling_deferred=%u scored=%u flags=%u priority_deferred=%u\n",
    strict()?"strict":Hybrid::label(policy.mode),workerHandle!=nullptr,phase.load(),classifier,strict(),policy.captureHold,submitted,delivered,marked,failed,skippedBusy,cooling,scored,flagged,deferred);
}
// Main task only. No waiting on a healthy recording path.
inline void collect(bool card) {
  if(phase.load(std::memory_order_acquire)!=Done)return; // the main task now owns the completed result
  bool receipt=false;
  if(slot.tried){
    policy.finish(slot.ack,slot.finished);
    if(slot.ack){
      ++delivered;
      if(card)receipt=DayDelivery::commitEventReceipt(slot.wav,slot.meta);
      if(receipt)++marked;
    }else ++failed;
  }
  if(std::isfinite(slot.score)){++scored;if(slot.selected)++flagged;}
  if(strict() && !slot.selected)++deferred;
  logLine("V1_EVENT file=%s tried=%d http=%d ack=%d receipt=%d elapsed_ms=%u pulse_score=%.3f priority=%d score_us=%u",
    slot.wav,slot.tried,slot.http,slot.ack,receipt,unsigned(slot.elapsed),double(slot.score),slot.selected,unsigned(slot.classifyUs));
  if(slot.polled)lastPoll=slot.polled;
  apply(slot.requested);
  cancel.store(false);
  phase.store(Idle,std::memory_order_release);
}
inline bool drain(bool card,bool urgent) {
  uint32_t t=millis();
  if(urgent && busy())cancel.store(true);
  while(busy()){
    collect(card);
    if(!busy())break;
    uint32_t age=millis()-t;
    if(age>=35000)cancel.store(true);
    if(age>=40000){policy.captureHold=true;return false;}
    delay(10);
  }
  return true;
}
inline void captureError(){
  const int state=phase.load(std::memory_order_acquire);
  if(state==Active || state==Posted){policy.captureHold=true;cancel.store(true);}
}
inline void offer(const char *path,const DayDelivery::Meta &m,int16_t *&recordBuffer){
  bool bench=!strncmp(path,"/bench_",7);
  bool night=!strncmp(path,"/night_",7);
  uint64_t now=esp_timer_get_time();
  Route r=policy.choose(DayDelivery::isEvent(path),m.valid,bench||night,workerHandle!=nullptr,busy(),now);
  if(r==Route::Ignore)return;
  if(busy()){++skippedBusy;return;}
  if(r==Route::Cooling)++cooling;
  // Continue shadow scoring with the radio off in morning mode or cooldown.
  if(r!=Route::Try && (!workerHandle || !classifier || policy.captureHold))return;
  if(!m.bytes || m.bytes>CLIP*RECORD_RATIO*sizeof(int16_t) || m.bytes%2 || m.rate!=192000)return;
  Slot next;
  int n=snprintf(next.wav,sizeof(next.wav),"/sd%s",path);
  if(n<0 || n>=int(sizeof(next.wav)))return;
  next.bench=bench;
  next.sendNow=network && r==Route::Try;
  next.meta=m;
  next.applied=policy.mode;
  next.poll=REMOTE_DELIVERY_CONTROL && !Settings::current.revision && !bench && (!lastPoll || now-lastPoll>=900000000ULL);
  next.pcm=recordBuffer;
  recordBuffer=slot.pcm;
  slot=next;
  ++submitted;
  cancel.store(false);
  phase.store(Posted,std::memory_order_release);
  xTaskNotifyGive(workerHandle);
}
}
