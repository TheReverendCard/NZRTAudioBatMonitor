#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <stddef.h>
#include "StorageDiagnostics.h"
#include "DayLink.h"

// Independent of SD. NVS provides power-loss tolerant key updates; this is a
// bounded diagnostic journal, not an audio store. Do not erase NVS on upload.
#ifndef SD104_MOUNTPOINT
#define SD104_MOUNTPOINT "/sd"
#endif
namespace Resilience {
static Preferences prefs;
static bool ready=false, latched=false;
static uint32_t sequence=0;
// All storage operations are serialized by the current storage owner.
// Shared internal-RAM scratch avoids nested 4KB buffers on its small stack.
static uint8_t ioScratch[4096];
static char lastSaved[208]={};
static uint8_t lastHeader[44];
static size_t lastBytes=0;
static uint32_t lastHash=0;
struct Entry { uint32_t seq; int64_t utc; char text[192]; uint32_t checksum; };
inline uint32_t fnv(const uint8_t *p,size_t n,uint32_t h=2166136261UL) {
  while(n--) h=(h^*p++)*16777619UL;
  return h;
}
inline void record(const char *text) {
  if(!ready)return;
  Entry e={};e.seq=++sequence;e.utc=time(nullptr);
  snprintf(e.text,sizeof(e.text),"%s",text);
  e.checksum=fnv((const uint8_t*)&e,offsetof(Entry,checksum));
  char key[12];snprintf(key,sizeof(key),"e%02u",unsigned(e.seq%32));
  if(prefs.putBytes(key,&e,sizeof(e))!=sizeof(e))Serial.println("JOURNAL_WRITE_FAILED");
}
inline void begin() {
  ready=prefs.begin("sd104",false);
  if(!ready){Serial.println("JOURNAL_OPEN_FAILED");latched=true;return;}
  latched=prefs.getBool("fault",false);
  for(unsigned i=0;i<32;i++) {
    Entry e={};char key[12];snprintf(key,sizeof(key),"e%02u",i);
    if(prefs.getBytesLength(key)==sizeof(e) && prefs.getBytes(key,&e,sizeof(e))==sizeof(e) &&
       e.checksum==fnv((const uint8_t*)&e,offsetof(Entry,checksum)) && e.seq>sequence) sequence=e.seq;
  }
}
inline String journal() {
  String out="XiaoSD journal (last 32 significant records)\n";
  uint32_t first=sequence>31?sequence-31:1;
  for(uint32_t n=first;n<=sequence && n;n++) {
    Entry e={};char key[12];snprintf(key,sizeof(key),"e%02u",unsigned(n%32));
    if(prefs.getBytesLength(key)!=sizeof(e) || prefs.getBytes(key,&e,sizeof(e))!=sizeof(e))continue;
    if(e.seq!=n || e.checksum!=fnv((const uint8_t*)&e,offsetof(Entry,checksum)))continue;
    out+=String(e.seq)+" utc="+String((long long)e.utc)+" "+String(e.text)+"\n";
  }
  return out;
}
inline void fault(const char *op,const char *path,uint32_t offset=0) {
  int err=errno;
  if(!latched) {
    latched=true;
    if(ready && prefs.putBool("fault",true)!=1)Serial.println("FAULT_LATCH_PERSIST_FAILED");
    char b[192];snprintf(b,sizeof(b),"FAULT op=%s errno=%d offset=%u file=%s",op,err,unsigned(offset),path);
    record(b);Serial.println(b);
  }
}
inline bool recover(bool verified=false) {
  // Explicit reset, or a successful exclusive write, remount and compare.
  if(!ready || prefs.putBool("fault",false)!=1)return false;
  latched=false;lastSaved[0]=0;record(verified?"SD_AUTO_PROBE_OK":"MANUAL_RECOVERY_REQUEST");return true;
}
inline bool writeAll(int fd,const uint8_t *p,size_t n,SDTrace::Stage stage=SDTrace::LOG_WRITE,uint32_t offset=0) {
  while(n){ssize_t k=SDTrace::op(stage,offset,[&](){return ::write(fd,p,n);},true,true);if(k<0 && errno==EINTR)continue;if(k<=0)return false;p+=k;n-=k;offset+=k;}return true;
}
inline bool verify(const char *path,const uint8_t *header,const uint8_t *audio,size_t bytes,uint32_t expected) {
  SDTrace::TotalScope total(SDTrace::VERIFY_TOTAL);
  int fd=SDTrace::op(SDTrace::OPEN,0,[&](){return ::open(path,O_RDONLY);});if(fd<0){fault("reopen",path);return false;}
  struct stat st={};bool ok=SDTrace::op(SDTrace::STAT,0,[&](){return fstat(fd,&st);})==0 && st.st_size==off_t(bytes+44);
  auto &block=ioScratch;size_t offset=0;uint32_t hash=2166136261UL;
  while(ok && offset<bytes+44) {
    size_t n=min(sizeof(block),bytes+44-offset);ssize_t got=SDTrace::op(SDTrace::VERIFY_READ,offset,[&](){return ::read(fd,block,n);},true,true);
    if(got<=0){ok=false;break;}
    for(ssize_t i=0;i<got;i++) {
      size_t pos=offset+i;uint8_t want=pos<44?header[pos]:audio[pos-44];
      if(block[i]!=want){ok=false;offset=pos;break;}
      if(pos>=44)hash=(hash^block[i])*16777619UL;
    }
    if(ok)offset+=got;
  }
  if(!ok || hash!=expected){fault("readback",path,offset);ok=false;}
  if(SDTrace::op(SDTrace::CLOSE,offset,[&](){return ::close(fd);})!=0){fault("read_close",path);ok=false;}
  return ok;
}
inline bool save(const char *relative,const uint8_t *header,const uint8_t *audio,size_t bytes,uint32_t expected) {
  if(latched)return false;
  SDTrace::ClipScope diagnostic(relative);
  char dest[208],tmp[216];snprintf(dest,sizeof(dest),"%s%s",SD104_MOUNTPOINT,relative);snprintf(tmp,sizeof(tmp),"%s.part",dest);
  struct stat st;if(SDTrace::op(SDTrace::STAT,0,[&](){return ::stat(dest,&st);})==0){errno=EEXIST;fault("collision",dest);return false;}
  int fd=SDTrace::op(SDTrace::OPEN,0,[&](){return ::open(tmp,O_WRONLY|O_CREAT|O_EXCL,0666);});
  if(fd<0){fault("create",tmp);return false;}
  // Stream header+PCM through an internal-RAM staging block. All full writes
  // start on 512-byte file boundaries; final short block is normal.
  auto &block=ioScratch;size_t offset=0;bool ok=true;
  while(ok && offset<bytes+44) {
    size_t n=min(sizeof(block),bytes+44-offset);
    size_t headerBytes=offset<44?min(n,size_t(44-offset)):0;
      if(headerBytes)memcpy(block,header+offset,headerBytes);
      if(n>headerBytes)memcpy(block+headerBytes,audio+offset+headerBytes-44,n-headerBytes);
    if(!writeAll(fd,block,n,SDTrace::WRITE,offset)){fault("write",tmp,offset);ok=false;break;}
    offset+=n;if((offset & 65535)==0 || offset==bytes+44)delay(1);
  }
  if(ok && SDTrace::op(SDTrace::SYNC,offset,[&](){return ::fsync(fd);})!=0){fault("fsync",tmp,offset);ok=false;}
  if(SDTrace::op(SDTrace::CLOSE,offset,[&](){return ::close(fd);})!=0){fault("close",tmp,offset);ok=false;}
  if(!ok)return false;
  if(fnv(audio,bytes)!=expected){fault("ram_changed",tmp);return false;}
  if(!verify(tmp,header,audio,bytes,expected))return false;
  if(SDTrace::op(SDTrace::RENAME,offset,[&](){return ::rename(tmp,dest);})!=0){fault("rename",tmp);return false;}
  // Caller must unmount/remount and verify the promoted name BEFORE declaring
  // SD success or reusing the audio buffer. Do not duplicate that read here.
  snprintf(lastSaved,sizeof(lastSaved),"%s",dest);memcpy(lastHeader,header,44);lastBytes=bytes;lastHash=expected;
  return true;
}

inline bool verifyAfterRemount(const uint8_t *audio=nullptr) {
  if(!lastSaved[0] || latched)return !latched;
  SDTrace::TotalScope total(SDTrace::REMOUNT_TOTAL);
  SDTrace::context(lastSaved);
  int fd=SDTrace::op(SDTrace::OPEN,0,[&](){return ::open(lastSaved,O_RDONLY);});if(fd<0){fault("remount_reopen",lastSaved);return false;}
  struct stat st={};bool ok=SDTrace::op(SDTrace::STAT,0,[&](){return fstat(fd,&st);})==0 && st.st_size==off_t(lastBytes+44);
  auto &block=ioScratch;size_t offset=0;uint32_t hash=2166136261UL;
  while(ok && offset<lastBytes+44) {
    ssize_t n=SDTrace::op(SDTrace::REMOUNT_READ,offset,[&](){return ::read(fd,block,min(sizeof(block),lastBytes+44-offset));},true,true);
    if(n<=0){ok=false;break;}
    for(ssize_t i=0;i<n;i++) {
      size_t pos=offset+i;
      if(pos<44){if(block[i]!=lastHeader[pos])ok=false;}
      else {if(audio && block[i]!=audio[pos-44])ok=false;hash=(hash^block[i])*16777619UL;}
    }
    offset+=n;
  }
  if(hash!=lastHash)ok=false;
  if(!ok)fault("remount_readback",lastSaved,offset);
  if(SDTrace::op(SDTrace::CLOSE,offset,[&](){return ::close(fd);})!=0){fault("remount_close",lastSaved);ok=false;}
  lastSaved[0]=0;return ok;
}

// Optional LAN receiver; bearer token over HTTP, for a trusted private LAN only.
// Bounded connection/transfer; called only by the current I/O owner.
inline const char *hostname() {
  static char name[32]={0};
  if(!name[0])snprintf(name,sizeof(name),"xiao-sd-%06llx",(unsigned long long)(ESP.getEfuseMac() & 0xffffffULL));
  return name;
}
inline bool connect(const char *ssid,const char *password) {
  WiFi.mode(WIFI_STA);WiFi.setHostname(hostname());WiFi.begin(ssid,password);uint32_t start=millis();
  while(WiFi.status()!=WL_CONNECTED && millis()-start<8000)delay(50);
  return WiFi.status()==WL_CONNECTED;
}
inline bool post(const char *url,const char *token,const char *name,const uint8_t *data,size_t n,uint32_t hash,bool captureValid=true,int64_t startUtcUs=0,uint32_t sampleRate=192000,int *responseCode=nullptr) {
  if(DayLink::stats.active)
    return DayLink::post(url,token,name,data,n,hash,captureValid,startUtcUs,sampleRate,responseCode);
  if(responseCode)*responseCode=-1;
  WiFiClient client;HTTPClient http;http.setConnectTimeout(2000);http.setTimeout(8000);
  if(!http.begin(client,url))return false;
  char h[12];snprintf(h,sizeof(h),"%08lx",(unsigned long)hash);
  http.addHeader("Authorization",String("Bearer ")+token);
  http.addHeader("X-Name",name);http.addHeader("X-FNV1a",h);
  http.addHeader("X-Capture-Valid",captureValid?"1":"0");
  http.addHeader("X-Start-UTC-Us",String((long long)startUtcUs));
  http.addHeader("X-Firmware","XiaoSD-1.0.17");
  http.addHeader("X-Sample-Rate",String(sampleRate));
  int code=http.POST(const_cast<uint8_t*>(data),n);
  if(responseCode)*responseCode=code;
  String ack=code==200?http.getString():"";http.end();ack.trim();
  return code==200 && ack==(String("OK ")+h+((strstr(url,"/clip")&&sampleRate==192000)?" 192000":""));
}
}
