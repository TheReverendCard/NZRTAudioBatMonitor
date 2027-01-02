#pragma once
#include <Arduino.h>
#include <dirent.h>
#include "DeliveryPlan.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <errno.h>

// Closed-session delivery. All paths here are POSIX /sd paths. The caller
// owns the mounted card and the idle PSRAM clip buffer; no mic is running.
namespace DayDelivery {
struct Meta {uint32_t rate=0,bytes=0,hash=0; int valid=0; int64_t utc=0; float score=0,threshold=0;};
struct Totals {unsigned folders=0,done=0,acked=0,sent=0,failed=0,recovered=0,triggeredSent=0,routineSent=0;bool pending=false;const char *stop="scan_finished";};
static const char *DONE="XSD_DELIVERY_COMPLETE_V1\n";
static const char *ACTIVITY_ACK="XSD_ACTIVITY_ACK1\n";
inline bool fullWrite(int fd,const char *data,size_t n){while(n){ssize_t w=::write(fd,data,n);if(w<=0)return false;data+=w;n-=w;}return true;}
inline bool textRead(const char *path,char *buf,size_t cap){int fd=::open(path,O_RDONLY);if(fd<0)return false;size_t used=0;bool ok=true;while(used<cap-1){ssize_t n=::read(fd,buf+used,cap-1-used);if(n<0){ok=false;break;}if(!n)break;used+=n;}char extra;if(used==cap-1 && ::read(fd,&extra,1)!=0)ok=false;buf[used]=0;if(::close(fd)!=0)ok=false;return ok;}
// Atomic marker publication. A failed/interrupted marker write can only cause
// another idempotent upload, never an assumed ACK. No WAV is deleted.
inline bool atomicText(const char *path,const char *data){char tmp[256];if(snprintf(tmp,sizeof(tmp),"%s.tmp",path)>=int(sizeof(tmp)))return false;int fd=::open(tmp,O_WRONLY|O_CREAT|O_TRUNC,0666);if(fd<0)return false;bool ok=fullWrite(fd,data,strlen(data)) && ::fsync(fd)==0;if(::close(fd)!=0)ok=false;if(!ok)return false;if(::rename(tmp,path)==0)return true;/* FAT may refuse replacement. Only the marker, never WAV data, can be removed. */return ::unlink(path)==0 && ::rename(tmp,path)==0;}
inline bool exactText(const char *path,const char *expected){char b[180];return textRead(path,b,sizeof(b)) && !strcmp(b,expected);}
inline bool exists(const char *path){struct stat st;return ::stat(path,&st)==0;}
inline bool suffix(const char *s,const char *end){size_t n=strlen(s),m=strlen(end);return n>=m && !strcmp(s+n-m,end);}
inline bool isEvent(const char *p){const char *name=strrchr(p,'/');return !strncmp(name?name+1:p,"event_",6);}
inline bool makePath(char *out,size_t n,const char *dir,const char *name){int k=snprintf(out,n,"%s/%s",dir,name);return k>=0 && size_t(k)<n;}
inline bool addSuffix(char *out,size_t n,const char *path,const char *suffixText){int k=snprintf(out,n,"%s%s",path,suffixText);return k>=0 && size_t(k)<n;}
inline void formatMeta(char *out,size_t n,const Meta &m){snprintf(out,n,"XSD1 %u %u %08lx %d %lld %.3f %.3f\n",m.rate,m.bytes,(unsigned long)m.hash,m.valid,(long long)m.utc,double(m.score),double(m.threshold));}
inline bool readMeta(const char *path,Meta &m){char text[180],extra;unsigned r,b;unsigned long h;int v;long long utc;float score,threshold;if(!textRead(path,text,sizeof(text)))return false;if(sscanf(text,"XSD1 %u %u %lx %d %lld %f %f %c",&r,&b,&h,&v,&utc,&score,&threshold,&extra)!=7 || (r!=96000 && r!=192000) || !b || b%2 || (v!=0&&v!=1) || utc<=0)return false;m.rate=r;m.bytes=b;m.hash=uint32_t(h);m.valid=v;m.utc=utc;m.score=score;m.threshold=threshold;return true;}
inline bool writeMeta(const char *relative,const Meta &m){char path[220],text[180];int n=snprintf(path,sizeof(path),"/sd%s.upload",relative);if(n<0 || n>=int(sizeof(path)))return false;formatMeta(text,sizeof(text),m);return atomicText(path,text);}
inline uint32_t le32(const uint8_t *p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
inline uint16_t le16(const uint8_t *p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
// Latch even a short request during a scan.  Finish closing any open handles
// and let the owner unmount the card before servicing serial or USB audio.
struct Interrupt {
  bool (*requested)()=nullptr;
  bool latched=false;
  bool poll(){
    if(!latched && requested)latched=requested();
    return latched;
  }
};
inline bool fullRead(int fd,uint8_t *p,size_t n,Interrupt *stop=nullptr){
  while(n){
    if(stop && stop->poll())return false;
    ssize_t r=::read(fd,p,n);if(r<=0)return false;
    p+=r;n-=r;
  }
  return true;
}
// Filenames carry UTC even if the metadata sidecar was lost during reset.
// Convert manually rather than mktime (firmware TZ is NZ local time).
inline int64_t filenameUtc(const char *path){const char *name=strrchr(path,'/');name=name?name+1:path;const char *p=strchr(name,'_');if(!p)return 0;int y,m,d,H,M,S;char z;if(sscanf(p+1,"%4d%2d%2dT%2d%2d%2d%c",&y,&m,&d,&H,&M,&S,&z)!=7 || z!='Z'||y<2020||y>2100||m<1||m>12||d<1||d>31||H>23||M>59||S>59)return 0;const int mdays[]={31,28,31,30,31,30,31,31,30,31,30,31};auto leap=[](int a){return a%4==0&&(a%100!=0||a%400==0);};if(d>mdays[m-1]+(m==2&&leap(y)))return 0;int64_t days=0;for(int a=1970;a<y;a++)days+=365+leap(a);for(int a=1;a<m;a++)days+=mdays[a-1]+(a==2&&leap(y));days+=d-1;return (days*86400+H*3600+M*60+S)*1000000LL;}
inline bool loadWav(const char *path,uint8_t *pcm,size_t cap,Meta &m,Interrupt *stop=nullptr){
  if(stop && stop->poll())return false;
  int fd=::open(path,O_RDONLY);
  if(fd<0)return false;
  uint8_t h[44];struct stat st;
  bool ok=::fstat(fd,&st)==0 && fullRead(fd,h,44,stop);
  if(ok){
    m.rate=le32(h+24);m.bytes=le32(h+40);
    ok=!memcmp(h,"RIFF",4)&&!memcmp(h+8,"WAVEfmt ",8)&&!memcmp(h+36,"data",4)&&
       le32(h+16)==16&&le16(h+20)==1&&le16(h+22)==1&&le16(h+34)==16&&
       (m.rate==96000||m.rate==192000)&&le32(h+28)==m.rate*2&&le16(h+32)==2&&
       m.bytes&&!(m.bytes%2)&&m.bytes<=cap&&le32(h+4)==m.bytes+36&&st.st_size==off_t(m.bytes+44);
  }
  auto &block=Resilience::ioScratch;
  size_t offset=0;uint64_t longest=0;
  uint64_t began=esp_timer_get_time();
  while(ok&&offset<m.bytes){
    size_t n=min(sizeof(block),size_t(m.bytes-offset));
    uint64_t t=esp_timer_get_time();
    ok=fullRead(fd,block,n,stop);
    uint64_t us=esp_timer_get_time()-t;
    if(us>longest)longest=us;
    if(ok){memcpy(pcm+offset,block,n);offset+=n;if((offset&65535)==0)delay(1);}
  }
  if(::close(fd)!=0)ok=false;
  if(stop && stop->poll())return false;
  if(ok)m.hash=Resilience::fnv(pcm,m.bytes);
  Serial.printf("DAY_DELIVERY_READ bytes=%u total_us=%llu max_block_us=%llu success=%d\n",
                unsigned(offset),(unsigned long long)(esp_timer_get_time()-began),(unsigned long long)longest,ok);
  return ok;
}
inline void receiptText(char *b,size_t n,uint32_t bytes,uint32_t hash){snprintf(b,n,"XSD_ACK1 %u %08lx\n",bytes,(unsigned long)hash);}
// A valid durable receipt records the exact size/hash previously ACKed. Check
// the current WAV size as well. Corrupted or missing markers are retried.
inline bool hasReceipt(const char *wav,const char *ack){char b[140],expected[140],extra;unsigned bytes;unsigned long hash;struct stat st;if(!textRead(ack,b,sizeof(b))||sscanf(b,"XSD_ACK1 %u %lx %c",&bytes,&hash,&extra)!=2||!bytes||::stat(wav,&st)!=0||st.st_size!=off_t(bytes+44))return false;char side[240];Meta m;if(addSuffix(side,sizeof(side),wav,".upload")&&readMeta(side,m)&&(m.bytes!=bytes||m.hash!=uint32_t(hash)))return false;receiptText(expected,sizeof(expected),bytes,uint32_t(hash));return !strcmp(b,expected);}
// Only the recorder task may convert a verified HTTP ACK to a durable
// .acked marker. Require the same on-card identity even after rotation.
inline bool commitEventReceipt(const char *wav,const Meta &m) {
  char ack[240],side[240],receipt[140];
  Meta disk;
  struct stat st;
  if(!isEvent(wav) || (strncmp(wav,"/sd/night_",10) && strncmp(wav,"/sd/bench_",10)) ||
     !addSuffix(ack,sizeof(ack),wav,".acked") || !addSuffix(side,sizeof(side),wav,".upload") ||
     !readMeta(side,disk) || !m.valid || disk.valid!=m.valid || disk.utc!=m.utc ||
     disk.rate!=m.rate || disk.hash!=m.hash || disk.bytes!=m.bytes ||
     ::stat(wav,&st)!=0 || st.st_size!=off_t(m.bytes+44))return false;
  receiptText(receipt,sizeof(receipt),m.bytes,m.hash);
  return atomicText(ack,receipt) && hasReceipt(wav,ack);
}
inline bool makeName(char *out,size_t n,const char *wav){const char *rel=!strncmp(wav,"/sd/",4)?wav+4:wav;int k=snprintf(out,n,"%012llx_%s",(unsigned long long)ESP.getEfuseMac(),rel);if(k<0||size_t(k)>=n)return false;for(char *c=out;*c;c++)if(*c=='/')*c='_';return true;}
inline bool activity(const char *url,const char *token,const char *wav,const Meta &m,int *responseCode=nullptr){char name[220],body[420];if(!makeName(name,sizeof(name),wav)||strlen(name)+13>=sizeof(name))return false;int n=snprintf(body,sizeof(body),"ACTIVITY_V1 device_id=%012llx start_utc_us=%lld duration_s=%.6f score_rms=%.3f threshold_rms=%.3f capture_valid=%d storage=SD_VERIFIED kind=event file=%s\n",(unsigned long long)ESP.getEfuseMac(),(long long)m.utc,double(m.bytes)/(m.rate*2),double(m.score),double(m.threshold),m.valid,name);if(n<=0||n>=int(sizeof(body)))return false;strcat(name,".activity.txt");return Resilience::post(url,token,name,(const uint8_t*)body,n,Resilience::fnv((const uint8_t*)body,n),true,0,192000,responseCode);}
inline bool deliverActivity(const char *url,const char *token,const char *wav,const Meta &meta,bool bench,int *code){if(bench||!isEvent(wav)||!meta.valid)return true;char p[240];if(!addSuffix(p,sizeof(p),wav,".activity.acked"))return false;if(exactText(p,ACTIVITY_ACK))return true;return activity(url,token,wav,meta,code)&&atomicText(p,ACTIVITY_ACK);}
// Commit the folder only after a separate, read-only check. A timeout
// preserves the pending state, even in the middle of an old weekly audit.
inline bool reconcile(const char *dir,bool bench,time_t deadline, unsigned &verified, uint64_t &lastProgress,Interrupt *stop=nullptr) {
  unsigned checked=0;
  DIR *d=::opendir(dir);
  if(!d)return false;
  bool ok=true;
  for(;;){
    if((stop && stop->poll()) || time(nullptr)>=deadline){ok=false;break;}
    errno=0;
    struct dirent *f=::readdir(d);
    if(!f){if(errno)ok=false;break;}
    if(!suffix(f->d_name,".wav"))continue;
    char wav[220],ack[240],side[240],activityAck[240];
    if(!makePath(wav,sizeof(wav),dir,f->d_name)||!addSuffix(ack,sizeof(ack),wav,".acked")||
       !addSuffix(side,sizeof(side),wav,".upload")||
       !addSuffix(activityAck,sizeof(activityAck),wav,".activity.acked")||
       !hasReceipt(wav,ack)){ok=false;break;}
    if(stop && stop->poll()){ok=false;break;}
    Meta m;
    if(!bench && isEvent(wav) && readMeta(side,m) && m.valid && !exactText(activityAck,ACTIVITY_ACK)){
      ok=false;break;
    }
    ++checked;
    lastProgress=esp_timer_get_time();  // finite, forward validation of actual receipts
  }
  bool complete=::closedir(d)==0 && ok && time(nullptr)<deadline && !(stop && stop->poll());
  if(complete)verified+=checked;
  return complete;
}

inline bool sessionName(const char *s, bool bench) {
  return bench ? !strncmp(s,"bench_",6) : (!strncmp(s,"night_",6) || !strncmp(s,"startup_",8));
}
// Only one session index is in RAM at a time. Read failures, very long
// names or insufficient memory leave work for the normal verified pass.
template<typename Expired>
inline bool listNames(const char *dir, bool root, bool events, DeliveryPlan::Names &names, Expired expired) {
  DIR *d=::opendir(dir);
  if(!d)return false;
  bool ok=true;
  for(;;) {
    if(expired()){ok=false;break;}
    errno=0;
    struct dirent *f=::readdir(d);
    if(!f){if(errno)ok=false;break;}
    const char *s=f->d_name;
    if(root ? !sessionName(s,false) :
       (isEvent(s)!=events || (!suffix(s,".wav") && !suffix(s,".wav.acked"))))continue;
    if(!names.add(s)){ok=false;break;}
  }
  if(::closedir(d)!=0)ok=false;
  if(ok)names.sort(root);
  return ok;
}

inline bool scan(const char *clipUrl,const char *journalUrl,const char *token,uint8_t *pcm,size_t cap,
                 time_t deadline,uint32_t idleSeconds,bool bench,bool audit,Totals &t,void (*progress)()=nullptr,
                 bool (*interrupted)()=nullptr){
  uint64_t lastProgress=esp_timer_get_time();
  bool abort=false;
  Interrupt request{interrupted};
  auto usbRequested=[&](){
    if(!request.poll())return false;
    t.stop="usb_requested";t.pending=true;abort=true;
    return true;
  };
  if(usbRequested())return false;
  auto expired=[&](){
    if(usbRequested())return true;
    if(!abort && progress && time(nullptr)<deadline){
      progress();
      if(usbRequested())return true;
    }
    if(time(nullptr)>=deadline){t.stop="cutoff";abort=true;}
    else if(!abort && idleSeconds && uint64_t(esp_timer_get_time())-lastProgress>=uint64_t(idleSeconds)*1000000ULL){
      t.stop="no_progress";abort=true;
    }
    if(abort)t.pending=true;
    return abort;
  };
  auto verified=[&](const char *dir){
    bool ok=reconcile(dir,bench,deadline,t.acked,lastProgress,&request);
    // A cancelled recheck must not invalidate an existing completion marker.
    return !usbRequested() && ok;
  };
  DeliveryPlan::Outage outage;
  auto observe=[&](int code){
    if(usbRequested())return;
    if(WiFi.status()!=WL_CONNECTED){t.stop="wifi_disconnected";abort=true;}
    else if(outage.observe(code)){t.stop="receiver_unavailable";abort=true;}
    if(abort)t.pending=true;
  };
  auto notify=[&](const char *wav,const Meta &meta){
    if(usbRequested())return false;
    int code=1; // unchanged if there was no HTTP operation
    bool ok=deliverActivity(journalUrl,token,wav,meta,bench,&code);
    if(code!=1)observe(code);
    return ok;
  };
  auto deliver=[&](const char *dir,const char *leaf)->bool {
    char wav[220],ack[240],side[240];
    if(!makePath(wav,sizeof(wav),dir,leaf) || !addSuffix(ack,sizeof(ack),wav,".acked") ||
       !addSuffix(side,sizeof(side),wav,".upload"))return false;
    if(hasReceipt(wav,ack)){
      Meta saved;
      if(!readMeta(side,saved))return true;
      if(expired())return false;
      return notify(wav,saved);
    }
    Meta disk,meta;
    if(!loadWav(wav,pcm,cap,disk,&request)){
      if(!usbRequested())Serial.printf("DAY_DELIVERY WAV_ERROR %s\n",wav);
      return false;
    }
    if(readMeta(side,meta)){
      if(meta.rate!=disk.rate||meta.bytes!=disk.bytes||meta.hash!=disk.hash){
        Serial.printf("DAY_DELIVERY HASH_MISMATCH %s\n",wav);return false;
      }
    }else{
      meta=disk;meta.utc=filenameUtc(wav);meta.valid=0;t.recovered++;
      if(!meta.utc)return false;
      Serial.printf("DAY_DELIVERY RECOVERED_ORPHAN %s\n",wav);
    }
    char nameOut[220];
    if(!makeName(nameOut,sizeof(nameOut),wav)||expired())return false;
    int code=-1;
    bool received=Resilience::post(clipUrl,token,nameOut,pcm,meta.bytes,meta.hash,!bench&&meta.valid,meta.utc,meta.rate,&code);
    observe(code);
    if(!received){
      if(!usbRequested())Serial.printf("DAY_DELIVERY NO_ACK %s\n",wav);
      return false;
    }
    char receipt[140];receiptText(receipt,sizeof(receipt),meta.bytes,meta.hash);
    if(!atomicText(ack,receipt)){Serial.printf("DAY_DELIVERY ACK_MARKER_FAIL %s\n",wav);return false;}
    t.sent++;
    if(isEvent(wav))t.triggeredSent++;else t.routineSent++;
    lastProgress=esp_timer_get_time();
    Serial.printf("DAY_DELIVERY ACK %s bytes=%u\n",wav,meta.bytes);
    // Keep a positive receipt even when the host requested the device during the POST.
    if(usbRequested() || (!bench && isEvent(wav) && meta.valid && expired()))return false;
    if(!notify(wav,meta)){
      if(!usbRequested())Serial.printf("DAY_DELIVERY ACTIVITY_NO_ACK %s\n",wav);
      return false;
    }
    delay(1);
    return true;
  };

  // Avoid re-submitting the same failed POST in the repair pass. If this
  // small list fills, leave repairs for a later scan. Other fast uploads continue.
  DeliveryPlan::Names failedFolders,failedLeaves;
  bool deferRepairs=false;
  // First give every session a chance to send unreceipted files. A marker
  // name defers work only until the content check below. Never publish DONE here.
  if(!bench){
    DeliveryPlan::Names folders;
    if(listNames("/sd",true,false,folders,expired)){
      for(unsigned phase=0;phase<2 && !abort;phase++){
        for(size_t i=0;i<folders.count && !expired();i++){
          char dir[180],marker[220];
          if(!makePath(dir,sizeof(dir),"/sd",folders.items[i].value) ||
             !addSuffix(marker,sizeof(marker),dir,"/.delivery_complete_v1") || exactText(marker,DONE))continue;
          DeliveryPlan::Names files;
          if(!listNames(dir,false,phase==0,files,expired)){
            if(!abort)Serial.printf("DAY_DELIVERY INDEX_FALLBACK %s\n",dir);
            continue;
          }
          for(size_t j=0;j<files.count && !expired();j++){
            const char *leaf=files.items[j].value;
            if(!suffix(leaf,".wav") || files.receiptHint(leaf))continue;
            if(!deliver(dir,leaf)){
              if(!abort || !strcmp(t.stop,"wifi_disconnected") || !strcmp(t.stop,"receiver_unavailable"))t.failed++;
              t.pending=true;
              if(!deferRepairs && (failedFolders.count>=32 || !failedFolders.add(folders.items[i].value) ||
                                   !failedLeaves.add(leaf)))deferRepairs=true;
            }
          }
        }
      }
    }else if(!abort)Serial.println("DAY_DELIVERY INDEX_FALLBACK root");
    if(expired()||deferRepairs)return false;
    // Do not repeat unsuccessful POSTs immediately. Allow later folders to
    // complete and repair malformed markers even if one clip stays bad.
  }

  // This independent pass is authoritative. The quick pass never certifies
  // a receipt. Completed folders retain the cold-boot/weekly audit policy.
  DIR *root=::opendir("/sd");
  if(!root){t.failed++;t.pending=true;return false;}
  while(!expired()){
    errno=0;
    struct dirent *entry=::readdir(root);
    if(!entry){if(errno){t.failed++;t.pending=true;}break;}
    if(!sessionName(entry->d_name,bench))continue;
    char dir[180],marker[220];
    if(!makePath(dir,sizeof(dir),"/sd",entry->d_name)||
       !addSuffix(marker,sizeof(marker),dir,"/.delivery_complete_v1")){t.failed++;t.pending=true;continue;}
    struct stat st;
    if(::stat(dir,&st)!=0||!S_ISDIR(st.st_mode)){t.failed++;t.pending=true;continue;}
    t.folders++;
    const bool done=exactText(marker,DONE);
    if(done&&!audit){t.done++;continue;}
    if(verified(dir)){
      if(done||atomicText(marker,DONE))t.done++;
      else {t.failed++;t.pending=true;}
      continue;
    }
    if(expired())break;
    if(done && ::unlink(marker)!=0){t.failed++;t.pending=true;continue;}
    DIR *session=::opendir(dir);
    if(!session){t.failed++;t.pending=true;continue;}
    bool clean=true;
    while(!expired()){
      errno=0;
      struct dirent *f=::readdir(session);
      if(!f){if(errno){clean=false;t.failed++;}break;}
      if(!suffix(f->d_name,".wav"))continue;
      bool retryLater=false;
      for(size_t i=0;i<failedLeaves.count;i++){
        if(!strcmp(failedFolders.items[i].value,dir+4) && !strcmp(failedLeaves.items[i].value,f->d_name)){
          retryLater=true;break;
        }
      }
      if(retryLater){clean=false;continue;}
      if(!deliver(dir,f->d_name)){clean=false;if(!abort || !strcmp(t.stop,"wifi_disconnected") || !strcmp(t.stop,"receiver_unavailable"))t.failed++;}
    }
    if(::closedir(session)!=0){clean=false;t.failed++;}
    if(clean && !expired() && verified(dir)){
      if(atomicText(marker,DONE))t.done++;else{t.failed++;t.pending=true;}
    }else t.pending=true;
  }
  if(::closedir(root)!=0){t.failed++;t.pending=true;}
  return !t.pending && !t.failed;
}
}
