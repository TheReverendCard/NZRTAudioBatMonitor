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
int now=50;
time_t stub_time(void*) {return now;}
uint64_t esp_timer_get_time(){return 1000000ULL*now;}
void delay(int){}
struct{template<class... A> void printf(A...){} void println(const char*){}} Serial;
struct{uint64_t getEfuseMac(){return 0x123456789abcULL;}} ESP;
struct{int status(){return WL_CONNECTED;}} WiFi;
std::map<string,string> disk;
std::set<string> dirs;
struct Handle { string path; size_t off; };
std::map<int,Handle> handles;
struct stub_stat { long st_size; int st_mode; };
#define S_ISDIR(x) ((x)==1)
struct stub_dirent { char d_name[256]; };
struct stub_DIR { std::vector<string> names; size_t next=0; stub_dirent e; };
int opens=0, firstOpens=-1, seq=0;
string failWrite, failPost;
int stub_stat(const char *p,struct stub_stat *s){
 if(dirs.count(p)){s->st_mode=1;return 0;}
 if(!disk.count(p))return -1;
 s->st_mode=0;s->st_size=(long)disk[p].size();return 0;
}
stub_DIR* stub_opendir(const char *path){
 if(!dirs.count(path))return nullptr;
 auto *out=new stub_DIR;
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
int stub_closedir(stub_DIR *d){delete d;return 0;}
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
 memcpy(p,data.data()+h.off,len);h.off+=len;return len;
}
std::vector<string> posts;
int duration=0;
namespace Resilience {
uint8_t ioScratch[4096];
uint32_t fnv(const uint8_t *p,size_t n){uint32_t h=2166136261U;while(n--)h=(h^*p++)*16777619U;return h;}
bool post(const char *url,const char*,const char *file,const uint8_t*,size_t,uint32_t,bool=false,int64_t=0,uint32_t=0){
 if(!strcmp(url,"clip")){
  if(firstOpens<0)firstOpens=opens;
  posts.push_back(file); now+=duration;
 }
 return !failPost.size()||string(file).find(failPost)==string::npos;
}
}
'''
tests=r'''
using namespace DayDelivery;
void reset(){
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
int main(){
 assert(!DeliveryPlan::rotate("/night_a",0)&&!DeliveryPlan::rotate("/night_a",127));
 assert(DeliveryPlan::rotate("/night_a",128)&&DeliveryPlan::rotate("/night_a",256));
 assert(!DeliveryPlan::rotate("/startup_a",128)&&!DeliveryPlan::rotate("/bench_a",128));
 string old="/sd/night_20261227T072000Z_aabbccdd", fresh="/sd/night_20261230T072000Z_1122abcd";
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
 puts("PASS recovery, priority, restart, bench isolation, activity, corruption, low RAM, retries, idle and deadline");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    tmp=Path(tmp);cpp=tmp/'sim.cpp';cpp.write_text(mock+header+tests,encoding='utf-8')
    exe=tmp/('sim.exe' if os.name=='nt' else 'sim')
    cmd=(['cl','/nologo','/utf-8','/std:c++17','/EHsc','/D_CRT_SECURE_NO_WARNINGS','/I'+str(d),str(cpp),'/Fe:'+str(exe)] if os.name=='nt' else
          ['g++','-std=c++17','-Wall','-Wextra','-I'+str(d),str(cpp),'-o',str(exe)])
    subprocess.run(cmd,cwd=tmp,check=True)
    subprocess.run([str(exe)],check=True,cwd=tmp)
