#include "GuardSignals.h"
#include "RTClipLease.h"
#include "WildlifeML.h"
#include "PassContinuation.h"
#include "WildlifeMic.h"
#include "WildlifeDetector.h"
#include "WildlifeTime.h"
#include "WildlifeJournal.h"
#include "WildlifeUploadConfig.h"
#include "RTFeatures.h"
#include "RTOverlapReference.h"
#include "RTModel.h"
#include "RTPCMCodec.h"
#include "PulseMixFull.h"
#include "V3Scorer.h"
#include "pulse_train.h"
#include "DeliveryPolicy.h"
#include "ClipScoring.h"
#include "BA1.h"
#include <Preferences.h>
#include <SPIFFS.h>
#include <HTTPClient.h>
#include "RTBoundedClient.h"
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <mbedtls/sha256.h>
#include <atomic>
#include <new>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "WildlifeDay.h"
namespace WildlifeDay { void benchWake(uint32_t seconds); }
namespace WildlifeMic {void compareCounters(bool start,const char* stage);}
namespace WildlifeTime {bool compareNetworkIdle();}
namespace WildlifeML { uint32_t clipOwnerSeq(); namespace {
constexpr size_t PRE=48000, TOTAL=384000;
enum State:uint8_t { FREE,FILLING,READY,SCORING,RESULT,UPLOAD,OWNED };
struct Clip {
 RTClipLease lease;
 bool loadProbe=false;
 bool equipmentTest=false;
 const char* scoreReason="pending";
 uint32_t featureUs=0,modelUs=0,waitUs=0,chunkUs=0;
 std::atomic<uint8_t> state{FREE};int16_t* pcm=nullptr;size_t n=0;
 uint32_t run=0,seq=0,start=0,trigger=0,us=0,queued=0,retryAt=0;uint8_t attempts=0;
 RTFeatures::Profile profile;
 unsigned passCfg=8;
 bool rawBench=false,captureComplete=false,valid=false,active=false,wav=false,test=false;float probability=NAN;float threshold=0;
 tiers::ClipScore shadow;
 tiers::Mode shadowMode=tiers::Legacy;
 uint32_t queuedUs=0, shadowWaitUs=0;
 bool shadowValid=false;
 const char* shadowReason="unavailable"; uint32_t shadowUs=0;
 tiers::Span span;                     // DSP publishes at READY
 unsigned passOrdinal=0; uint32_t continuationParent=0; bool passQueued=false,passPressure=false;
 bool hold=false, fallback=false;      // main-loop only
};
// One independent diagnostic buffer. Only the DSP writes PCM, and the main
// loop owns HTTP, command handling and retries. State publishes buffer ownership.
enum ScanState : uint8_t { Empty, Armed, Sampling, Captured };
std::atomic<ScanState> scanState{Empty};
Clip scan;
uint32_t scanId=0, missingSamples=0, scanDue=0, requestTime=0, nextScanAttempt=0;
uint32_t benchEnd=0, period=0, lastSampleBlock=0;
bool bench=false, announced=false;
enum CompareStage : unsigned { Normal, Capture, Score, Send };
std::atomic<unsigned> stage{Normal};
std::atomic<bool> preparing{false};
uint32_t stageStart=0, baseline=0, diagnosticSeq=0;
bool issued=false;
const char* stageName(unsigned s){return s==Capture?"capture":s==Score?"score":s==Send?"send":"normal";}
std::atomic<bool> benchRaw{false};
const char* scanSource="manual";
std::atomic<bool> inferenceEnabled{true},loadRequest{false};
 std::atomic<uint32_t> scoreSkipped{0},scoreValid{0},loadBusy{0};
 bool savedInference=true,savedWav=false,savedActive=false;
 std::atomic<bool> loadActive{false};
 std::atomic<bool> loadRunning{false};
 bool loadInject=false; // DSP-owned only
 uint32_t loadEnd=0;
 std::atomic<uint32_t> loadNext{0};
 std::atomic<uint32_t> loadSeq{0x80000000UL};
 char loadPhase[16]="none";
 void loadStop();
 constexpr size_t CLIP_SLOTS=5;
 RtPass::Policy passPolicy;
 RtPass::ClipSequence fieldCaptureSeq;
 uint32_t passDecisionGroup=0; bool passStrong=false;
 std::atomic<uint32_t> continuationCount{0}, continuationPressure{0}, continuationRollover{0};
 bool continuationAdmission=false; unsigned continuationOrdinal=0; uint32_t continuationParent=0;
 Clip clips[CLIP_SLOTS];int16_t* ring=nullptr;size_t ringAt=0,ringN=0;
float* hotWorkspace=nullptr;
uint8_t* transferBuffer=nullptr;
bool packedSupported=false;
uint32_t nextTransportCheck=0;
float* workspace=nullptr;RTModel::Model* model=nullptr;TaskHandle_t task=nullptr;
pm::Scorer* pulseScorer=nullptr; Scorer* v3Scorer=nullptr;
bool shadowReady=false;
// A local idle-only change applies to the next capture. No tuning over RF.
tiers::Mode policy=tiers::Selective;
tiers::Sequence spans;
uint64_t pcmCount=0; // DSP owner, resets at each gap.
tiers::Group alerts;
uint32_t lastCapture=0;
struct Counts {
 uint32_t scored=0, filtered=0, wouldFilter=0, unknown=0, allowed=0;
 uint32_t hits=0, groups=0, unsynced=0, protectedWav=0;
} counts;
std::atomic<bool> enabled{false},activeMode{false},wavEnabled{false};
std::atomic<uint32_t> skipped{0},gaps{0},completed{0};
uint32_t session=0,nextNet=0,acked=0,failed=0,networkFailures=0,nextControl=10000;char modelHash[65]="builtin-wav-mlp-v01";char fetchHash[65]={};
int modelSlot=-1;
portMUX_TYPE modelGate=portMUX_INITIALIZER_UNLOCKED;bool mutating=false;
void yieldWorker(){vTaskDelay(1);}
void hashBytes(const uint8_t* p,size_t n,char hex[65]) {uint8_t h[32];mbedtls_sha256_ret(p,n,h,0);for(int i=0;i<32;++i)sprintf(hex+2*i,"%02x",h[i]);hex[64]=0;}
bool idle(){for(auto& c:clips)if(c.state.load()!=FREE)return false;return true;}
struct Mutation {
 bool ok;
 Mutation(){portENTER_CRITICAL(&modelGate);ok=!mutating&&idle();if(ok)mutating=true;portEXIT_CRITICAL(&modelGate);}
 ~Mutation(){if(ok){portENTER_CRITICAL(&modelGate);mutating=false;portEXIT_CRITICAL(&modelGate);}}
};
void note(const char* text){Serial.println(text);WildlifeJournal::Writer f;if(f){f.println(text);f.close();}}
// Inside the WildlifeML namespace. Only the ML worker uses these timers.
uint32_t overlapWaitUs = 0;
void overlapYield() {
 const int64_t begin = esp_timer_get_time();
 yieldWorker();
 overlapWaitUs += uint32_t(esp_timer_get_time() - begin);
}

void runOverlapTrial(Clip& clip, float* current) {
 float reference[165];
 static bool cachedFirst = false;
 bool referenceOK = false, cachedOK = false;
 uint32_t elapsed[2] = {}, waits[2] = {};
 for (int pass = 0; pass < 2; ++pass) {
  const unsigned cached = cachedFirst ? (1 - pass) : pass;
  overlapWaitUs = 0;
  const int64_t begin = esp_timer_get_time();
  if (cached) cachedOK = RTFeatures::compute(clip.pcm, clip.n, workspace, current, overlapYield);
  else referenceOK = ReferenceFeatures::compute(clip.pcm, clip.n, workspace, reference, overlapYield);
  elapsed[cached] = uint32_t(esp_timer_get_time() - begin);
  waits[cached] = overlapWaitUs;
 }
 const bool same = referenceOK && cachedOK && memcmp(reference,current,sizeof(reference)) == 0;
 Serial.printf("NZRT OVERLAP result=%s order=%s old_us=%lu cached_us=%lu old_wait_us=%lu cached_wait_us=%lu samples=%lu\n",
   same ? "MATCH" : "FAIL", cachedFirst ? "cached_first" : "old_first",
   (unsigned long)elapsed[0], (unsigned long)elapsed[1], (unsigned long)waits[0],
   (unsigned long)waits[1], (unsigned long)clip.n);
 cachedFirst = !cachedFirst;
}

struct ScoreBudget {
 Clip& clip; int64_t started=esp_timer_get_time(),lastYield=started,lastCheck=started;
 uint32_t wait=0,peakChunk=0;
 explicit ScoreBudget(Clip& c):clip(c){}
 static bool check(void* ptr) {
  auto& b=*static_cast<ScoreBudget*>(ptr);int64_t now=esp_timer_get_time();
  b.peakChunk=std::max(b.peakChunk,uint32_t(now-b.lastCheck));b.lastCheck=now;
  if(!b.clip.test && !inferenceEnabled.load()){b.clip.scoreReason="disabled";return false;}
  if(RtWatch::sig().audioPressure.load()){b.clip.scoreReason="audio_pressure";return false;}
  if(now-b.started>30000000LL){b.clip.scoreReason="deadline";return false;}
  if(now-b.lastYield>=4000){
   int64_t before=esp_timer_get_time();vTaskDelay(1);
   b.wait+=uint32_t(esp_timer_get_time()-before);b.lastYield=esp_timer_get_time();
  }
  return true;
 }
};
bool scoreOne(Clip& c) {
   if(c.state.load()!=OWNED || !c.lease.claim())return false;const int64_t started=esp_timer_get_time();
   c.probability=NAN;c.scoreReason="complete";
   if(c.test && c.seq==UINT32_MAX){
    float features[165];runOverlapTrial(c,features);
    c.scoreReason="overlap_test";c.valid=false;c.lease.score.store(RTClipLease::Done);return true;
   }
   ScoreBudget budget{c};float features[165];c.profile={};
   const bool featuresOK=ScoreBudget::check(&budget) &&
     RTFeatures::compute(c.pcm,c.n,workspace,features,nullptr,ScoreBudget::check,&budget,hotWorkspace,&c.profile,[](){return uint32_t(esp_timer_get_time());});
   c.featureUs=uint32_t(esp_timer_get_time()-started);
   if(featuresOK && ScoreBudget::check(&budget)){
    if(c.test){for(int i=0;i<164;++i)if(fabsf(features[i])>1e-5f)c.valid=false;
      if(fabsf(features[164]-log1pf(float(RTFeatures::MAX_FRAMES)))>1e-5f)c.valid=false;}
    const int64_t modelStart=esp_timer_get_time();
    c.probability=RTModel::score(*model,features);
    c.modelUs=uint32_t(esp_timer_get_time()-modelStart);
   }else if(!strcmp(c.scoreReason,"complete"))c.scoreReason="invalid_features";
   c.valid=c.valid && featuresOK && std::isfinite(c.probability);
   c.threshold=model->threshold;c.us=uint32_t(esp_timer_get_time()-started);
   c.waitUs=budget.wait;c.chunkUs=budget.peakChunk;
   if(!c.valid)++scoreSkipped;else ++scoreValid;
   ++completed;c.lease.score.store(RTClipLease::Done);return true;
}
void worker(void*) {
 for(;;){bool worked=false;
  for(auto& c:clips)worked=scoreOne(c)||worked;
  vTaskDelay(pdMS_TO_TICKS(worked?1:20));
 }
}
// The second reader owns an immutable lease. Processing must stop on pressure
// or timeout. Only the main loop can decide to release a WAV or send it.
struct ShadowBudget {
 int64_t started=esp_timer_get_time(), lastYield=started;
 uint32_t queued;
 const char* reason="complete";
 explicit ShadowBudget(uint32_t when):queued(when){}
 static bool check(void* ptr) {
  auto& b=*static_cast<ShadowBudget*>(ptr); const int64_t now=esp_timer_get_time();
  if(RtWatch::sig().audioPressure.load()){b.reason="audio_pressure";return false;}
  if(uint32_t(millis()-b.queued)>=tiers::budgetMs){b.reason="deadline";return false;}
  if(now-b.lastYield>=4000){vTaskDelay(1);b.lastYield=esp_timer_get_time();}
  return true;
 }
};
bool shadowOne(Clip& c) {
 if(c.state.load()!=OWNED || !c.lease.claimShadow())return false;
 ShadowBudget budget{c.queued};
 c.shadowWaitUs=uint32_t(budget.started)-c.queuedUs;
 c.shadowValid=false;
 c.shadowReason="unavailable";
 if(pulseScorer && v3Scorer && c.captureComplete && c.n==TOTAL) {
  bool ok=tiers::scoreClip(c.shadowMode,c.pcm,*v3Scorer,*pulseScorer,c.shadow,
       ShadowBudget::check,&budget,[](){return uint32_t(esp_timer_get_time());});
  // A cooperative checkpoint can yield across the deadline. Check again
  // before publishing the result, even for a V3-only decision.
  if(ok && RtWatch::sig().audioPressure.load()) {ok=false;budget.reason="audio_pressure";}
  if(ok && uint32_t(millis()-c.queued)>=tiers::budgetMs) {ok=false;budget.reason="deadline";}
  c.shadowValid=ok && tiers::scoredDecision(true,c.shadow,c.shadowMode).known;
  c.shadowReason=c.shadowValid?"complete":(!strcmp(budget.reason,"complete")?"invalid_score":budget.reason);
 }
 c.shadowUs=uint32_t(esp_timer_get_time()-budget.started);
 c.lease.shadow.store(RTClipLease::Done);return true;
}
void shadowWorker(void*) {
 for(;;){bool worked=false;for(auto& c:clips)worked=shadowOne(c)||worked;vTaskDelay(pdMS_TO_TICKS(worked?1:20));}
}
bool loadFile(const char* path,const char* expected,RTModel::Model& dest) {
 File f=SPIFFS.open(path,FILE_READ);if(!f||f.size()!=RTModel::BYTES)return false;
 uint8_t* data=(uint8_t*)heap_caps_malloc(RTModel::BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!data)return false;
 bool ok=f.read(data,RTModel::BYTES)==RTModel::BYTES;f.close();char hash[65];hashBytes(data,RTModel::BYTES,hash);
 ok=ok&&strcmp(hash,expected)==0&&RTModel::decode(data,RTModel::BYTES,dest);free(data);return ok;
}
bool saveBool(const char* key,bool value){Preferences p;if(!p.begin("nzrt-ml",false))return false;bool ok=p.putBool(key,value)>0;p.end();return ok;}
bool fetchModel() {
 // No concurrent model reader; held clips must be processed/discarded first.
 if(!WildlifeMic::daytimeStandby())return false;
 Mutation mutation;if(!mutation.ok)return false;
 RTBoundedClient client;HTTPClient http;http.setConnectTimeout(2000);http.setTimeout(5000);
 if(!http.begin(client,String(NZRT_UPLOAD_URL)+"/rt-model/"+fetchHash))return false;
 http.addHeader("Authorization",String("Bearer ")+NZRT_UPLOAD_TOKEN);
 int code=http.GET();if(code!=200||http.getSize()!=int(RTModel::BYTES)){http.end();return false;}
 if(SPIFFS.totalBytes()-SPIFFS.usedBytes()<393216UL+RTModel::BYTES){http.end();return false;}
 int slot=modelSlot==0?1:0;String path=String("/rt_model")+slot+".bin";
 File f=SPIFFS.open(path,FILE_WRITE);if(!f){http.end();return false;}
 int written=http.writeToStream(&f);f.flush();f.close();http.end();
 auto* candidate=(RTModel::Model*)heap_caps_malloc(sizeof(RTModel::Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 bool ok=candidate&&written==int(RTModel::BYTES)&&loadFile(path.c_str(),fetchHash,*candidate);
 if(ok){Preferences p;ok=p.begin("nzrt-ml",false);if(ok){
   // Selection is a single NVS string containing slot and hash. Old model remains rollback.
   String selection=String(slot)+":"+fetchHash;ok=p.putString("selection",selection)>0;p.end();}
  if(ok){*model=*candidate;strcpy(modelHash,fetchHash);modelSlot=slot;activeMode=false;note("NZRT MODEL updated mode=shadow");}}
 free(candidate);if(!ok)SPIFFS.remove(path);return ok;
}
uint32_t pollInterval() {
 return bench || period || millis()<600000UL ? 10000UL : 1800000UL;
}
const char* lastScanEvent="NONE";
void reportScan(const char* event) {
 lastScanEvent=event;
 char line[240];
 snprintf(line,sizeof(line),"NZRT TEST session=%08lx run=0 seq=%lu source=%s result=%s",
     (unsigned long)session,(unsigned long)scanId,scanSource,event);
 note(line);
}
bool requestScan(bool scheduled) {
 if(!scan.pcm){note("NZRT TEST rejected=no_diagnostic_buffer");return false;}
 if(scanState.load()!=Empty){note("NZRT TEST rejected=previous_clip_pending");return false;}
 if(!bench) WildlifeDay::testWake();
 scanSource=scheduled?"periodic":"manual";++scanId;
 scan.seq=scanId;scan.run=0;scan.n=0;scan.attempts=0;missingSamples=0;
 requestTime=millis();nextScanAttempt=requestTime;announced=false;
 scanState.store(Armed);reportScan("ARMED");return true;
}
bool testCommand(const char* cmd) {
 if(stage.load()!=Normal){note("NZRT TEST rejected=comparison_active");return false;}
 if(!strcmp(cmd,"record now"))return requestScan(false);
 if(!strcmp(cmd,"test on")){
   bench=true;benchRaw.store(true);benchEnd=millis()+3600000UL;
   WildlifeDay::benchWake(3600);nextNet=nextControl=millis();
   note("NZRT TEST bench=ON duration_s=3600");return true;
 }
 if(!strcmp(cmd,"test off")){
   bench=false;benchRaw.store(false);period=0;WildlifeDay::autoMode();note("NZRT TEST bench=OFF periodic=OFF");return true;
 }
 if(!strcmp(cmd,"scan off")){period=0;note("NZRT TEST periodic=OFF");return true;}
 if(!strncmp(cmd,"scan every ",11)){
   char* end=nullptr;long seconds=strtol(cmd+11,&end,10);
   if(*end || seconds<10 || seconds>86400){note("NZRT TEST invalid_interval range_s=10..86400");return false;}
   period=uint32_t(seconds)*1000;scanDue=millis();note("NZRT TEST periodic=ON");return true;
 }
 return false;
}

void memoryStatus(Print& out) {
 char b[384];snprintf(b,sizeof(b),"NZRT MEMORY uptime_ms=%lu internal_free=%lu internal_min=%lu internal_largest=%lu psram_free=%lu psram_min=%lu psram_largest=%lu",
 (unsigned long)millis(),
 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT),
 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT),
 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));out.println(b);
}
void controlStatus(char* msg,size_t n){
 snprintf(msg,n,"NZRT WORK inference=%u wav=%u mode=%s load=%u load_running=%u interval_s=10 period_s=%lu bench=%u idle=%u valid=%lu skipped=%lu probes=%lu probe_busy=%lu",
  unsigned(inferenceEnabled.load()),unsigned(wavEnabled.load()),activeMode.load()?"active":"shadow",unsigned(loadActive),unsigned(loadRunning),
  (unsigned long)(period/1000),unsigned(bench),unsigned(idle()),(unsigned long)scoreValid.load(),(unsigned long)scoreSkipped.load(),(unsigned long)(loadSeq.load()-0x80000000UL),(unsigned long)loadBusy.load());
}
bool workCommand(const String& cmd){
 if(cmd=="health status"){memoryStatus(Serial);char b[512];controlStatus(b,sizeof(b));Serial.println(b);WildlifeJournal::ramStatus(b,sizeof(b),session);Serial.println(b);return true;}
 if(cmd!="infer on" && cmd!="infer off")return false;
 if(loadActive){note("NZRT WORK rejected=load_test_active");return false;}
 bool on=cmd=="infer on";
 if(!saveBool("infer",on)){note("NZRT WORK rejected=NVS");return false;}
 inferenceEnabled=on;char b[512];controlStatus(b,sizeof(b));note(b);return true;
}
void loadStop(){
 loadRunning=false;loadRequest.store(false);
 if(!loadActive)return;
 loadActive=false;inferenceEnabled=savedInference;wavEnabled=savedWav;activeMode=savedActive;
 bench=false;benchRaw=false;period=0;WildlifeDay::autoMode();
 note("NZRT LOAD stopped=1 settings_restored=1 schedule=auto");
}
bool loadCommand(const char* cmd){
 if(!strcmp(cmd,"status")){char b[512];controlStatus(b,sizeof(b));Serial.println(b);return true;}
 if(!strcmp(cmd,"start")){
  if(loadActive || bench || period || preparing || stage.load()!=Normal || !enabled || !WildlifeTime::valid() || !idle()){
   note("NZRT LOAD rejected=requires_idle_clock_normal_mode");return true;}
  savedInference=inferenceEnabled;savedWav=wavEnabled;savedActive=activeMode;
  loadActive=true;loadRunning=false;loadEnd=millis()+3600000UL;
  bench=true;benchEnd=loadEnd;benchRaw=false;activeMode=false;
  WildlifeDay::benchWake(3600);nextControl=nextNet=0;
  note("NZRT LOAD started=1 max_seconds=3600 real_scoring=1");return true;
 }
 if(!strcmp(cmd,"stop")){loadStop();return true;}
 if(!loadActive){note("NZRT LOAD rejected=not_started");return true;}
 if(!strcmp(cmd,"pause")){loadRunning=false;loadRequest=false;note("NZRT LOAD paused=1");return true;}
 if(!strcmp(cmd,"finish")){
  if(loadRunning || !idle()){note("NZRT LOAD WAIT drain_pending");return true;}
  WildlifeMic::compareCounters(false,loadPhase);note("NZRT LOAD finished=1");return true;
 }
 if(!strncmp(cmd,"phase ",6) && strlen(cmd)==9 && (cmd[6]=='0'||cmd[6]=='1') && cmd[7]==' ' && (cmd[8]=='0'||cmd[8]=='1')){
  if(loadRunning || !idle()){note("NZRT LOAD WAIT drain_pending");return true;}
  inferenceEnabled=cmd[6]=='1';wavEnabled=cmd[8]=='1';
  snprintf(loadPhase,sizeof(loadPhase),"load%c%c",cmd[6],cmd[8]);
  WildlifeMic::compareCounters(true,loadPhase);loadNext=millis()+3000;loadRunning=true;
  Serial.printf("NZRT LOAD phase=%s inference=%u wav=%u\n",loadPhase,unsigned(inferenceEnabled.load()),unsigned(wavEnabled.load()));return true;
 }
 note("NZRT LOAD rejected=unknown");return true;
}
void loadTick(){
 if(!loadActive)return;
 if(int32_t(millis()-loadEnd)>=0){loadStop();return;}
}

bool passCommand(const String& cmd){
 char msg[448];
 if(cmd=="pass status"){WildlifeDetector::passStatus(msg,sizeof(msg));note(msg);return true;}
 for(unsigned a=0;a<3;++a)for(unsigned s=0;s<4;++s){
   if(s==a+1)continue;
   const bool assist=cmd.startsWith("pass assist ");
   if(assist && !a)continue;
   if(cmd!=String(assist?"pass assist ":"pass ")+WildlifeDetector::passName(a)+" "+(s?WildlifeDetector::passName(s-1):"off"))continue;
   unsigned cfg=a+4*s+(assist?16:0);
   if(RtWatch::sig().forceLegacy.load() && cfg!=0){note("NZRT GUARD selection_locked_until_power_cycle");return false;}
   if(!WildlifeDetector::preparePass(cfg)){note("NZRT FIRST_PASS error=resource");return false;}
   Preferences p;if(!p.begin("nzrt-ml",false))return false;
   bool saved=p.getUInt("pass2",255)==cfg || p.putUInt("pass2",cfg)>0;p.end();
   if(saved)WildlifeDetector::requestPass(cfg);
   WildlifeDetector::passStatus(msg,sizeof(msg));note(msg);
   return saved && WildlifeDetector::passApplied(cfg);
 }
 note("NZRT FIRST_PASS invalid_selection");return false;
}

void pollControl() {
 nextControl=millis()+pollInterval();
 if(int32_t(millis()-nextTransportCheck)>=0){
  nextTransportCheck=millis()+1800000UL;
  RTBoundedClient transport;HTTPClient caps;caps.setConnectTimeout(2000);caps.setTimeout(3000);
  if(caps.begin(transport,String(NZRT_UPLOAD_URL)+"/rt-transport-version")){
   caps.addHeader("Authorization",String("Bearer ")+NZRT_UPLOAD_TOKEN);
   int code=caps.GET();if(code==200 && caps.getSize()<=32)packedSupported=caps.getString()=="RTPCM1";else if(code==404)packedSupported=false;
   caps.end();
  }
  Serial.printf("NZRT TRANSPORT lossless_peer=%u buffer=%u raw_fallback=1\n",unsigned(packedSupported),unsigned(transferBuffer!=nullptr));
 }
 char device[13];snprintf(device,sizeof(device),"%012llx",(unsigned long long)ESP.getEfuseMac());
 RTBoundedClient client;HTTPClient http;http.setConnectTimeout(2000);http.setTimeout(3000);
 if(!http.begin(client,String(NZRT_UPLOAD_URL)+"/rt-control/"+device))return;
 http.addHeader("Authorization",String("Bearer ")+NZRT_UPLOAD_TOKEN);
 int code=http.GET();
 if(code!=200||http.getSize()<34||http.getSize()>220){http.end();if(code!=204){char line[96];snprintf(line,sizeof(line),"NZRT CONTROL poll_http=%d check_receiver=1",code);note(line);}return;}
 String body=http.getString();http.end();int sep=body.indexOf('\n');if(sep!=32)return;
 String id=body.substring(0,32),cmd=body.substring(33);cmd.trim();
 for(int i=0;i<32;++i)if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')))return;
 Preferences p;String last="";if(p.begin("nzrt-ml",true)){last=p.getString("control","");p.end();}
 bool ok=last==id && !cmd.startsWith("pass ") && cmd!="health status";
 if(!ok){
  if(cmd.startsWith("infer ") || cmd=="health status")ok=workCommand(cmd);
  else if(loadActive)ok=false;
  else if(cmd.startsWith("pass "))ok=passCommand(cmd);
  else if(cmd=="record now" || cmd=="test on" || cmd=="test off" || cmd=="scan off" || cmd.startsWith("scan every ")){ok=testCommand(cmd.c_str());}
  else if(cmd=="wav on"||cmd=="wav off"){
   bool on=cmd=="wav on";ok=saveBool("wav",on);if(ok)wavEnabled=on;
  } else if(cmd=="mode shadow"||cmd.startsWith("mode active ")) {
   bool active=cmd.startsWith("mode active ");
   if(!active||(enabled.load()&&cmd.substring(12)==modelHash)){
    ok=p.begin("nzrt-ml",false);if(ok){ok=p.putString("promoted",active?modelHash:"")>0;p.end();}if(ok)activeMode=active;
   }
  } else if(cmd.startsWith("model fetch ")){
   String h=cmd.substring(12);bool valid=h.length()==64;
   for(int i=0;valid&&i<64;++i)valid=(h[i]>='0'&&h[i]<='9')||(h[i]>='a'&&h[i]<='f');
   if(valid&&enabled.load()){
    ok=p.begin("nzrt-ml",false);if(ok){ok=p.putString("fetch",h)>0;p.end();}if(ok)strcpy(fetchHash,h.c_str());
   }
  }
  if(ok && last!=id){bool saved=p.begin("nzrt-ml",false);if(saved){saved=p.putString("control",id)>0;p.end();}ok=saved;}
 }
 if(!ok){note("NZRT CONTROL rejected_or_deferred=1");return;}
 if(http.begin(client,String(NZRT_UPLOAD_URL)+"/rt-control-ack/"+device)){
  http.addHeader("Authorization",String("Bearer ")+NZRT_UPLOAD_TOKEN);http.addHeader("Content-Type","text/plain");
  if(cmd.startsWith("pass ")){char msg[448];WildlifeDetector::passStatus(msg,sizeof(msg));http.addHeader("X-NZRT-Pass",msg);}
  char health[512];controlStatus(health,sizeof(health));http.addHeader("X-NZRT-Work",health);
  WildlifeJournal::ramStatus(health,sizeof(health),session);http.addHeader("X-NZRT-Journal",health);
  int result=http.POST(id);http.end();note(result==200?"NZRT CONTROL accepted ack=OK":"NZRT CONTROL accepted ack=RETRY");
 }
}
bool upload(Clip& c) {
 // PCM16 at 192kHz; dedicated route prevents the SD receiver's 96kHz wrapping.
 uint32_t h=2166136261u;const uint8_t* bytes=(const uint8_t*)c.pcm;size_t n=c.n*2;
 for(size_t i=0;i<n;++i)h=(h^bytes[i])*16777619u;
 const uint8_t* body=bytes;size_t bodyBytes=n;bool packed=false;
 if(packedSupported && transferBuffer){
  size_t size=RTPCMCodec::encodedSize(c.pcm,c.n);
  if(size && size<n && RTPCMCodec::encode(c.pcm,c.n,transferBuffer,n)==size){body=transferBuffer;bodyBytes=size;packed=true;}
 }
 char hash[9],device[13],name[128],stamp[32];snprintf(hash,sizeof(hash),"%08lx",(unsigned long)h);
 snprintf(device,sizeof(device),"%012llx",(unsigned long long)ESP.getEfuseMac());
 uint32_t utc=WildlifeTime::epochForUptime(c.start);
 // Header UTC remains authoritative. Receiver constructs NZ local display filename.
 snprintf(name,sizeof(name),"%lu_%08lx_%lu_%lu.wav",(unsigned long)utc,(unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq);
 snprintf(stamp,sizeof(stamp),"%llu",(unsigned long long)utc*1000000ULL);
 RTBoundedClient client;HTTPClient http;http.setConnectTimeout(2000);http.setTimeout(8000);
 bool diagnostic=&c==&scan || (c.loadProbe && !c.equipmentTest);
 const char* route=diagnostic?"/rt-test-clip":"/rt-clip";
 if(!http.begin(client,String(NZRT_UPLOAD_URL)+route)){Serial.printf("NZRT HTTP route=%s stage=begin failed=1\n",route);return false;}
 if(diagnostic){
   http.addHeader("X-Test-Source",c.loadProbe?"load_probe":scanSource);
   http.addHeader("X-Missing-Samples",String((unsigned long)(c.loadProbe?0:missingSamples)));
 }
 http.addHeader("Authorization",String("Bearer ")+NZRT_UPLOAD_TOKEN);http.addHeader("Content-Type","application/octet-stream");
 if(packed){http.addHeader("X-PCM-Encoding","rtpcm1");http.addHeader("X-PCM-Bytes",String((unsigned long)n));}
 http.addHeader("X-Name",name);http.addHeader("X-Device",device);http.addHeader("X-FNV1a",hash);
 http.addHeader("X-Sample-Rate","192000");http.addHeader("X-Start-UTC-Us",stamp);http.addHeader("X-Capture-Valid",c.captureComplete?"1":"0");
 if(!diagnostic)http.addHeader("X-Pass-Policy",(c.passCfg&16)?"assist":"selected");
 if(!diagnostic)http.addHeader("X-First-Pass",WildlifeDetector::passName(c.passCfg&3));
 if(c.rawBench || c.equipmentTest)http.addHeader("X-Test-Source","bench_candidate");
 http.addHeader("X-Firmware","NZRT-J6-GUARD-9-PASS15");http.addHeader("X-Model",modelHash);
 uint32_t transferStart=millis();int code=http.POST((uint8_t*)body,bodyBytes);bool ok=code==200&&http.getString()==String("OK ")+hash;
 char transferLog[384];snprintf(transferLog,sizeof(transferLog),"NZRT HTTP session=%08lx run=%lu route=%s seq=%lu code=%d ack_match=%d deadline=%u elapsed_ms=%lu send_calls=%lu blocked_calls=%lu sent_bytes=%lu rssi=%d",(unsigned long)session,(unsigned long)c.run,route,(unsigned long)c.seq,code,ok,unsigned(client.timedOut()),(unsigned long)(millis()-transferStart),(unsigned long)client.sendCalls,(unsigned long)client.blockedCalls,(unsigned long)client.bytesSent,int(WiFi.RSSI()));note(transferLog);
 http.end();return ok;
}
}
bool passCaptureBusy(){for(auto& c:clips)if(c.state.load()==FILLING)return true;return scanState.load()==Sampling;}
bool begin(uint32_t id) {
 if(!RtWatch::sig().forceLegacy.load()){Preferences p;if(p.begin("nzrt-ml",true)){unsigned cfg=p.getUInt("pass2",p.getUInt("pass1",8));p.end();WildlifeDetector::requestPass(cfg);}}
 session=id;
 if(RtWatch::sig().forceLegacy.load()){WildlifeDetector::requestPass(0);note("NZRT GUARD recovery=legacy_only ml=off wav=off prefs_preserved=1");return false;}
 // Audio model operation requires PSRAM; original detector continues if unavailable.
 ring=(int16_t*)heap_caps_malloc(PRE*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 workspace=(float*)heap_caps_malloc(RTFeatures::WORK_FLOATS*4,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 hotWorkspace=(float*)heap_caps_malloc(RTFeatures::HOT_FLOATS*4,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
 model=(RTModel::Model*)heap_caps_malloc(sizeof(RTModel::Model),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 for(auto& c:clips)c.pcm=(int16_t*)heap_caps_malloc(TOTAL*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 bool clipMemory=true;for(auto& c:clips)clipMemory=clipMemory && c.pcm;
 if(!ring||!workspace||!hotWorkspace||!model||!clipMemory){
  free(ring);ring=nullptr;free(workspace);workspace=nullptr;free(hotWorkspace);hotWorkspace=nullptr;free(model);model=nullptr;for(auto& c:clips){free(c.pcm);c.pcm=nullptr;}
  note("NZRT ML unavailable reason=PSRAM original_detector=ON");return false;}
 note("NZRT FEATURES version=WAV-SCHEMA-1-Q33-CACHED scratch=internal bytes=22528 numeric_schema=unchanged");
 RTModel::builtin(*model);bool recoveryFallback=false;Preferences p;
 if(p.begin("nzrt-ml",true)){
  inferenceEnabled=p.getBool("infer",true);wavEnabled=p.getBool("wav",false);String selection=p.getString("selection","");
  const unsigned mode=p.getUInt("tiers1",tiers::Selective);
  policy=mode<=tiers::Broad?static_cast<tiers::Mode>(mode):tiers::Shadow;
  if(selection.length()==66&&(selection[0]=='0'||selection[0]=='1')&&selection[1]==':'){
   int slot=selection[0]-'0';String path=String("/rt_model")+slot+".bin";
   if(loadFile(path.c_str(),selection.c_str()+2,*model)){modelSlot=slot;strcpy(modelHash,selection.c_str()+2);}
   else {RTModel::builtin(*model);recoveryFallback=true;note("NZRT MODEL fallback=builtin invalid_saved_model=1");}}
  activeMode=!recoveryFallback&&p.getString("promoted","")==modelHash;
  String pending=p.getString("fetch","");if(pending.length()==64 && pending!=modelHash)strcpy(fetchHash,pending.c_str());p.end();}
 // DSP and the Wi-Fi driver already occupy core 0. Run low-priority scoring
 // on core 1, below the priority-18 microphone reader and priority-3 guard.
 if(xTaskCreatePinnedToCore(worker,"rt_mlp",8192,nullptr,1,&task,1)!=pdPASS){note("NZRT ML unavailable reason=TASK original_detector=ON");return false;}
 void* pulseMem=heap_caps_malloc(sizeof(pm::Scorer),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 void* v3Mem=heap_caps_malloc(sizeof(Scorer),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(pulseMem && v3Mem){
  pulseScorer=new(pulseMem) pm::Scorer(); v3Scorer=new(v3Mem) Scorer();
  pulseScorer->init();v3Scorer->init();
  shadowReady=xTaskCreatePinnedToCore(shadowWorker,"rt_dual",8192,nullptr,1,nullptr,1)==pdPASS;
 }
 if(!shadowReady){free(pulseMem);free(v3Mem);pulseScorer=nullptr;v3Scorer=nullptr;note("NZRT DUAL unavailable upload_all=1 alerts=0");}
 scan.pcm=(int16_t*)heap_caps_malloc(TOTAL*sizeof(int16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 // Optional fixed transport scratch; never allocate per upload or use capture
 // buffers for encoding. Keep at least 512 KiB of PSRAM beyond this buffer.
 if(heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)>TOTAL*2+524288UL)
   transferBuffer=(uint8_t*)heap_caps_malloc(TOTAL*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 enabled=true;status();return true;
}
// The DSP worker owns this staging area. Flush at trigger and gap boundaries.
constexpr size_t CHUNK=128;
static int16_t staged[CHUNK];
static size_t stagedN=0;
static std::atomic<uint32_t> shortHistory{0};
static void flushPcm() {
 if(!stagedN)return;
 pcmCount+=stagedN;
 const size_t first=std::min(stagedN,PRE-ringAt);
 memcpy(ring+ringAt,staged,first*sizeof(int16_t));
 memcpy(ring,staged+first,(stagedN-first)*sizeof(int16_t));
 ringAt+=stagedN;
 if(ringAt>=PRE)ringAt-=PRE;
 ringN=std::min(PRE,ringN+stagedN);
 for(auto& c:clips)if(c.state.load()==FILLING){
   size_t count=std::min(TOTAL-c.n,stagedN);
   memcpy(c.pcm+c.n,staged,count*sizeof(int16_t));
   c.n+=count;
   if(c.n==TOTAL)c.state.store(READY);
 }
 stagedN=0;
}
void pcm(float sample) {
 if(!enabled.load(std::memory_order_relaxed))return;
 float v=std::max(-1.f,std::min(32767.f/32768.f,sample));
 staged[stagedN++]=int16_t(lrintf(v*32768.f));
 if(stagedN==CHUNK){flushPcm();
  // Drive diagnostic captures from the same task as real detector triggers.
  // A slow HTTP request must not silently reduce the intended test load.
  if(loadRunning.load() && int32_t(millis()-loadNext.load())>=0){loadNext=millis()+10000;loadRequest=true;}
  if(loadRequest.exchange(false) && loadRunning.load()){
   loadInject=true;trigger(0,++loadSeq,millis());loadInject=false;
   if(!clipOwnerSeq())++loadBusy;
  }
 }
}
const char* triggerReason="unavailable"; // DSP-owned; copied into event at onset
// Written and sampled by the detector task at each candidate onset.
uint32_t requestedClipSeq = 0;
uint32_t clipOwnerSeq() { return requestedClipSeq; }
unsigned compareStage(){return stage.load();}
const char* clipRequest(){return triggerReason;}
bool benchActive(){return benchRaw.load() || loadActive.load();}
void trigger(uint32_t run,uint32_t seq,uint32_t at) {
 requestedClipSeq = 0;
 if(preparing.load() || stage.load()!=Normal){triggerReason="compare_probe_only";return;}
 triggerReason="unavailable";
 if(!enabled.load())return;
 flushPcm();
 if(ringN<PRE){++shortHistory;triggerReason="short_history";return;}
 // Only the DSP task fills these slots. flushPcm above publishes READY
 // before this scan when the last sample of the parent clip has arrived.
 if (!continuationAdmission && !loadInject && wavEnabled.load() && !benchRaw.load()) {
  for (const auto& parent : clips) {
   if (parent.state.load() != FILLING) continue;
   if (parent.run != run || !parent.valid || !parent.wav || parent.rawBench) continue;
   const uint32_t ageMs = at - parent.trigger;
   const uint32_t postMs = (TOTAL - PRE) / 192;  // 192 PCM samples per ms
   if (ageMs >= postMs) continue;
   requestedClipSeq = parent.seq;
   triggerReason = "shared";
   return;
  }
 }
 for(auto& c:clips){uint8_t expected=FREE;
  portENTER_CRITICAL(&modelGate);bool claimed=!mutating&&c.state.compare_exchange_strong(expected,FILLING);portEXIT_CRITICAL(&modelGate);
  if(!claimed)continue;
  uint32_t captureSeq=seq;
  if(!loadInject && !benchRaw.load() && !loadActive.load()){
    captureSeq=fieldCaptureSeq.admit(seq,continuationAdmission);
    if(!captureSeq){c.state.store(FREE);triggerReason="sequence_exhausted";++skipped;return;}
  }
  requestedClipSeq = captureSeq;
  triggerReason=wavEnabled.load()?"armed":"score_only";
  c.loadProbe=loadInject;
   c.passOrdinal=continuationAdmission?continuationOrdinal:1; c.continuationParent=continuationAdmission?continuationParent:0; c.passQueued=false;c.passPressure=false;
  // Exercise the ordinary upload route on alternate forced probes as well.
  // Both routes retain equipment-test labels and the same capture/scoring work.
  c.equipmentTest=loadActive.load() && (!loadInject || !(seq&1u));
  c.passCfg=WildlifeDetector::passCurrent();c.test=false;c.rawBench=benchRaw.load() && wavEnabled.load();c.n=PRE;c.run=run;c.seq=captureSeq;c.trigger=at;c.start=at-250;c.valid=true;c.active=activeMode.load();c.wav=wavEnabled.load();c.attempts=0;
  if (c.loadProbe || c.equipmentTest || c.rawBench || benchRaw.load()) { c.span={}; spans.gap(); }
  else c.span=spans.accept(run,pcmCount-PRE,TOTAL,c.start);
  // Same DSP task owns pcm() and trigger(); no concurrent producer observes filling until return.
  size_t first=PRE-ringAt;memcpy(c.pcm,ring+ringAt,first*2);memcpy(c.pcm+first,ring,ringAt*2);return;}
 triggerReason="busy";++skipped;
}
void passTick(uint32_t run,uint32_t at,bool credible){
#ifndef NZRT_PASS15_CANDIDATE
  (void)run;(void)at;(void)credible;return;
#else
  if(!enabled.load()||!wavEnabled.load()||benchRaw.load()||loadActive.load()||preparing.load()||stage.load()!=Normal)return;
  passPolicy.evidence(at,credible);
  if(!passPolicy.fresh(at))return;
  flushPcm();
  unsigned free=0;Clip* parent=nullptr;
  for(auto& c:clips){
    auto state=c.state.load();
    if(state==FREE)++free;
    if(state==FILLING && c.run==run && c.valid && c.wav && c.passOrdinal &&
       !c.passQueued && (!parent || uint32_t(at-c.trigger)<uint32_t(at-parent->trigger))) parent=&c;
  }
  if(!parent)return;
  uint32_t age=at-parent->trigger;
  if(age<RtPass::strideMs || age>RtPass::latestMs)return;
  if(!passPolicy.eligible(at,age,free,parent->passOrdinal)){
    if(!parent->passPressure){parent->passPressure=true;++continuationPressure;}
    return;
  }
  // Maintain monotonic capture sequence IDs even when ordinary triggers follow
  // a continuation. Detector event sequence remains unchanged; clip_owner_seq
  // records the actual captured clip. This preserves receiver ordering.
  unsigned ordinal=passPolicy.next(parent->passOrdinal);
  uint32_t saved=requestedClipSeq; const char* reason=triggerReason;
  continuationAdmission=true; continuationOrdinal=ordinal; continuationParent=parent->seq;
  trigger(run,0,at);
  continuationAdmission=false;
  if(requestedClipSeq){
    parent->passQueued=true;++continuationCount;
    if(ordinal==1)++continuationRollover;
  }else if(!parent->passPressure){parent->passPressure=true;++continuationPressure;}
  requestedClipSeq=saved;triggerReason=reason;
#endif
}
void gap(){passPolicy.gap();if(!enabled.load())return;flushPcm();spans.gap();pcmCount=0;ringAt=ringN=0;++gaps;for(auto& c:clips)if(c.state.load()==FILLING){c.valid=false;c.state.store(READY);}}
// Called once per PDM block. Returning a destination avoids a per-sample atomic load.
int16_t* testBlock(uint32_t endMs,size_t count,size_t& writable){
 ScanState expected=scanState.load();
 if(expected!=Sampling && expected!=Armed){writable=0;return nullptr;}
 if(expected==Armed && scanState.compare_exchange_strong(expected,Sampling))scan.start=endMs-(count*1000UL/192000UL);
 if(scanState.load()!=Sampling){writable=0;return nullptr;}
 lastSampleBlock=millis();writable=std::min(count,TOTAL-scan.n);return scan.pcm+scan.n;
}
void finishTestBlock(size_t written){
 scan.n+=written;
 if(scan.n==TOTAL){scan.captureComplete=missingSamples==0;scanState.store(Captured);}
}
void testGap(uint32_t blocks){
 if(scanState.load()!=Sampling)return;
 size_t fill=std::min<uint64_t>(TOTAL-scan.n,uint64_t(blocks)*1024);
 memset(scan.pcm+scan.n,0,fill*sizeof(int16_t));missingSamples+=fill;
 finishTestBlock(fill);
}
void endTestStream(){
 if(scanState.load()==Sampling){scan.captureComplete=false;scanState.store(Captured);}
}
void testAudioIdle(){
 if(scanState.load()==Sampling && millis()-lastSampleBlock>=3000UL)endTestStream();
}
void testTick(){
 uint32_t now=millis();
 if(loadActive && int32_t(now-loadEnd)>=0)loadStop();
 if(bench && int32_t(now-benchEnd)>=0){preparing=false;stage.store(Normal);bench=false;benchRaw.store(false);period=0;WildlifeDay::autoMode();note("NZRT TEST bench=EXPIRED periodic=OFF");}
 if(period && int32_t(now-scanDue)>=0){scanDue=now+period;requestScan(true);}
 if(now-requestTime>15000){
   ScanState expected=Armed;
   if(scanState.compare_exchange_strong(expected,Empty))reportScan("FAILED_NO_AUDIO");
 }
 if(scanState.load()==Captured && !announced){
   Serial.printf("NZRT TEST_AUDIO seq=%lu samples=%lu zero_filled=%lu continuous=%u\n",(unsigned long)scan.seq,(unsigned long)scan.n,(unsigned long)missingSamples,scan.captureComplete);
   reportScan("CAPTURED");announced=true;
 }
}
bool compareCommand(const char* text){
 if(!strcmp(text,"prepare")){
   if(stage.load()!=Normal)return true;
   preparing=true;period=0;testCommand("test on");return true;
 }
 if(!strcmp(text,"stop")){
   stage.store(Normal);preparing=false;testCommand("test off");return true;
 }
 if(strcmp(text,"capture") && strcmp(text,"score") && strcmp(text,"send"))return false;
 if(stage.load()!=Normal || scanState.load()!=Empty || !idle() || !WildlifeTime::compareNetworkIdle()){
   Serial.println("NZRT COMPARE WAIT previous_audio_or_network");return true;
 }
 if(!preparing || !bench || period || !scan.pcm || !WildlifeTime::valid()){
   Serial.println("NZRT COMPARE UNAVAILABLE requires_bench_clock_buffer_and_scan_off");return true;
 }
 unsigned next=!strcmp(text,"capture")?Capture:!strcmp(text,"score")?Score:Send;
 issued=false;baseline=0;diagnosticSeq=0;stageStart=millis();stage.store(next);
 Serial.printf("NZRT COMPARE START stage=%s\n",stageName(next));return true;
}
void compareTick(){
 unsigned s=stage.load();
 if(s==Normal)return;
 uint32_t now=millis();
 if(!baseline && now-stageStart>=6000){
   baseline=now;WildlifeMic::compareCounters(true,stageName(s));
 }
 if(baseline && !issued && now-baseline>=2000){
   issued=true;
   if(requestScan(false))diagnosticSeq=scanId;
 }
 if(baseline && now-baseline>=20000){
   WildlifeMic::compareCounters(false,stageName(s));
   Serial.printf("NZRT COMPARE END stage=%s seq=%lu elapsed_ms=%lu\n",stageName(s),(unsigned long)diagnosticSeq,(unsigned long)(now-baseline));
   stage.store(Normal);
 }
}
static void tierStatus(Print& out) {
 char line[480];
 snprintf(line,sizeof(line),
    "NZRT TIERS version=G7T1 mode=%s available=%u pulse_min=%.6f pulse_v3_floor=%s v3_min=%ld alert_min=%ld valid=%lu filtered=%lu would_filter=%lu unknown=%lu allowed=%lu hits=%lu groups=%lu unsynced=%lu protected=%lu",
    tiers::name(policy),unsigned(shadowReady),policy==tiers::Broad?tiers::broadPulse:tiers::pulseUpload,
    policy==tiers::Broad?"none":"-900",(long)tiers::v3Upload,(long)tiers::v3Alert,
    (unsigned long)counts.scored,(unsigned long)counts.filtered,(unsigned long)counts.wouldFilter,
    (unsigned long)counts.unknown,(unsigned long)counts.allowed,(unsigned long)counts.hits,
    (unsigned long)counts.groups,(unsigned long)counts.unsynced,(unsigned long)counts.protectedWav);
 out.println(line);
}
static bool tierCommand(const char* arg) {
 if (!strcmp(arg,"status")) {tierStatus(Serial);BA1::status(Serial);return true;}
 tiers::Mode mode;
 if (!strcmp(arg,"legacy")) mode=tiers::Legacy;
 else if (!strcmp(arg,"shadow")) mode=tiers::Shadow;
 else if (!strcmp(arg,"selective")) mode=tiers::Selective;
 else if (!strcmp(arg,"broad")) mode=tiers::Broad;
 else {note("NZRT TIERS rejected=expected_status_legacy_shadow_broad_selective");return true;}
 Mutation lock;
 if (!lock.ok || loadActive || bench || scanState.load()!=Empty || stage.load()!=Normal) {
   note("NZRT TIERS rejected=requires_idle");return true;
 }
 if (mode!=tiers::Legacy && !shadowReady) {note("NZRT TIERS rejected=scorer_unavailable");return true;}
 Preferences prefs;
 bool ok=prefs.begin("nzrt-ml",false);
 if (ok) { ok=prefs.putUInt("tiers1",unsigned(mode))==sizeof(uint32_t);prefs.end(); }
 if (!ok) {note("NZRT TIERS rejected=NVS");return true;}
 policy=mode;tierStatus(Serial);return true;
}

// Single main-loop owner. No worker mutates delivery, span or policy. The
// only path to declining an upload is a timely proven decision before attempt 1.
static void finishDecision(Clip& c) {
 const tiers::Mode mode=c.shadowMode;
 const bool field=c.span.order && c.captureComplete && mode!=tiers::Legacy;
 auto d=tiers::scoredDecision(field && !c.fallback && c.shadowValid,c.shadow,mode);
 // Ordered decisions preserve quiet context after a strong hit in this
 // bounded pass; ordinary captures and rollover reset the tail allowance.
 bool tailProtected=false;
 if(c.span.order){
   if(passDecisionGroup!=c.span.group || c.passOrdinal==1 || !c.continuationParent)
     passStrong=false;
   passDecisionGroup=c.span.group;
   if(tiers::live(mode) && RtPass::keepTail(c.continuationParent!=0,c.passOrdinal,passStrong) && !d.upload){
     d.upload=true;tailProtected=true;
   }
   if(d.alert)passStrong=true;
 }
 const bool first=c.span.order && alerts.consume(c.span,d.alert);
 if (field) {
   if (d.known) ++counts.scored; else ++counts.unknown;
   if (d.alert) ++counts.hits;
   if (first) ++counts.groups;
   const uint32_t utc=WildlifeTime::epochForUptime(c.span.startMs);
   if (first && tiers::live(mode)) {
     if (utc) BA1::observe(utc);
     else ++counts.unsynced;
   }
   const bool reject=!d.upload && c.wav;
   const bool filter=reject && tiers::live(mode) && c.hold && c.lease.delivery && !c.attempts;
   if (reject) ++counts.wouldFilter;
   if (filter) {c.lease.delivery=false;++counts.filtered;}
   else if (c.wav) ++counts.allowed;
   const char* action=filter?"FILTERED":!c.wav?"WAV_OFF":!d.known?"FALLBACK":
                      reject?"WOULD_FILTER":"ALLOW";
   const uint32_t decisionUs=uint32_t(esp_timer_get_time())-c.queuedUs;
   char line[544];
   snprintf(line,sizeof(line),
     "NZRT TIERS version=G7T1 session=%08lx run=%lu seq=%lu group=%lu utc=%lu mode=%s valid=%u pulse=%.6f v3_peak=%ld v3_onsets_shadow=%u wav=%s hit=%u first_hit=%u elapsed_us=%lu reason=%s"
     " pulse_kind=%s pulse_lb=%.6f pm_blocks=%u queue_us=%lu v3_us=%lu pm_us=%lu decision_us=%lu worker_reason=%s tail_protected=%u",
     (unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,(unsigned long)c.span.group,
     (unsigned long)utc,tiers::name(mode),unsigned(d.known),c.shadow.fullPulse(),(long)c.shadow.peak,
     unsigned(c.shadow.onsets),action,unsigned(d.alert),unsigned(first),(unsigned long)c.shadowUs,
     c.fallback?"release_deadline":c.shadowReason,
     c.shadow.pulseKind(),c.shadow.lowerPulse(),c.shadow.blocks,(unsigned long)c.shadowWaitUs,
     (unsigned long)c.shadow.v3Us,(unsigned long)c.shadow.pulseUs,(unsigned long)decisionUs,c.shadowReason,unsigned(tailProtected));
   note(line);
 }
 c.hold=false;
 c.lease.shadow.store(RTClipLease::Reported);
}

static void serviceAlerts() {
 bool quiet=tiers::live(policy) && !bench && !loadActive && stage.load()==Normal &&
    !preparing && scanState.load()==Empty && !RtWatch::sig().audioPressure.load() &&
    RtWatch::sig().dspBacklog.load()<2 && uint32_t(millis()-lastCapture)>=tiers::quietMs;
 unsigned freeSlots=0;
 for(auto& c:clips){
   const uint8_t state=c.state.load();
   if(state==FREE) ++freeSlots;
   else if(state!=OWNED || c.lease.shadow.load()!=RTClipLease::Reported ||
           c.lease.score.load()!=RTClipLease::Reported) quiet=false;
 }
 BA1::tick(quiet && freeSlots>=2);
}
void tick(){
 if(RtWatch::sig().forceLegacy.load())return;
 testTick();compareTick();loadTick();
 for(auto& c:clips){
  if(c.state.load()==READY){
   c.captureComplete=c.valid && c.n==TOTAL;
   if(c.continuationParent || c.passPressure){
     char passLine[250];snprintf(passLine,sizeof(passLine),
      "NZRT PASS15_CHUNK session=%08lx run=%lu seq=%lu parent=%lu ordinal=%u pressure=%u start_uptime_ms=%lu samples=%lu complete=%u",
      (unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,(unsigned long)c.continuationParent,c.passOrdinal,unsigned(c.passPressure),(unsigned long)c.start,(unsigned long)c.n,unsigned(c.captureComplete));
     note(passLine);
   }
   c.queuedUs=uint32_t(esp_timer_get_time());
   c.queued=millis();c.retryAt=c.queued;c.us=c.featureUs=c.modelUs=c.waitUs=c.chunkUs=0;c.probability=NAN;c.profile={};
   c.threshold=model->threshold;
   lastCapture=c.queued;
   if(c.test || c.rawBench || c.loadProbe || c.equipmentTest) c.span={};
   const bool dualPolicy=c.span.order && policy!=tiers::Legacy && shadowReady && c.captureComplete;
   // Retire the slow, optional legacy shadow job while the two new scorers
   // are active. Preserve promoted models, test commands and NVS preferences.
   const bool replaceShadow=dualPolicy && !c.active;
   bool needScore=c.captureComplete && !c.rawBench && (inferenceEnabled.load()||c.test) && !replaceShadow;
   c.scoreReason=!c.captureComplete?"incomplete_audio":c.rawBench?"raw_bench":replaceShadow?"tiers":!needScore?"disabled":"pending";
   c.lease.publish(needScore,!c.test && c.captureComplete && c.wav && wavEnabled.load());
   c.shadowMode=policy; // immutable until the shadow lease is reported
   c.shadowValid=false;c.shadow=tiers::ClipScore{};c.shadowWaitUs=c.shadowUs=0;
   c.shadowReason=c.captureComplete?"disabled_or_unavailable":"incomplete_audio";
   c.fallback=false;
   c.hold=dualPolicy && tiers::live(policy) && c.lease.delivery;
   c.lease.publishShadow(dualPolicy);
   if(!needScore){c.valid=false;if (!replaceShadow) ++scoreSkipped;}
   if(replaceShadow) c.lease.score.store(RTClipLease::Reported);
   c.state.store(OWNED); // immutable PCM and metadata published to both consumers
  }
  if(c.state.load()!=OWNED)continue;
  if(c.lease.delivery){
   const bool enabledNow=wavEnabled.load();
   const uint32_t age=millis()-c.queued;
   if(!enabledNow || age>300000UL){
    const char* why=!enabledNow?"disabled":WildlifeTime::valid()?"expired":"expired_no_clock";
    char line[192];snprintf(line,sizeof(line),"NZRT %s session=%08lx run=%lu seq=%lu result=DISCARDED reason=%s age_ms=%lu attempts=%u",
     c.loadProbe?"LOAD_WAV":"WAV",(unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,
     why,(unsigned long)age,unsigned(c.attempts));note(line);c.lease.delivery=false;
   }
  }
  if(c.lease.score.load()==RTClipLease::Done){
   char line[1024];
   if(c.test && c.seq==UINT32_MAX){ /* overlap command already reported */ }
   else if(c.rawBench){Serial.printf("NZRT BENCH_CANDIDATE session=%08lx run=%lu seq=%lu samples=%lu continuous=%d scoring=bypassed\n",
     (unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,(unsigned long)c.n,c.captureComplete);}
   else if(c.test){snprintf(line,sizeof(line),"NZRT ML_TEST result=%s synthetic=1 inference_us=%lu probability=%.9f model=%s",c.valid?"PASS":"FAIL",(unsigned long)c.us,c.probability,modelHash);note(line);}
   else {
    const char* decision=!c.valid?"fallback_original":c.probability>=c.threshold?"bat_candidate":"not_bat_candidate";
    snprintf(line,sizeof(line),"NZRT %s session=%08lx run=%lu seq=%lu model=%s feature_schema=1 clip_policy=pre250_post1750 mode=%s probability=%.9f threshold=%.9f valid=%u decision=%s inference_us=%lu feature_us=%lu model_us=%lu explicit_wait_us=%lu checkpoint_peak_us=%lu score_reason=%s start_uptime_ms=%lu utc_start=%lu samples=%lu sample_rate=192000 unverified=1",
     c.loadProbe?"LOAD_ML":"ML",(unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,modelHash,c.active?"active":"shadow",c.probability,c.threshold,unsigned(c.valid),decision,
     (unsigned long)c.us,(unsigned long)c.featureUs,(unsigned long)c.modelUs,(unsigned long)c.waitUs,(unsigned long)c.chunkUs,c.scoreReason,
     (unsigned long)c.start,(unsigned long)WildlifeTime::epochForUptime(c.start),(unsigned long)c.n);
    note(line);
    if(c.valid)Serial.printf("NZRT FEATURE_PROFILE seq=%lu decimate_us=%lu window_us=%lu fft_us=%lu spectrum_us=%lu normalize_us=%lu bands_us=%lu quantile_us=%lu\n",(unsigned long)c.seq,(unsigned long)c.profile.decimate,(unsigned long)c.profile.window,(unsigned long)c.profile.fft,(unsigned long)c.profile.spectrum,(unsigned long)c.profile.normalize,(unsigned long)c.profile.bands,(unsigned long)c.profile.quantile);
   }
   c.lease.score.store(RTClipLease::Reported);
  }
  if(!c.span.order && c.lease.shadow.load()==RTClipLease::Done) finishDecision(c);
 }
 // A slot index is not a clip ID. Resolve groups in DSP admission order
 // regardless of which HTTP request or scoring job finished first.
 for(size_t i=0;i<CLIP_SLOTS;++i) {
   Clip* due=nullptr;
   for(auto& c:clips) if(c.state.load()==OWNED && c.span.order==alerts.next &&
      c.lease.shadow.load()==RTClipLease::Done){due=&c;break;}
   if(!due)break;
   finishDecision(*due);
 }
 for(auto& c:clips)if(c.state.load()==OWNED){
   if(c.hold && uint32_t(millis()-c.queued)>=tiers::budgetMs){
     // Unblock HTTP even when waiting behind a different result. Never
     // release the reader's PCM lease early or retract a POST on retry.
     c.hold=false;c.fallback=true;++counts.protectedWav;
   }
   if(c.lease.releasable())c.state.store(FREE);
 }
 serviceAlerts();
}
void status(Print& out){out.printf("NZRT PASS15 continued=%lu pressure=%lu rollover=%lu\n",(unsigned long)continuationCount.load(),(unsigned long)continuationPressure.load(),(unsigned long)continuationRollover.load());memoryStatus(out);tierStatus(out);char work[512];controlStatus(work,sizeof(work));out.println(work);char pass[448];WildlifeDetector::passStatus(pass,sizeof(pass));out.println(pass);char b[512];snprintf(b,sizeof(b),"NZRT ML_STATUS enabled=%u model=%s mode=%s wav=%s completed=%lu skipped_busy=%lu short_history=%lu gaps=%lu wav_ack=%lu wav_failed=%lu network_failures=%lu model_pending=%u psram_bytes=%lu",
 unsigned(enabled.load()),modelHash,activeMode.load()?"active":"shadow",wavEnabled.load()?"on":"off",(unsigned long)completed.load(),(unsigned long)skipped.load(),(unsigned long)shortHistory.load(),(unsigned long)gaps.load(),(unsigned long)acked,(unsigned long)failed,(unsigned long)networkFailures,unsigned(fetchHash[0]!=0), (unsigned long)(PRE*2+TOTAL*2*CLIP_SLOTS+RTFeatures::WORK_FLOATS*4+sizeof(RTModel::Model)));out.println(b);}
bool command(const char* line){
 if(RtWatch::sig().forceLegacy.load())return false;
 if(!strncmp(line,"nzrt tiers ",11))return tierCommand(line+11);
 if(!strncmp(line,"nzrt load ",10))return loadCommand(line+10);
 if(!strncmp(line,"nzrt infer ",11) || !strcmp(line,"nzrt health status"))return workCommand(String(line+5));
 if(loadActive && (!strncmp(line,"nzrt pass ",10)||!strncmp(line,"nzrt wav ",9)||!strncmp(line,"nzrt ml ",8)||!strncmp(line,"nzrt model ",11)||!strncmp(line,"nzrt test ",10)||!strncmp(line,"nzrt compare ",13)||!strncmp(line,"nzrt scan ",10)||!strcmp(line,"nzrt record now")) && strcmp(line,"nzrt ml status") && strcmp(line,"nzrt test status")){note("NZRT LOAD command_deferred=1");return true;}
 if(!strncmp(line,"nzrt pass ",10)){passCommand(String(line+5));return true;}
 if(!strcmp(line,"nzrt overlap test")){
  if(!enabled.load()){note("NZRT OVERLAP unavailable");return true;}
  Mutation mutation;
  if(!mutation.ok){note("NZRT OVERLAP busy");return true;}
  Clip& c=clips[0];
  c.state.store(SCORING);
  c.loadProbe=false;c.test=true;c.n=TOTAL;c.run=0;c.seq=UINT32_MAX;c.rawBench=false;c.valid=true;
  // Repeatable wideband input with bursts. Same PCM for both passes.
  uint32_t random=123;
  for(size_t i=0;i<TOTAL;++i){
   random=random*1664525u+1013904223u;
   int32_t sample=int32_t(random>>16)-32768;
   c.pcm[i]=int16_t(sample/(i%19200<1800?4:128));
  }
  note("NZRT OVERLAP queued");c.state.store(READY);return true;
 }

 if(!strncmp(line,"nzrt compare ",13))return compareCommand(line+13);
 if(!strcmp(line,"nzrt test status")){
  const char* states[]={"idle","waiting_audio","recording","awaiting_receiver"};
  Serial.printf("NZRT TEST_STATUS bench=%d period_s=%lu state=%s seq=%lu buffer=%d last=%s\n",bench,(unsigned long)(period/1000),states[scanState.load()],(unsigned long)scanId,scan.pcm!=nullptr,lastScanEvent);
  return true;
 }
 if(!strncmp(line,"nzrt ",5) && (!strcmp(line+5,"record now") || !strcmp(line+5,"test on") || !strcmp(line+5,"test off") || !strncmp(line+5,"scan ",5))){testCommand(line+5);return true;}
 if(strcmp(line,"nzrt ml status")==0){status();return true;}
 if(strcmp(line,"nzrt ml test")==0){
  if(!enabled.load()||!WildlifeMic::daytimeStandby()){note("NZRT ML_TEST rejected requires_enabled_daytime_idle=1");return true;}
  Mutation mutation;if(!mutation.ok){note("NZRT ML_TEST rejected busy=1");return true;}
  Clip& c=clips[0];c.state.store(SCORING);c.loadProbe=false;c.test=true;c.rawBench=false;c.n=TOTAL;c.run=c.seq=0;c.start=c.trigger=millis();c.valid=true;c.active=false;c.wav=false;c.attempts=0;
  memset(c.pcm,0,TOTAL*2);c.state.store(READY);note("NZRT ML_TEST queued synthetic=1");return true;
 }
 if(strcmp(line,"nzrt wav on")==0||strcmp(line,"nzrt wav off")==0){bool on=strcmp(line,"nzrt wav on")==0;
  if(saveBool("wav",on)){wavEnabled=on;note(on?"NZRT WAV enabled":"NZRT WAV disabled");}else note("NZRT CONFIG failed=NVS");return true;}
 if(strcmp(line,"nzrt ml shadow")==0||strcmp(line,"nzrt ml active")==0){bool active=strcmp(line,"nzrt ml active")==0;
  if(active&&!enabled.load()){note("NZRT MODEL promotion_failed unavailable");return true;}
  Preferences p;bool ok=p.begin("nzrt-ml",false);if(ok){ok=p.putString("promoted",active?modelHash:"")>0;p.end();}
  if(ok){activeMode=active;note(active?"NZRT MODEL mode=active original_candidates_retained=1":"NZRT MODEL mode=shadow");}else note("NZRT CONFIG failed=NVS");return true;}
 if(strncmp(line,"nzrt model fetch ",17)==0){const char* h=line+17;bool valid=strlen(h)==64;
  for(size_t i=0;valid&&i<64;++i)valid=(h[i]>='0'&&h[i]<='9')||(h[i]>='a'&&h[i]<='f');
  if(valid&&enabled.load()){
   Preferences p;bool ok=p.begin("nzrt-ml",false);if(ok){ok=p.putString("fetch",h)>0;p.end();}
   if(ok){strcpy(fetchHash,h);nextNet=0;note("NZRT MODEL queued requires_daytime_idle=1");}else note("NZRT CONFIG failed=NVS");
  }else note("NZRT MODEL invalid_sha_or_unavailable");return true;}
 if(strcmp(line,"nzrt model builtin")==0){if(!WildlifeMic::daytimeStandby()||!idle()){note("NZRT MODEL busy requires_daytime_idle=1");return true;}
  Mutation mutation;if(!mutation.ok||!model){note("NZRT MODEL unavailable_or_busy");return true;}Preferences p;bool ok=p.begin("nzrt-ml",false);if(ok){ok=p.putString("selection","")>0;p.putString("promoted","");p.remove("fetch");p.end();}
  if(ok){RTModel::builtin(*model);strcpy(modelHash,"builtin-wav-mlp-v01");modelSlot=-1;activeMode=false;fetchHash[0]=0;note("NZRT MODEL builtin mode=shadow");}return true;}
 return false;
}
bool testUploadDue(){return scanState.load()==Captured && int32_t(millis()-nextScanAttempt)>=0;}
bool wantsNetwork(){
 if(RtWatch::sig().forceLegacy.load())return false;

 if(scanState.load()==Captured && int32_t(millis()-nextScanAttempt)>=0)return true;
 if(int32_t(millis()-nextNet)<0)return false;
 if(int32_t(millis()-nextControl)>=0)return true;
 if(fetchHash[0]&&WildlifeJournal::flashSafe()&&idle())return true;
 if(wavEnabled.load())for(auto& c:clips)if(c.state.load()==OWNED && c.lease.delivery && !c.hold && int32_t(millis()-c.retryAt)>=0)return true;
 return false;
}
void connected(){
 if(int32_t(millis()-nextControl)>=0)pollControl();
 if(scanState.load()==Captured && int32_t(millis()-nextScanAttempt)>=0){
   if(!announced)testTick();
   if(upload(scan)){reportScan("ACK");scanState.store(Empty);}
   else {reportScan("RETRY");nextScanAttempt=millis()+30000UL;}
   return;
 }
 if(fetchHash[0]&&WildlifeJournal::flashSafe()&&idle()){
  bool ok=fetchModel();note(ok?"NZRT MODEL fetch=ACK":"NZRT MODEL fetch=FAILED old_model_retained=1");
  Preferences p;if(p.begin("nzrt-ml",false)){p.remove("fetch");p.end();}
  fetchHash[0]=0;nextNet=millis()+60000;return;}
 // Oldest due recording first. A failed recording waits independently, so
 // neither retries nor a frequently reused low-index slot starve its peers.
 Clip* selected=nullptr;
 for(auto& c:clips)if(c.state.load()==OWNED && c.lease.delivery && !c.hold && int32_t(millis()-c.retryAt)>=0)
   if(!selected || int32_t(c.queued-selected->queued)<0)selected=&c;
 if(selected){auto& c=*selected;bool ok=wavEnabled.load()&&upload(c);if(ok)++acked;else ++failed;
  char line[192];snprintf(line,sizeof(line),"NZRT %s session=%08lx run=%lu seq=%lu result=%s attempt=%u",c.loadProbe?"LOAD_WAV":"WAV",(unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq,ok?"ACK":"FAILED",unsigned(++c.attempts));note(line);
  if(ok||c.attempts>=6||!wavEnabled.load()){if(!ok && c.attempts>=6){char lost[192];snprintf(lost,sizeof(lost),"NZRT %s session=%08lx run=%lu seq=%lu result=DISCARDED reason=http_retries",c.loadProbe?"LOAD_WAV":"WAV",(unsigned long)session,(unsigned long)c.run,(unsigned long)c.seq);note(lost);}c.lease.delivery=false;}
  c.retryAt=millis()+std::min(20000UL,5000UL<<std::min(unsigned(c.attempts-1),2u));nextNet=millis()+250;return;}
}
void networkFailed(){
 if(scanState.load()==Captured){reportScan("WIFI_CONNECT_RETRY");nextScanAttempt=millis()+30000UL;}
 ++networkFailures;bool clipsWaiting=false;
 // Association failure did not attempt any individual HTTP transfer.
 // Retain queued PCM until the explicit age limit and retry the connection.
 for(auto& c:clips)if(c.state.load()==OWNED && c.lease.delivery)clipsWaiting=true;
 if(int32_t(millis()-nextControl)>=0)nextControl=millis()+pollInterval();
 uint32_t retry=clipsWaiting?5000UL:(fetchHash[0]?900000UL:pollInterval());nextNet=millis()+retry;
 char line[96];snprintf(line,sizeof(line),"NZRT WIFI_OPTIONAL network=FAILED retry_seconds=%lu",(unsigned long)(retry/1000));note(line);
}
}
