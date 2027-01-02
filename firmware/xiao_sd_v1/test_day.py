"""Build and execute real DayDelivery.h against an in-memory card and receiver."""
from pathlib import Path
import os,subprocess,tempfile,re
root=Path(__file__).resolve().parent
d=root/'xiao_bat_overnight'
header=(d/'DayDelivery.h').read_text(encoding='utf8')
# Keep delivery code intact, replace only the POSIX/ESP and Arduino boundaries.
header=re.sub(r'^#include.*$|^#pragma once','',header,flags=re.M)
for name in ('stat','time','open','read','write','close','unlink','rename','opendir','readdir','closedir','fsync','fstat','dirent','DIR'):
    header=re.sub(r'\b'+name+r'\b','stub_'+name,header)
mock=r'''
#include <algorithm>
#include <vector>
#include <string>
#include <map>
#include <set>
#include <cstdio>
#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cassert>
using std::string;
using std::min;
#if defined(_WIN32)
using ssize_t=long long;
#endif
constexpr int O_RDONLY=0,O_WRONLY=1,O_CREAT=2,O_TRUNC=4,WL_CONNECTED=3;
constexpr int MALLOC_CAP_SPIRAM=1,MALLOC_CAP_8BIT=2;
bool low=false;
void *heap_caps_realloc(void *p,size_t n,int){return low?nullptr:realloc(p,n);}
#include "DeliveryPlan.h"
#include "ClockPolicy.h"
#include "SleepPolicy.h"
int now=50;
time_t stub_time(void*) {return now;}
uint64_t esp_timer_get_time(){return 1000000ULL*now;}
void delay(int){}
struct{template<class... A> void printf(A...){} void println(const char*){}} Serial;
struct{uint64_t getEfuseMac(){return 0x123456789abcULL;}} ESP;
int linkState=WL_CONNECTED;
struct{int status(){return linkState;}} WiFi;
std::map<string,string> disk;
std::set<string> dirs;
struct Handle { string path; size_t off; };
std::map<int,Handle> handles;
struct stub_stat { long st_size; int st_mode; };
#define S_ISDIR(x) ((x)==1)
struct stub_dirent { char d_name[256]; };
struct stub_DIR { std::vector<string> names; size_t next=0; stub_dirent e; };
int opens=0, firstOpens=-1, seq=0, openDirs=0;
size_t wavReadBytes=0;
string failWrite, failPost;
int stub_stat(const char *p,struct stub_stat *s){
 if(dirs.count(p)){s->st_mode=1;return 0;}
 if(!disk.count(p))return -1;
 s->st_mode=0;s->st_size=(long)disk[p].size();return 0;
}
stub_DIR* stub_opendir(const char *path){
 if(!dirs.count(path))return nullptr;
 ++openDirs;auto *out=new stub_DIR;
 string pre=string(path)+"/";
 auto add=[&](string n){if(n.find(pre)==0 && n.find('/',pre.size())==string::npos)out->names.push_back(n.substr(pre.size()));};
 for(auto &kv:disk)add(kv.first);
 for(auto &n:dirs)add(n);
 return out;
}
stub_dirent* stub_readdir(stub_DIR* d){
 if(d->next==d->names.size())return nullptr;
 strcpy(d->e.d_name,d->names[d->next++].c_str());return &d->e;
}
int stub_closedir(stub_DIR *d){--openDirs;delete d;return 0;}
int stub_open(const char *p,int flags,...){
 ++opens;
 if(!flags && !disk.count(p))return -1;
 if(flags && string(p).find(".tmp")==string::npos)assert(false);
 if(flags && failWrite==p)return -1;
 if(flags)disk[p]="";
 handles[++seq]={p,0};return seq;
}
int stub_close(int id){return handles.erase(id)?0:-1;}
int stub_fsync(int){return 0;}
int stub_fstat(int id,struct stub_stat *s){return stub_stat(handles.at(id).path.c_str(),s);}
int stub_unlink(const char *p){assert(string(p).find(".wav")==string::npos||string(p).find(".acked")!=string::npos);return disk.erase(p)?0:-1;}
int stub_rename(const char *p,const char *q){disk[q]=disk.at(p);disk.erase(p);return 0;}
ssize_t stub_write(int id,const void *p,size_t n){disk[handles.at(id).path].append((const char*)p,n);return n;}
ssize_t stub_read(int id,void *p,size_t n){
 auto &h=handles.at(id);auto &data=disk[h.path];size_t len=min(n,data.size()-h.off);
 if(h.path.size()>=4 && h.path.compare(h.path.size()-4,4,".wav")==0)wavReadBytes+=len;
 memcpy(p,data.data()+h.off,len);h.off+=len;return len;
}
std::vector<string> posts;
int duration=0,offline=0,activityPosts=0;
namespace Resilience {
uint8_t ioScratch[4096];
uint32_t fnv(const uint8_t *p,size_t n){uint32_t h=2166136261U;while(n--)h=(h^*p++)*16777619U;return h;}
bool post(const char *url,const char*,const char *file,const uint8_t*,size_t,uint32_t,bool=false,int64_t=0,uint32_t=0,int *code=nullptr){
 if(code)*code=offline?offline:200;
 if(strcmp(url,"clip"))activityPosts++;
 if(!strcmp(url,"clip")){
  if(firstOpens<0)firstOpens=opens;
  posts.push_back(file); now+=duration;
 }
 if(offline)return false;
 if(failPost.size() && string(file).find(failPost)!=string::npos){if(code)*code=409;return false;}
 return true;
}
}
'''
tests=r'''
using namespace DayDelivery;
void reset(){
 assert(openDirs==0);wavReadBytes=0;
 offline=activityPosts=0;linkState=WL_CONNECTED;
 disk.clear();dirs={"/sd"}; posts.clear(); opens=0;firstOpens=-1;
 failWrite=failPost=""; low=false; now=50; duration=0;assert(handles.empty());
}
string add(const string &folder,int id,bool ack=false,string type="event"){
 dirs.insert(folder);
 char name[64];snprintf(name,sizeof(name),"/%s_20261227T121010Z_%05d.wav",type.c_str(),id);
 string file=folder+name;
 string b(48,0);
 auto le=[&](int i,unsigned x,int n){for(int j=0;j<n;j++) b[i+j]=char((x>>(8*j))&255);};
 b.replace(0,4,"RIFF");le(4,40,4);b.replace(8,8,"WAVEfmt ");le(16,16,4);le(20,1,2);le(22,1,2);
 le(24,192000,4);le(28,384000,4);le(32,2,2);le(34,16,2);b.replace(36,4,"data");le(40,4,4);le(44,id,4);
 disk[file]=b;
 Meta m;m.valid=1;m.bytes=4;m.rate=192000;m.utc=1798373410000000LL;
 m.hash=Resilience::fnv((const uint8_t*)b.data()+44,4);
 char text[192];formatMeta(text,sizeof(text),m);disk[file+".upload"]=text;
 if(ack){
  receiptText(text,sizeof(text),4,m.hash);disk[file+".acked"]=text;
  if(type=="event")disk[file+".activity.acked"]=ACTIVITY_ACK;
 }
 return file;
}
Totals run(bool complete,int deadline=999999,bool bench=false){
 uint8_t pcm[64];Totals t;
 bool r=scan("clip","journal","",pcm,sizeof(pcm),deadline,bench?0:1800,bench,true,t);
 assert(r==complete);assert(handles.empty());return t;
}
// Exercise one-shot requests. The scan must latch them across close/cleanup.
unsigned polls=0, pulseAt=0;
bool pulse(){return ++polls==pulseAt;}
bool duringAudit(){return opens>=32;}
bool duringPayload(){return wavReadBytes>=44+sizeof(Resilience::ioScratch);}
bool duringPost(){return !posts.empty();}
bool duringActivity(){return activityPosts!=0;}
Totals interruptRun(bool (*request)(),bool complete=false){
 uint8_t pcm[12288];Totals t;
 bool result=scan("clip","journal","",pcm,sizeof(pcm),999999,1800,false,true,t,nullptr,request);
 assert(result==complete && handles.empty() && !openDirs);
 if(!complete)assert(t.pending && !t.failed && !strcmp(t.stop,"usb_requested"));
 return t;
}
void interrupts(const string& folder){
 const string marker=folder+"/.delivery_complete_v1";
 // A full cold-boot recheck of a folder previously marked complete must
 // yield during the directory walk without deleting or publishing markers.
 reset();
 for(int i=0;i<1870;i++)add(folder,i,true);
 disk[marker]=DONE;
 auto prior=disk;
 auto t=interruptRun(duringAudit);
 assert(!t.done && !t.acked && !t.sent && posts.empty() && disk==prior && opens<40);
 disk.erase(marker);opens=0;
 t=interruptRun(duringAudit);
 assert(!t.done && !t.acked && !disk.count(marker) && opens<40 && posts.empty());
 assert(run(true).acked==1870 && disk.at(marker)==DONE && posts.empty());
 puts("PASS USB request interrupts a 1870-receipt audit without false completion or marker loss");

 // Interrupt an active WAV read after the first payload block.
 reset();
 string wav=add(folder,0);
 string &body=disk.at(wav);
 const uint32_t bytes=3*sizeof(Resilience::ioScratch);
 auto le=[&](int i,uint32_t value){for(int j=0;j<4;j++)body[i+j]=char(value>>(8*j));};
 body.resize(44+bytes,'x');le(4,bytes+36);le(40,bytes);
 Meta m;m.rate=192000;m.bytes=bytes;m.valid=1;m.utc=1798373410000000LL;
 m.hash=Resilience::fnv((const uint8_t*)body.data()+44,bytes);
 char text[192];formatMeta(text,sizeof(text),m);disk[wav+".upload"]=text;
 prior=disk;
 t=interruptRun(duringPayload);
 assert(!t.sent && posts.empty() && disk==prior && wavReadBytes==44+sizeof(Resilience::ioScratch));
 assert(interruptRun(nullptr,true).sent==1 && posts.size()==1 && disk.at(marker)==DONE);
 puts("PASS USB interruption between PCM blocks, closed handles, no partial POST, clean retry");

 // A real ACK survives cancellation. Failed/cancelled HTTP calls do not
 // become either a false receipt or a receiver failure.
 for(int error : {0,-1}){
   reset();wav=add(folder,0);offline=error;
   t=interruptRun(duringPost);
   assert(t.sent==(error?0:1) && !activityPosts && disk.count(wav+".acked")==t.sent);
   assert(!disk.count(marker) && posts.size()==1);
   offline=0;
   assert(run(true).sent==(error?1:0) && activityPosts==1 && disk.at(marker)==DONE);
 }
 reset();wav=add(folder,0,true);disk.erase(wav+".activity.acked");offline=-1;
 t=interruptRun(duringActivity);
 assert(!t.sent && posts.empty() && !disk.count(wav+".activity.acked") && !disk.count(marker));
 offline=0;assert(!run(true).sent && posts.empty() && activityPosts==2 && disk.at(marker)==DONE);
 puts("PASS interrupted POST preserves real ACK, defers cancelled audio and activity without failures");

 // At every polling point in a minimal upload, a single callback pulse
 // must safely stop this pass. The next pass must finish exactly once.
 reset();add(folder,0);polls=pulseAt=0;
 assert(interruptRun(pulse,true).sent==1);
 unsigned total=polls;assert(total>10);
 for(unsigned i=1;i<=total;i++){
   reset();wav=add(folder,0);polls=0;pulseAt=i;
   t=interruptRun(pulse);
   assert(polls==i && disk.count(wav));
   if(disk.count(marker))assert(disk.count(wav+".acked") && disk.count(wav+".activity.acked"));
   run(true);
   assert(posts.size()==1 && activityPosts==1 && disk.at(marker)==DONE && !openDirs);
 }
 printf("PASS one-shot USB preemption at all %u polling points, exact resume\n",total);
}
int main(){
 assert(!DeliveryPlan::rotate("/night_a",0)&&!DeliveryPlan::rotate("/night_a",127));
 assert(DeliveryPlan::rotate("/night_a",128)&&DeliveryPlan::rotate("/night_a",256));
 assert(!DeliveryPlan::rotate("/startup_a",128)&&!DeliveryPlan::rotate("/bench_a",128));
 string old="/sd/night_20261227T072000Z_aabbccdd", fresh="/sd/night_20261230T072000Z_1122abcd";
 interrupts(old);
 reset();
 for(int i=0;i<1844;i++)add(old,i,i<1011);
 for(int i=0;i<274;i++)add(fresh,i,false,i==0?"periodic":"event");
 add("/sd/bench_20261231T000000Z_12345678",0);
 auto t=run(true);
 assert(t.sent==1107 && t.done==2 && t.acked==2118 && t.triggeredSent==1106);
 assert(posts[0].find("night_20261230")!=string::npos && posts[273].find("_01011.wav")!=string::npos);
 assert(posts.back().find("periodic")!=string::npos && firstOpens<20);
 printf("1844 + 274 WAVs, 1011 prior receipts, %u uploads, %d file opens to first POST\n",t.sent,firstOpens);
 posts.clear();assert(!run(true).sent && posts.empty());
 assert(run(true,1000,true).sent==1);
 reset();string a=add(old,0,true);disk[a+".acked"]="bad";
 assert(run(true).sent==1);
 disk.erase(a+".activity.acked");assert(!run(true).sent && disk.count(a+".activity.acked"));
 reset();add(old,1);add(fresh,1);failPost="night_20261227";assert(run(false).sent==1 && posts.size()==2);
 failPost="";assert(run(true).sent==1);
 reset();a=add(old,1);failWrite=a+".acked.tmp";assert(!run(false).sent && !disk.count(a+".acked"));
 failWrite="";assert(run(true).sent==1 && posts.at(0)==posts.at(1));
 reset();a=add(fresh,1);disk[a][46]^=2;assert(run(false).failed==1 && posts.empty());
 reset();a=add(old,1);disk.erase(a+".upload");low=true;assert(run(true).recovered==1);
 reset();a=add(old,1);add(old,2);duration=1900;assert(run(true).sent==2);
 reset();a=add(old,1);add(old,2);duration=5;t=run(false,54);assert(t.sent==1 && posts.size()==1 && !strcmp(t.stop,"cutoff"));
 assert(!disk.count(old+"/.delivery_complete_v1"));
 assert(run(true).sent==1);
 reset();add(old,3);assert(!run(false,50).sent && posts.empty());
 reset();
 for(int i=0;i<1844;++i)add(old,i,i<1011);
 for(int i=0;i<98;++i)add("/sd/night_20261228T072000Z_01010101",i);
 for(int i=0;i<233;++i)add("/sd/night_20261229T072000Z_02020202",i);
 for(int i=0;i<274;++i)add(fresh,i);
 offline=-1;t=run(false);
 assert(t.sent==0 && posts.size()==3 && posts[0].find("night_20261230")!=string::npos);
 posts.clear();offline=0;t=run(true);
 assert(t.sent==1438 && t.done==4 && t.acked==2449);
 assert(posts[274].find("night_20261229")!=string::npos && posts[507].find("night_20261228")!=string::npos);
 assert(posts[605].find("night_20261227")!=string::npos);
 posts.clear();assert(run(true).sent==0 && posts.empty());
 puts("PASS four nights, outage, 2449 WAVs, 1011 prior ACKs, 1438 delivered, zero repeats");
 for(int error : {-1,429,500,502,503,504}){
   reset();for(int i=0;i<12;i++)add(fresh,i);
   offline=error;t=run(false);
   assert(t.sent==0 && t.failed==3 && posts.size()==3 && !strcmp(t.stop,"receiver_unavailable"));
   assert(!disk.count(fresh+"/.delivery_complete_v1"));
   posts.clear();offline=0;assert(run(true).sent==12 && posts.size()==12 && !run(true).sent);
 }
 reset();for(int i=0;i<6;i++){a=add(old,i,true);disk.erase(a+".activity.acked");}
 offline=-1;t=run(false);assert(posts.empty() && activityPosts==3 && t.pending);
 offline=0;assert(!run(true).sent && posts.empty() && activityPosts==9);
 reset();for(int i=0;i<6;i++)add(fresh,i);
 failPost="_0000";assert(!run(false).sent && posts.size()==6); // individual 409s do not end the scan
 failPost="";assert(run(true).sent==6);
 reset();for(int i=0;i<7;i++)add(old,i);
 linkState=-1;offline=-1;t=run(false);
 assert(!strcmp(t.stop,"wifi_disconnected") && posts.size()==1 && t.failed==1);
 linkState=WL_CONNECTED;offline=0;assert(run(true).sent==7);
 // Recreate the partial 2 January receipt set on six rotated folders.
 for(const char *why:{"wifi_connect_failed","wifi_disconnected","receiver_unavailable"}){
   assert(DeliveryPlan::canRejoin(0,why,26000));
   assert(!DeliveryPlan::canRejoin(1,why,26000));
   assert(!DeliveryPlan::canRejoin(0,why,25000));
 }
 for(const char *why:{"scan_finished","no_progress","cutoff"})
   assert(!DeliveryPlan::canRejoin(0,why,300000));
 reset();
 for(int i=0;i<=760;++i){
   const string folder="/sd/night_20270101T10000"+std::to_string(i/128)+"Z_12345678";
   bool received=i>=640 && i<=685 && i!=662 && i!=677 && i!=683;
   string f=add(folder,i,received,(i==662||i==683||i%127==0)?"periodic":"event");
   if(i==681)disk.erase(f+".activity.acked");
 }
 offline=-10;t=run(false);
 assert(t.failed==3 && !t.sent && DeliveryPlan::canRejoin(0,t.stop,100000));
 offline=0; posts.clear();
 uint8_t tmp[64]; t=Totals{};static int hooks=0;
 assert(scan("clip","journal","",tmp,sizeof(tmp),999999,1800,false,true,t,[](){++hooks;}));
 assert(hooks>0 && t.sent==718 && t.acked==761 && t.done==6 && posts.size()==718);
 assert(posts.front().find("_00677.wav")!=string::npos);
 for(auto &file:posts)assert(file.find("_00681.wav")==string::npos);
 posts.clear();assert(!run(true).sent && posts.empty());
 puts("PASS 761 simulated WAVs, 43 previous receipts, bounded reconnect, independent activity repair");
 const int64_t sunrise=1800000000, start=sunrise+14*3600, stop=start-345;
 int64_t clock=sunrise;
 const int minutes[]={2,5,10,15,30,30};
 for(unsigned i=0;i<6;i++){
   auto retry=DeliveryPlan::nextAttempt(clock,stop,false,i+1);
   assert(retry-clock==60*minutes[i]);
   assert(RecorderSleep::wakeAt(clock,start,0,retry,300)==retry);
   clock=retry;
 }
 assert(clock==sunrise+92*60);
 assert(DeliveryPlan::retrySeconds(255)==1800);
 for(unsigned i=0;i<256;++i){
   int64_t delay=DeliveryPlan::retrySeconds(i);
   assert(delay>=120 && delay<=1800);
   assert(DeliveryPlan::nextAttempt(stop-delay,stop,false,i)>start);
   assert(DeliveryPlan::nextAttempt(stop-delay-1,stop,false,i)==stop-1);
 }
 puts("PASS 2, 5, 10, 15, 30 minute backoff, 255 stalls, progress reset and solar cutoff");
 assert(DeliveryPlan::nextAttempt(clock,stop,false,0)==clock+120);
 assert(DeliveryPlan::nextAttempt(clock,stop,true,0)==clock+86400);
 assert(DeliveryPlan::nextAttempt(stop-120,stop,false,1)>start);
 assert(RecorderSleep::wakeAt(stop-60,start,0,stop+86400,300)==start-300);
 assert(RecorderClock::guardSync(start-300,start,300,0,start-36000,false));
 assert(RecorderClock::guardSync(start-300,start,300,0,start-43841,true));
 assert(!RecorderClock::guardSync(start-40,start,300,0,start-36000,false));
 assert(!RecorderClock::guardSync(start-200,start,300,start,start-36000,false));
 assert(!RecorderClock::guardSync(start-290,start,300,0,start-300,true));
 assert(RecorderClock::needsMorningSync(sunrise,0));
 assert(!RecorderClock::needsMorningSync(sunrise,sunrise));
 assert(RecorderClock::needsMorningSync(sunrise+86433,sunrise));
 puts("PASS receiver outages, activity-only retries, recovery, backoff, solar guard and dawn correction");
 puts("PASS recovery, priority, restart, bench isolation, activity, corruption, low RAM, retries, idle and deadline");
}
'''
if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        tmp=Path(tmp);cpp=tmp/'sim.cpp';cpp.write_text(mock+header+tests,encoding='utf-8')
        exe=tmp/('sim.exe' if os.name=='nt' else 'sim')
        cmd=(['cl','/nologo','/utf-8','/std:c++17','/EHsc','/D_CRT_SECURE_NO_WARNINGS','/I'+str(d),str(cpp),'/Fe:'+str(exe)] if os.name=='nt' else
              ['g++','-std=c++17','-Wall','-Wextra','-I'+str(d),str(cpp),'-o',str(exe)])
        subprocess.run(cmd,cwd=tmp,check=True)
        subprocess.run([str(exe)],check=True,cwd=tmp)

# This is also the CI entry point for the delivery simulations.
if __name__ == "__main__":
    import sys
    for suite in ("test_transport.py", "test_rejoin.py", "test_hybrid.py", "test_event_priority.py", "remote/test_remote.py", "test_settings.py", "test_usb.py", "test_monitor.py", "test_writer.py", "remote/test_v1_policy.py"):
        subprocess.run([sys.executable, "-B", str(root / suite)], check=True)
