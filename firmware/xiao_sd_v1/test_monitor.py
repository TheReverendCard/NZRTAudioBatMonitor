"""Replay deterministic PCM through the actual capture loop and pretrigger ring."""
import os, subprocess, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
D = ROOT / 'xiao_bat_overnight'
ino = (D / 'xiao_bat_overnight.ino').read_text(encoding='utf8')
def between(first, after):
    start = ino.index(first)
    return ino[start:ino.index(after, start)]

main = r'''
#include <cstdint>
#include <cstring>
#include <cassert>
#include <cstdio>
#include <cmath>
#include <atomic>
#include <string>
#include <vector>
#include <ctime>
#include "NightPolicy.h"
using namespace std;
constexpr unsigned PCM_SAMPLE_RATE_HZ=96000,RECORD_RATIO=2,PCM_BLOCK=512,PRE=48000;
constexpr unsigned CLIP=960000,PERIODIC_CLIP_SECONDS=10,PERIODIC_SECONDS=1800,POST_EVENT_SECONDS=3;
constexpr float MIN_TRIGGER_RMS=4,TRIGGER_RMS_MULTIPLIER=2;
static int16_t memory[2][CLIP*2],ring[PRE*2],widePCM[1024],pcm[512],*clip=memory[0];
static uint32_t ringCount,ringPos,clipCount,clipped,candidatesInClip,clippedAtClipStart;
static uint64_t runSamples,totalSamples,runFirstSampleUs,gapStartUs,gapEndUs,clipStartUs,triggerUs,lastReadEnd;
static float baselinePower,thresholdPower,clipPeakPower,sessionPeakPower;
static int overflowCount,lastReadError,captureErrors;

static bool clockKnown=true;
struct {void flush(){}}logFile;
struct {int peek(){return 0;} operator bool(){return false;}}Serial;
static int blocks,first,last,failAt,extra,freeAt;
struct Record { string kind; uint64_t start; size_t n; bool valid; };
static vector<Record> files;
static bool stalled;
static int starts;
static time_t simulatedTime(void*){return blocks;}
#define time simulatedTime
static uint64_t esp_timer_get_time(){return 1000000+uint64_t(blocks)*512*1000000/96000;}
static uint64_t utcUs(uint64_t t){return t;}
static void logLine(const char*,...){}
static bool calibrate(){baselinePower=1;thresholdPower=16;return true;}
static bool useDestination(){return true;}
static bool startMic(){++starts;ringCount=ringPos=0;runSamples=0;return true;}
static void stopMic(){}
static void noteRunEnd(const char*,bool){}
static void pauseCapture(const char*,bool){}
static void finishPreviousGap(){}
static void pattern(int,int){}
static void releaseWriter();
static bool readBlock(){
  if(++blocks==failAt)return false;
  if(blocks==freeAt)releaseWriter();
  lastReadEnd=esp_timer_get_time();
  for(int i=0;i<1024;i++)widePCM[i]=int16_t((blocks-1)*1024+i);
  return true;
}
static float powerOf(int16_t*,size_t){return ((blocks>=first && blocks<=last) || blocks==extra)?17:16;}
static bool saveClip(const char* kind,const char*,bool valid){
  // Check every PCM16 sample, including both sides of non-aligned boundaries.
  // Use the recorded start, not the handoff time. Delayed files must
  // contain the original PCM without any tentative quiet suffix.
  assert(clipStartUs>=1000000);
  uint64_t absolute=((clipStartUs-1000000)*PCM_SAMPLE_RATE_HZ+500000)/1000000;
  assert(clipCount<=CLIP);
  for(size_t j=0;j<clipCount*RECORD_RATIO;j++)assert(clip[j]==int16_t(absolute*2+j));
  files.push_back({kind,clipStartUs,clipCount,valid});return true;
}
namespace EventUpload{
  void *workerHandle=memory;
  std::atomic<bool> cancel{false};
  void captureError(){}
  struct {bool captureHold=false;}policy;
}
namespace Writer {
 bool ok=true,busy=false;
 int rollovers,pauses;
 void tick(){} void wait(bool){busy=false;} void finish(){busy=false;} void off(){}
 bool working(){return busy;}
 bool handoff(const char* kind,const char* why){
   if(busy)return false;
   saveClip(kind,why,true);
   clip=clip==memory[0]?memory[1]:memory[0];busy=stalled;return true;
 }
}
static void releaseWriter(){Writer::busy=false;stalled=false;}
'''
main+=between('void remember(', 'void put16(')+between('void acceptRead() {','int compareFloat(')
main+=between('static uint32_t waitCount=','void printSchedule(')
main+=r'''
void reset(int begin,int end){
 blocks=failAt=starts=captureErrors=Writer::rollovers=Writer::pauses=freeAt=extra=0;first=begin;last=end;
 files.clear();stalled=Writer::busy=false;EventUpload::cancel=false;
}
int main(){
 reset(1,4000);assert(monitorNight(5000));
 assert(files.size()==3 && starts==1 && !Writer::pauses && Writer::rollovers==2);
 assert(files[0].kind=="periodic" && files[1].kind=="event" && files[2].kind=="event");
 assert(files[1].start==files[0].start+10000000 && files[2].start==files[1].start+10000000);
 assert(files[2].n==(4000+563)*512-2*CLIP);
 reset(2100,4600);assert(monitorNight(5400));
 assert(files.size()==3 && starts==1 && Writer::rollovers==1);
 assert(files[1].n==CLIP && files[2].start==files[1].start+10000000);
 assert(files[2].n==PRE+(4600-2100+563)*512-CLIP);
 reset(1,0);assert(monitorNight(2600));assert(files.size()==1 && !Writer::rollovers);
 reset(2100,2100);assert(monitorNight(2800));
 assert(files.size()==2 && files[1].n==PRE+563*512);
 reset(1,5000);stalled=true;assert(monitorNight(4000));
 assert(Writer::pauses==1 && starts==2 && EventUpload::cancel && files.size()==3);
 assert(capPauses==1 && !waitCount);
 // A 10s scheduled write is busy for 6.53s. A 3.50s event must finish
 // at the original sample even though handoff is deferred by 2.33s.
 reset(2100,2100); stalled=true;freeAt=3100;assert(monitorNight(3500));
 assert(waitCount==1 && waitSamples==(3100-2663)*512 && !waitRetriggers);
 assert(starts==1 && !Writer::pauses && !capPauses && EventUpload::cancel);
 assert(files.size()==2 && files[1].n==PRE+563*512 && files[1].valid);
 // Retrigger while the second buffer is held. Keep every sample of the
 // bridge, then the complete normal tail after the new detection.
 reset(2100,2100);stalled=true;freeAt=3100;extra=2900;assert(monitorNight(3600));
 assert(waitCount==1 && waitRetriggers==1 && starts==1 && !Writer::pauses);
 assert(files.size()==2 && files[1].n==PRE+(2900-2100+563)*512);
 // Repeated waits in one clip, then a real rollover during the bridge.
 reset(2100,2100);stalled=true;freeAt=3700;extra=2850;assert(monitorNight(3900));
 assert(waitCount==2 && waitRetriggers==1 && !capPauses && !Writer::pauses);
 assert(files.size()==2 && files[1].n==PRE+(2850-2100+563)*512);
 reset(2100,2100);stalled=true;freeAt=3800;extra=3650;assert(monitorNight(4400));
 assert(waitCount==1 && waitRetriggers==1 && !capPauses && !Writer::pauses);
 assert(files.size()==3 && files[1].n==CLIP && files[2].start==files[1].start+10000000);
 assert(files[2].n==PRE+(3650-2100+563)*512-CLIP);
 // An inherited tail may contain no new candidates after a file boundary.
 reset(1,1850);stalled=true;freeAt=3150;assert(monitorNight(3400));
 assert(waitCount==1 && !Writer::pauses && files.size()==2);
 assert(files[1].n==(1850+563)*512-CLIP);
 // Drain a held quiet tail at the end of the session and on read failure.
 reset(2100,2100);stalled=true;assert(monitorNight(2850));
 assert(waitCount==1 && files.size()==2 && files[1].n==PRE+563*512 && files[1].valid);
 reset(2100,2100);stalled=true;failAt=2850;assert(!monitorNight(3000));
 assert(waitCount==1 && files.size()==2 && files[1].n==PRE+563*512 && !files[1].valid);
 // An indefinitely stalled writer must never lead to a buffer overwrite.
 reset(2100,2100);stalled=true;assert(monitorNight(4200));
 assert(waitCount==1 && files.size()==2 && files[1].n==PRE+563*512);
 assert(capPauses==1 && Writer::pauses==1 && starts==2);
 puts("PASS quiet tail retention, retrigger continuity, repeated deferrals, rollover, session drain and hard cap");
 reset(1,5000);failAt=2000;assert(!monitorNight(4000));
 assert(captureErrors==1 && files.size()==2 && !files[1].valid && EventUpload::policy.captureHold);
 Night::Rank q[3];
 q[0].born=1;q[0].score=1;
 q[1].born=2;q[1].score=42;
 q[2].born=3;
 assert(Night::next(q,3,4,40,false)==1);
 q[1].due=20;
 assert(Night::next(q,3,4,40,true)==2);
 assert(Night::next(q,3,Night::AGE+1,40,false)==0);
 assert(Night::next(q,3,Night::AGE+1,40,true)==1);
 assert(Night::budget(1)==20000 && Night::budget(3840000)==48400);
 puts("PASS actual monitor loop, 192 kHz sample continuity, pretrigger, tail, pressure, invalid partial, priority and ageing");
}
'''
with tempfile.TemporaryDirectory() as t:
    tmp=Path(t)
    cpp=tmp/'monitor.cpp'
    cpp.write_text(main,encoding='utf8')
    exe=tmp/('monitor.exe' if os.name=='nt' else 'monitor')
    cmd=(['cl','/nologo','/utf-8','/std:c++17','/EHsc','/I'+str(D),str(cpp),'/Fe:'+str(exe)] if os.name=='nt' else
          ['g++','-std=c++17','-Wall','-Wextra','-I'+str(D),str(cpp),'-o',str(exe)])
    subprocess.run(cmd,cwd=tmp,check=True)
    subprocess.run([str(exe)],check=True,timeout=15)
