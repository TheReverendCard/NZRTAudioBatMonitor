"""MSVC/G++ simulation of the production night writer with an in-memory card."""
from pathlib import Path
import os
import re
import runpy
import subprocess
import tempfile

root = Path(__file__).resolve().parent
if not (root / 'test_day.py').is_file():
    root = root / 'xiao_sd_v1'
day = runpy.run_path(str(root / 'test_day.py'))
d = day['d']
ino = (d / 'xiao_bat_overnight.ino').read_text(encoding='utf8')
upload = (d / 'EventUpload.h').read_text(encoding='utf8')
writer = (d / 'NightWriter.h').read_text(encoding='utf8')
# Redirect the hardware-only probe's POSIX boundaries to the same card as DayDelivery.
writer = re.sub(r'::(open|read|write|fsync|close|unlink)\(', r'::stub_\1(', writer)
writer = writer.replace('#pragma once', '')


def between(text, start, stop):
    i = text.index(start)
    return text[i:text.index(stop, i)]


# Reuse the production slot, state, policy, snapshot, persistence and work dispatch.
state = between(upload, 'enum Phase', 'inline void reflect') + between(
    upload, 'static bool classifier', 'inline bool busy')
state += between(upload, 'inline bool strict()', 'inline void pollPolicy()')
dispatch = between(upload, 'if(writing.load(std::memory_order_acquire))', 'if(phase.load')
persist = between(ino, 'struct ClipSaveTiming', 'ClipSaveTiming lastClipSave;') + 'ClipSaveTiming lastClipSave;\n'
persist += between(ino, 'void put16(', 'bool enoughSpace()')
persist += between(ino, 'namespace Writer { void enqueue', 'bool saveClip(')

mock = day['mock'].replace('return 1000000ULL*now;', 'extern uint64_t us;return us;')
mock = mock.replace('void delay(int){}', 'void delay(int);')
mock = mock.replace('struct{int status(){return linkState;}} WiFi;', r'''
bool canJoin=true;
struct{
 int status(){return linkState;}
 void disconnect(bool,bool){linkState=-1;}
 void mode(int){} void setHostname(const char*){} void setScanMethod(int){}
 void begin(const char*,const char*){if(canJoin)linkState=WL_CONNECTED;}
} WiFi;''')
mock = mock.replace('if(flags && string(p).find(".tmp")==string::npos)assert(false);',
   'if(flags && string(p).find(".tmp")==string::npos){assert(string(p).find("/sd/probe_")==0);if(disk.count(p))return -1;}')
mock += day['header']
mock += r'''
#include <atomic>
#include <cmath>
#include "HybridPolicy.h"
#include "NightPolicy.h"
#include "DayTransport.h"
struct Preferences {
 bool begin(const char*,bool){return false;}
 void end(){}
 unsigned getUChar(const char*,unsigned d){return d;}
 size_t putString(const char*,const char*){return 0;}
 size_t getString(const char*,char*,size_t){return 0;}
};
#define V1_SETTINGS_HOST
#include "Settings.h"
constexpr int D2=2,D3=3,D4=4;
#include "RecorderProfile.h"
using String=string;
using TaskHandle_t=void*;
constexpr bool REMOTE_DELIVERY_CONTROL=false, PRIORITISE_PULSEMIX=false, FORCE_WIFI_ONLY=false;
constexpr bool WIFI_BACKUP_HEALTHY_SD=false, ENABLE_DAY_BULK=true, ENABLE_WIFI_ACTIVITY_NOTICES=false;
constexpr bool ENABLE_WIFI_FALLBACK=false;
constexpr auto WIFI_SSID="", WIFI_PASSWORD="", BACKUP_BASE_URL="http://test", BACKUP_TOKEN="";
constexpr int WIFI_OFF=0,WIFI_STA=1,WIFI_FAST_SCAN=2,SD_CS=43,SPI=0,SD_SPI_HZ=1,CARD_NONE=0,O_EXCL=8;
constexpr uint32_t CLIP=128,RECORD_RATIO=2,PCM_SAMPLE_RATE_HZ=96000,RECORD_RATE_HZ=192000;
uint64_t us=50000000;
uint32_t millis(){return uint32_t(us/1000);}
uint32_t esp_random(){return 1;}
uint64_t utcUs(uint64_t t){return 1798373410000000ULL+t;}
#if defined(_WIN32)
void gmtime_r(time_t* t,struct tm* d){gmtime_s(d,t);}
#endif
bool storageFault=false,sdMounted=true,wifiOnly=false,deliveryWaitForCard=false,clockKnown=true;
char folder[128]="/night_20261227T121010Z_abcdef01";
int16_t a[CLIP*RECORD_RATIO],b[CLIP*RECORD_RATIO],*clip=a;
uint32_t clipCount=CLIP,candidatesInClip=2,clipped=5,clippedAtClipStart=1,clipSequence=0;
uint64_t clipStartUs=1000000,triggerUs=2000000;
float clipPeakPower=64,thresholdPower=16;
unsigned wifiSent=0,wifiFailed=0,clipsUnconfirmed=0,eventClips=0,periodicClips=0;
struct{
 int mounts=0;bool present=false,corrupt=false;
 bool begin(int,int,int){++mounts;if(present && corrupt && mounts==2)disk["/sd/probe_00000001.bin"]="bad";return present;}
 int cardType(){return present?1:CARD_NONE;}
 bool exists(const char*){return false;} bool mkdir(const char*){return true;}
 void end(){}
} SD;
struct{
 operator bool(){return false;}
 bool open(const char*){return true;}
 void flush(){}
} logFile;
void logLine(const char*,...){}
void rotateNightLog(){}
bool enoughSpace(){return true;}
bool backupConfigured(){return false;}
void led(bool){}
namespace SDTrace {
 enum Stage {IDLE,WRITE,VERIFY_READ,OPEN,STAT,SYNC,CLOSE,RENAME,VERIFY_TOTAL};
 struct Stat { uint64_t maxUs=0,totalUs=0; } clip[VERIFY_TOTAL+1];
 const char *name(Stage){return "";}
 void format(char *buf,size_t,const char*,Stage,Stat){buf[0]=0;}
}
std::vector<string> saved;
bool writeOK=true;
namespace Resilience {
 bool ready=false,latched=false;
 void fault(const char*,const char*){latched=true;}
 bool recover(bool ok){assert(ok);latched=false;return true;}
 bool connect(const char*,const char*){return false;}
 void record(const char*){}
 const char* hostname(){return "test";}
 bool save(const char *path,const uint8_t *header,const uint8_t *raw,size_t len,uint32_t hash){
   if(!writeOK){latched=true;return false;}
   assert(hash==fnv(raw,len));
   saved.push_back(string("/sd")+path);
   assert(!disk.count(saved.back()));
   disk[saved.back()]=string((const char*)header,44)+string((const char*)raw,len);
   return true;
 }
}
bool useDestination(){return sdMounted && !Resilience::latched;}
bool verifyClipAfterRemount(const uint8_t* pcm){
 auto& wav=disk.at(saved.back());return !memcmp(wav.data()+44,pcm,wav.size()-44);
}
namespace EventPriority {
 bool priority(int16_t *pcm,size_t n,float& score) {
   assert(n>0);score=float(pcm[0]);return score>=Settings::scoreThreshold();
 }
}
namespace EventUpload {
using Hybrid::Mode;
''' + state + r'''
 void pollPolicy(){}
 Mode fetch(Mode m){return m;}
 void apply(Mode){}
 void collect(bool){}
 bool drain(bool,bool){return false;}
 void offer(const char*,const DayDelivery::Meta&,int16_t*&){assert(false);}
}
struct Post { string name,body; bool live; };
std::vector<Post> sent;
int response=200;
bool preempt=false;
namespace DayLink {
 void prepareStation(){}
 uint64_t ms(){return us/1000;}
 DayTransport::Result request(const char* url,const char*,const char* name,const uint8_t* audio,
       size_t len,uint32_t hash,bool valid,int64_t utc,uint32_t rate,bool isClip,uint64_t deadline,
       std::atomic<bool>* stop,bool live){
   assert(valid && utc>0 && rate==RECORD_RATE_HZ && isClip && !strcmp(url,"http://test/clip"));
   assert(deadline==ms()+Night::budget(len));
   assert(Resilience::fnv(audio,len)==hash);
   assert(audio!=(const uint8_t*)clip && EventUpload::writing.load());
   sent.push_back({name,string((const char*)audio,len),live});
   if(preempt){stop->store(true);return {false,DayTransport::LINK,0};}
   return {response==200,response,len};
 }
}
bool pending=false;
void xTaskNotifyGive(void* h){assert(h && !pending && EventUpload::writing.load());pending=true;}
''' + persist + writer + r'''
// One explicit scheduling step per task notification. Real release/acquire dispatch.
void runWorker(){
 using namespace EventUpload;
 assert(pending && Writer::working());pending=false;
 do {
 ''' + dispatch + r'''
 assert(false);
 } while(false);
 assert(!Writer::working() && handles.empty());
}
void delay(int ms){
 us+=uint64_t(ms)*1000;
 if(pending && EventUpload::cancel.load())runWorker();
}

using namespace EventUpload;
void reset(){
 assert(handles.empty() && !pending && !Writer::working());
 disk.clear();saved.clear();sent.clear();failWrite.clear();
 linkState=-1;canJoin=writeOK=network=classifier=true;preempt=false;response=200;
 policy=Hybrid::Policy{};Settings::current=Settings::Policy{};
 clip=a;slot.pcm=b;clipCount=CLIP;clipStartUs=1000000;clipSequence=0;clockKnown=true;
 sdMounted=true;wifiOnly=storageFault=Resilience::latched=false;
 workerHandle=&pending;writeJob=Writer::perform;cancel.store(false);
 submitted=delivered=marked=failed=scored=flagged=deferred=0;
 Writer::ok=true;Writer::count=0;Writer::nextJob=Writer::radioStart=Writer::radioIdleAt=0;
 Writer::spills=Writer::preempted=Writer::timeouts=Writer::retries=Writer::saves=0;
}
void capture(int tag,const char* kind="event"){
 std::fill(clip,clip+CLIP*RECORD_RATIO,int16_t(tag));
 clipStartUs+=1000000;us+=10000;
 assert(Writer::handoff(kind,"test"));
 runWorker();
}
void tickAt(uint64_t t){
 assert(t>=us);us=t;Writer::tick();assert(pending);runWorker();
}
bool markedOnCard(int i){
 auto& path=saved.at(i);
 assert(disk.count(path+".upload"));
 return DayDelivery::hasReceipt(path.c_str(),(path+".acked").c_str());
}
int main(){
 #if defined(_MSC_VER)
 _set_error_mode(_OUT_TO_STDERR);
 #endif
 reset();
 workerHandle=nullptr;
 assert(!Writer::handoff("event","test") && clip==a && slot.pcm==b && !pending);
 workerHandle=&pending;
 std::fill(a,a+CLIP*RECORD_RATIO,55);
 assert(Writer::handoff("event","max_duration"));
 assert(Writer::job.audio==a && slot.pcm==a && clip==b && Writer::working());
 assert(Writer::job.count==CLIP && Writer::job.start==1000000 && Writer::job.candidates==2);
 std::fill(b,b+CLIP*RECORD_RATIO,71);
 clipStartUs=4000000;clipCount=CLIP/2;candidatesInClip=12;
 assert(!Writer::handoff("event","pressure") && clip==b && slot.pcm==a);
 Writer::tick();
 runWorker();
 assert(Writer::ok && sent.size()==1 && sent[0].live && markedOnCard(0));
 assert(sent[0].body==string((char*)a,sizeof(a)) && disk[saved[0]].substr(44)==sent[0].body);
 assert(clip==b && clip[0]==71 && Writer::job.start==1000000 && Writer::job.candidates==2);
 assert(Writer::handoff("event","pressure") && clip==a && slot.pcm==b);
 runWorker();
 assert(sent.size()==2 && sent[1].live && sent[1].body==string((char*)b,sizeof(b)/2));
 assert(markedOnCard(1) && !Writer::count && submitted==2 && delivered==2 && marked==2);
 puts("PASS completed clip handoff, immutable snapshot, busy refusal, buffer swap and durable ACK");

 reset();
 capture(60,"periodic");clockKnown=false;capture(61);clockKnown=true;
 assert(!scored && !submitted && !Writer::count && saved.size()==2);
 policy.mode=Mode::Morning;capture(60);
 policy.mode=Mode::Near;network=false;capture(60);network=true;
 Settings::current.mode=Settings::Mode::Strict;
 capture(10);
 assert(deferred==1 && Writer::spills==3 && !markedOnCard(4) && sent.empty());
 capture(62);assert(sent.size()==1 && markedOnCard(5));
 Settings::current.mode=Settings::Mode::Near;
 capture(10);assert(sent.size()==2 && markedOnCard(6));
 classifier=false;Settings::current.mode=Settings::Mode::Strict;
 capture(3);assert(markedOnCard(7)); // unknown score follows the fail-open upload policy
 puts("PASS scheduled and invalid-clock exclusions, morning, offline, strict, near and unknown");

 reset();
 response=DayTransport::STALL;capture(15);
 assert(Writer::count==1 && Writer::timeouts==1 && failed==1 && !markedOnCard(0));
 assert(Writer::queue[0].due==us+15*Night::SECOND && sent[0].live);
 auto due=Writer::queue[0].due;
 tickAt(due-Night::SECOND);assert(sent.size()==1);
 response=200;capture(70);
 assert(sent.size()==2 && sent[1].live && markedOnCard(1) && !markedOnCard(0));
 std::fill(slot.pcm,slot.pcm+CLIP*RECORD_RATIO,99);
 std::fill(clip,clip+CLIP*RECORD_RATIO,88);
 tickAt(Writer::nextJob);
 assert(sent.size()==3 && !sent[2].live && sent[0].body==sent[2].body && sent[0].name==sent[2].name);
 assert(clip[0]==88 && markedOnCard(0) && Writer::retries==1 && !Writer::count);
 puts("PASS timed retry reloads the old WAV and never marks replay live");

 reset();
 response=503;capture(67);disk[saved[0]][44]^=1;response=200;
 tickAt(Writer::queue[0].due);
 assert(sent.size()==1 && !Writer::count && Writer::spills==1 && !markedOnCard(0));
 reset();
 response=503;capture(68);disk[saved[0]].resize(44);response=200;
 tickAt(Writer::queue[0].due);
 assert(sent.size()==1 && Writer::spills==1 && !markedOnCard(0));
 reset();
 policy.captureHold=true;capture(50);policy.captureHold=false;
 failWrite=saved.at(0)+".acked.tmp";tickAt(Writer::nextJob);
 assert(sent.size()==1 && !sent[0].live && delivered==1 && !marked && !markedOnCard(0));
 assert(!Writer::count && Writer::spills==1);
 puts("PASS changed and truncated media blocked, failed local ACK left for day scan");

 reset();
 preempt=true;capture(75);
 assert(Writer::count==1 && Writer::preempted==1 && !failed && !policy.consecutive && !markedOnCard(0));
 preempt=false;tickAt(Writer::nextJob);
 assert(!cancel.load() && sent.size()==2 && !sent[1].live && markedOnCard(0));
 reset();
 assert(Writer::handoff("event","test"));Writer::wait(true);
 assert(!pending && !Writer::working() && cancel.load() && saved.size()==1 && sent.empty());
 assert(Writer::count==1 && !markedOnCard(0));tickAt(Writer::nextJob);
 assert(markedOnCard(0) && !sent.at(0).live);
 reset();
 auto start=us;
 assert(Writer::handoff("event","test"));Writer::wait(false);
 assert(us-start>4000000 && us-start<4010000 && saved.size()==1 && sent.empty());
 puts("PASS cancellation on pressure, request preemption, wait timeout, deferred replay");

 reset();
 canJoin=false;capture(55);
 assert(failed==1 && !sent.size() && Writer::count==1 && !markedOnCard(0));
 canJoin=true;response=503;
 tickAt(Writer::queue[0].due);tickAt(Writer::queue[0].due);
 assert(policy.consecutive==3 && policy.resumeUs==us+120*Night::SECOND);
 auto resume=policy.resumeUs;response=200;
 tickAt(resume-Night::SECOND);assert(sent.size()==2);
 tickAt(resume);assert(!Writer::count && !policy.consecutive && markedOnCard(0));
 reset();
 writeOK=false;capture(77);
 assert(!Writer::ok && !Writer::handoff("event","test") && sent.empty() && saved.empty());
 puts("PASS association failure, three-failure cooldown, recovery and failed persistence");

 reset();
 policy.captureHold=true;
 for(int i=0;i<32;i++)capture(4);
 assert(Writer::count==32 && !submitted && !Writer::spills);
 capture(5);capture(81);
 assert(Writer::count==32 && Writer::spills==2 && saved.size()==34);
 for(int i=0;i<34;i++)assert(!markedOnCard(i));
 policy.captureHold=false;tickAt(Writer::nextJob);
 assert(sent.size()==1 && markedOnCard(33) && !sent[0].live);
 Writer::finish();
 assert(!Writer::count && !Writer::working() && !Writer::radioStart && handles.empty());
 for(int i=0;i<33;i++)assert(!markedOnCard(i) && disk.count(saved[i]));
 reset();
 Resilience::ready=Resilience::latched=wifiOnly=true;sdMounted=false;
 Writer::nextProbe=0;SD.present=false;
 Writer::probe();assert(!sdMounted && Resilience::latched && SD.mounts==1);
 SD.present=true;SD.mounts=0;Writer::probe();assert(!SD.mounts);
 us=Writer::nextProbe;SD.corrupt=true;Writer::probe();
 assert(SD.mounts==2 && Resilience::latched && !sdMounted && handles.empty());
 us=Writer::nextProbe;SD.corrupt=false;Writer::probe();
 assert(Resilience::latched && !sdMounted && disk.at("/sd/probe_00000001.bin")=="bad");
 disk.clear();us=Writer::nextProbe;SD.mounts=0;clockKnown=false;
 Writer::probe();
 assert(!Resilience::latched && sdMounted && SD.mounts==2 && !wifiOnly && handles.empty());
 assert(!strncmp(folder,"/offline_UNKNOWN_",17) && disk.empty());
 puts("PASS no-card cooldown, corrupt remount, exclusive probe collision and offline restoration");
 puts("PASS queue saturation, priority replacement, finish preserves all unsent originals");
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        source = tmp / 'writer.cpp'
        source.write_text(mock, encoding='utf8')
        exe = tmp / ('writer.exe' if os.name == 'nt' else 'writer')
        if os.name == 'nt':
            cmd = ['cl', '/nologo', '/utf-8', '/std:c++17', '/EHsc',
                   '/D_CRT_SECURE_NO_WARNINGS', '/I'+str(d), str(source), '/Fe:'+str(exe)]
        else:
            cmd = ['g++', '-std=c++17', '-Wall', '-Wextra', '-I'+str(d), str(source), '-o', str(exe)]
        subprocess.run(cmd, cwd=tmp, check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True, timeout=20)


if __name__ == '__main__':
    main()
