"""Deterministic interleavings using actual worker, policy and FAT scan code.
The ESP32 radio, task scheduler, HTTP reply and card boundary are simulated.
"""
import re, subprocess, tempfile, os
from pathlib import Path
from test_day import mock, header, tests, d

# Retain actual transport selection, buffer swap and result collection.
worker=(d/'EventUpload.h').read_text(encoding='utf-8-sig')
worker=re.sub(r'^#include.*$|^#pragma once','',worker,flags=re.M)
prep=r'''
#include <cmath>
#include <atomic>
#include "HybridPolicy.h"
#include "EventPriority.h"
#include "NightPolicy.h"
namespace Settings{
enum class Mode{Near,Morning,Strict};
struct Policy{unsigned revision=0;Mode mode=Mode::Near;};
static Policy current;
void begin(){}
bool apply(Policy){return false;}
double scoreThreshold(){return EventPriority::kThreshold;}
Policy fetch(Policy p,std::atomic<bool>&){return p;}
}
using std::isfinite;
void logLine(const char*,...){}
using String=std::string;
using TaskHandle_t=void*;
struct RTBoundedClient{RTBoundedClient(int,const std::atomic<bool>*){}};
int taskMode=1;
constexpr int pdPASS=1, portMAX_DELAY=0,pdTRUE=1;
int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void** handle,int){
  *handle=taskMode?reinterpret_cast<void*>(1):nullptr;return taskMode;
}
void ulTaskNotifyTake(int,int){}
void xTaskNotifyGive(void*){}
void heap_caps_free(void*p){free(p);}
using std::uint32_t;
using std::uint64_t;
using std::size_t;
void *heap_caps_malloc(size_t n,int){return malloc(n);}
static size_t freeMem=4315460;
size_t heap_caps_get_free_size(int){return freeMem;}
static int pref=0;
struct Preferences{
  bool begin(const char*,bool){return true;}
  uint8_t getUChar(const char*,uint8_t v){return pref?pref:v;}
  int putUChar(const char*,uint8_t v){pref=v;return 1;}
  void end(){}
};
static int replyCode=200;
static String reply="near-event";
struct HTTPClient{
 void setConnectTimeout(int){} void setTimeout(int){}
 bool begin(RTBoundedClient&,const char*){return true;}
 void addHeader(const char*,String){}
 int GET(){return replyCode;}
 int getSize(){return int(reply.size());}
 String getString(){return reply;}
 void end(){}
};
constexpr size_t CLIP=960000,RECORD_RATIO=2;
constexpr bool FORCE_WIFI_ONLY=false, WIFI_BACKUP_HEALTHY_SD=false,
 ENABLE_WIFI_ACTIVITY_NOTICES=false, ENABLE_DAY_BULK=true, REMOTE_DELIVERY_CONTROL=true;
bool PRIORITISE_PULSEMIX=false;
constexpr const char *BACKUP_TOKEN="", *BACKUP_BASE_URL="http://example.test:8765",
 *WIFI_SSID="", *WIFI_PASSWORD="";
constexpr int WIFI_STA=1, WIFI_OFF=0;
uint32_t millis(){static uint32_t i=0;return i++;}
bool sentValid=true;
size_t uploadedLen=0;
const uint8_t* uploadedPtr=nullptr;
std::string seenName;
namespace Resilience{
const char* hostname(){return "test";}
}
constexpr int WIFI_FAST_SCAN=1;
namespace DayLink{
struct Result{bool ok;int code;};
void prepareStation(){}
uint64_t ms(){return esp_timer_get_time()/1000;}
Result request(const char*,const char*,const char*name,const uint8_t*pcm,size_t n,
   uint32_t,bool valid,int64_t,uint32_t,bool clip,uint64_t end,const std::atomic<bool>*cancel){
 assert(clip && end==ms()+20000 && !cancel->load());
 sentValid=valid;uploadedLen=n;uploadedPtr=pcm;seenName=name;
 return {!offline,offline?503:200};
}
}
'''
mock=mock.replace('struct{int status(){return linkState;}} WiFi;',r'''
struct{int status(){return linkState;}
void setScanMethod(int){} void mode(int){} void setHostname(const char*){}
void begin(const char*,const char*){} void disconnect(bool,bool){} } WiFi;''')
assert 'void mode(int)' in mock
body=r'''
void runOne(){
  using namespace EventUpload;
  assert(phase.load()==Posted);phase.store(Active);
  transfer(slot);slot.finished=esp_timer_get_time();
  phase.store(Done);
}
int main(){
  using namespace EventUpload;
  char url[168];
  assert(Hybrid::controlURL(BACKUP_BASE_URL,url,sizeof(url)));
  assert(!strcmp(url,"http://example.test:8769/stream-upload-timing"));
  assert(!Hybrid::controlURL("http://host@other:8765",url,sizeof(url)));
  assert(!Hybrid::controlURL("http://host:8765/subdir",url,sizeof(url)));
  assert(!Hybrid::controlURL("http://host:8765",url,10));
  Hybrid::Policy p;
  assert(p.choose(true,true,true,true,false,0)==Route::Try);
  assert(p.choose(false,true,true,true,false,0)==Route::Ignore);
  assert(p.choose(true,false,true,true,false,0)==Route::Ignore);
  assert(p.choose(true,true,true,false,false,0)==Route::Morning);
  p.finish(false,0);p.finish(false,0);assert(!p.resumeUs);
  p.finish(false,1); assert(p.resumeUs==120000001ULL);
  assert(p.choose(true,true,true,true,false,120000000)==Route::Cooling);
  assert(p.choose(true,true,true,true,false,120000001)==Route::Try);
  for(int i=0;i<15;++i)p.finish(false,1);
  assert(p.resumeUs==1800000001ULL);p.finish(true,1);assert(!p.consecutive&&!p.resumeUs);
  freeMem=3500000;begin(true);assert(!workerHandle);
  freeMem=4315460;taskMode=0;begin(true);assert(!workerHandle&&!slot.pcm);
  taskMode=1;begin(true);assert(workerHandle && classifier);
  reply="morning";checkConnected();assert(policy.mode==Mode::Morning && pref==1);
  reply="near-event";replyCode=404;checkConnected();assert(policy.mode==Mode::Morning);
  replyCode=200;reply="near-event\n";checkConnected();assert(policy.mode==Mode::Morning);
  reply="near-event";checkConnected();assert(policy.mode==Mode::Near && pref==2);
  string dir="/sd/night_20261231T071200Z_1234abcd";
  reset();string wav=add(dir,5);
  Meta m;assert(readMeta((wav+".upload").c_str(),m));
  auto buf=static_cast<int16_t*>(calloc(CLIP*RECORD_RATIO,sizeof(int16_t)));
  assert(buf);auto original=buf;
  offer("/night_x/periodic_0.wav",m,buf);assert(!busy());
  offer("/Recovered_night_x/event_x.wav",m,buf);assert(!busy());
  apply(Mode::Morning);
  Meta full=m;full.bytes=384000;
  offer(wav.c_str()+3,full,buf);runOne();assert(!slot.tried && std::isfinite(slot.score));
  captureError();assert(!policy.captureHold);collect(true);
  apply(Mode::Near);policy.resumeUs=esp_timer_get_time()+1;
  offer(wav.c_str()+3,full,buf);runOne();assert(!slot.tried && std::isfinite(slot.score));
  collect(true);policy.resumeUs=0;assert(scored==2 && !delivered && !marked && buf==original);
  apply(Mode::Near);offer(wav.c_str()+3,m,buf);
  assert(busy() && buf!=original && slot.pcm==original);
  auto recording=buf;offer(wav.c_str()+3,m,buf);
  assert(skippedBusy==1 && buf==recording && slot.pcm==original);
  runOne();assert(uploadedPtr==(uint8_t*)original && uploadedLen==4 && sentValid);
  assert(seenName=="123456789abc_night_20261231T071200Z_1234abcd_event_20261227T121010Z_00005.wav");
  assert(!disk.count(wav+".acked"));collect(true);
  assert(marked==1 && !busy() && !disk.count(wav+".activity.acked"));
  assert(run(true).sent==0 && activityPosts==1);
  assert(run(true).sent==0 && activityPosts==1);
  reset();wav=add(dir,5);offer(wav.c_str()+3,m,buf);runOne();
  disk[wav+".upload"]="malformed";collect(true);
  assert(!disk.count(wav+".acked"));
  reset();wav=add(dir,5);offer(wav.c_str()+3,m,buf);runOne();
  disk[wav].pop_back();collect(true);assert(!disk.count(wav+".acked"));
  reset();wav=add(dir,5);offer(wav.c_str()+3,m,buf);runOne();
  failWrite=wav+".acked.tmp";collect(true);assert(!disk.count(wav+".acked"));
  failWrite="";assert(run(true).sent==1 && run(true).sent==0);
  reset();wav=add(dir,5);offline=-1;offer(wav.c_str()+3,m,buf);runOne();collect(true);
  assert(!disk.count(wav+".acked"));offline=0;
  assert(run(true).sent==1 && run(true).sent==0);
  reset();wav=add("/sd/bench_20261231T123400Z_1234abcd",5);
  offer(wav.c_str()+3,m,buf);runOne();collect(true);
  assert(!sentValid && disk.count(wav+".acked") && run(true,999999,true).sent==0);
  reset();wav=add(dir,5);offer(wav.c_str()+3,m,buf);
  captureError();runOne();collect(true);
  assert(!disk.count(wav+".acked") && policy.captureHold);policy.captureHold=false;
  offer(wav.c_str()+3,m,buf);runOne();collect(false);assert(!disk.count(wav+".acked"));
  reset();wav=add(dir,5);m.bytes=384000;PRIORITISE_PULSEMIX=true;
  lastPoll=0;memset(buf,0,m.bytes);offer(wav.c_str()+3,m,buf);runOne();collect(true);
  assert(deferred==1 && !disk.count(wav+".acked") && !lastPoll);
  PRIORITISE_PULSEMIX=false;linkState=0;
  offer(wav.c_str()+3,m,buf);runOne();collect(true);
  assert(!lastPoll && !disk.count(wav+".acked"));linkState=WL_CONNECTED;
  offer(wav.c_str()+3,m,buf);runOne();assert(!lastPoll);collect(true);
  assert(lastPoll && !policy.consecutive);
  free(buf);free(slot.pcm);
  puts("PASS hybrid ownership, mock remote, low RAM, hold, backoff, receipt identity, missing ACK, restart, bench and shadow priority");
}
'''
code=mock+header+prep+worker+tests.split('int main(){')[0]+body
with tempfile.TemporaryDirectory() as td:
    tmp=Path(td)
    cpp=tmp/'hybrid.cpp';cpp.write_text(code,encoding='utf-8')
    exe=tmp/('hybrid.exe' if os.name=='nt' else 'hybrid')
    cmd=(['cl','/nologo','/utf-8','/std:c++17','/EHsc','/D_CRT_SECURE_NO_WARNINGS','/I'+str(d),str(cpp),'/Fe:'+str(exe)] if os.name=='nt' else
        ['g++','-std=c++17','-Wall','-Wextra','-I'+str(d),str(cpp),'-o',str(exe)])
    subprocess.run(cmd,cwd=tmp,check=True)
    subprocess.run([str(exe)],check=True,cwd=tmp)
