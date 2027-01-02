#pragma once
// One consumer. The recorder core only posts an immutable snapshot and takes
// the freed buffer. There is exactly one SD, radio, score and journal owner.
namespace Writer {
using namespace EventUpload;
struct Item : Night::Rank {
  char wav[200]{};
  DayDelivery::Meta meta{};
  unsigned attempts=0;
};
static Item queue[32];
static size_t count=0;
static Recorder::Completed job{};
static bool ok=true;
static uint64_t nextJob=0,radioStart=0,radioUs=0,bytesAcked=0,radioIdleAt=0;
static unsigned spills=0,timeouts=0,retries=0,preempted=0,pauses=0,rollovers=0,saves=0;
static uint64_t nextProbe=0;
inline bool working(){return writing.load(std::memory_order_acquire);}
inline void off(){
  if(!radioStart)return;
  WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
  radioUs+=esp_timer_get_time()-radioStart;radioStart=radioIdleAt=0;
}
inline void stats(){
  uint64_t bytes=0,age=0,now=esp_timer_get_time();
  for(size_t i=0;i<count;i++){
    bytes+=queue[i].meta.bytes;
    if(now-queue[i].born>age)age=now-queue[i].born;
  }
  uint64_t elapsed=radioUs+(radioStart?now-radioStart:0);
  char line[320];
  snprintf(line,sizeof(line),"NIGHT_QUEUE pending=%u bytes=%llu oldest_s=%llu day_scan=%u retry=%u timeout=%u preempt=%u radio_ms=%llu Bps=%llu writes=%u pauses=%u rollover=%u",
    unsigned(count),(unsigned long long)bytes,(unsigned long long)(age/Night::SECOND),spills,retries,timeouts,preempted,
    (unsigned long long)(elapsed/1000),(unsigned long long)(elapsed?bytesAcked*1000000/elapsed:0),saves,pauses,rollovers);
  logLine("%s",line);
}
inline void eraseAt(size_t index){--count;if(index!=count)queue[index]=queue[count];}
inline bool join(){
  if(WiFi.status()==WL_CONNECTED)return true;
  if(!radioStart)radioStart=esp_timer_get_time();
  WiFi.mode(WIFI_STA);WiFi.setHostname(Resilience::hostname());
  DayLink::prepareStation();
  WiFi.begin(WIFI_SSID,WIFI_PASSWORD);WiFi.setScanMethod(WIFI_FAST_SCAN);
  uint32_t start=millis();
  while(!cancel.load() && WiFi.status()!=WL_CONNECTED && uint32_t(millis()-start)<12000)delay(30);
  return !cancel.load() && WiFi.status()==WL_CONNECTED;
}
inline void sendOne(int fresh){
  uint64_t now=esp_timer_get_time();
  if(!network || !sdMounted || storageFault || Resilience::latched || cancel.load() ||
     policy.captureHold || policy.mode==Mode::Morning || now<policy.resumeUs){off();return;}
  int i=Night::next(queue,count,now,Settings::scoreThreshold(),strict());
  if(i<0){if(now>=radioIdleAt)off();return;}
  auto &item=queue[i];
  auto &m=item.meta;
  auto *audio=reinterpret_cast<uint8_t*>(slot.pcm);
  char name[224];
  if(i!=fresh){
    DayDelivery::Meta disk,stored;
    char side[240];
    if(!DayDelivery::addSuffix(side,sizeof(side),item.wav,".upload") || !DayDelivery::readMeta(side,stored) ||
       stored.utc!=m.utc || stored.hash!=m.hash || stored.bytes!=m.bytes || stored.rate!=m.rate || !stored.valid ||
       !DayDelivery::loadWav(item.wav,audio,CLIP*RECORD_RATIO*sizeof(int16_t),disk) ||
       disk.rate!=m.rate || disk.bytes!=m.bytes || disk.hash!=m.hash){
      logLine("NIGHT_RECHECK_FAILED file=%s leave_for_scan=1",item.wav);
      ++spills;eraseAt(i);off();return;
    }
  }
  if(cancel.load() || !DayDelivery::makeName(name,sizeof(name),item.wav)){off();return;}
  bool live=i==fresh && item.attempts==0;
  if(item.attempts++)++retries;
  ++submitted;
  int code=DayTransport::LINK;
  bool ack=false,receipt=false;
  const auto started=esp_timer_get_time();
  if(join()){
    String url=String(BACKUP_BASE_URL)+"/clip";
    auto r=DayLink::request(url.c_str(),BACKUP_TOKEN,name,audio,m.bytes,m.hash,true,m.utc,m.rate,
                            true,DayLink::ms()+Night::budget(m.bytes),&cancel,live);
    code=r.code;ack=r.ok;
  }
  now=esp_timer_get_time();
  if(ack){
    ++delivered;bytesAcked+=m.bytes;policy.finish(true,now);
    receipt=DayDelivery::commitEventReceipt(item.wav,m);
    if(receipt)++marked;else ++spills;
    radioIdleAt=now+5*Night::SECOND;
  }else if(cancel.load()){++preempted;item.due=now+Night::SECOND;}
  else{
    ++failed;policy.finish(false,now);
    if(code==DayTransport::STALL || code==DayTransport::LIMIT)++timeouts;
    item.due=now+15*Night::SECOND;
  }
  logLine("V1_EVENT file=%s live=%d ack=%d http=%d receipt=%d elapsed_ms=%llu attempts=%u",
    item.wav,live,ack,code,receipt,(unsigned long long)((now-started)/1000),item.attempts);
  if(ack)eraseAt(i);
  if(REMOTE_DELIVERY_CONTROL && !cancel.load() && WiFi.status()==WL_CONNECTED &&
      (!lastPoll || now-lastPoll>=900*Night::SECOND)){
    lastPoll=now;pollPolicy();
    if(!Settings::current.revision && !cancel.load())apply(fetch(policy.mode));
  }
  if(!ack || !count || cancel.load() || policy.mode==Mode::Morning)off();
}
inline void enqueue(const char *path,const DayDelivery::Meta &m){
  if(!m.valid || m.utc<=0 || !DayDelivery::isEvent(path) || strncmp(path,"/night_",7))return;
  Item item;
  item.meta=m;item.born=esp_timer_get_time();
  snprintf(item.wav,sizeof(item.wav),"/sd%s",path);
  if(classifier)EventPriority::priority(slot.pcm,m.bytes/sizeof(int16_t),item.score);
  bool priority=item.high(Settings::scoreThreshold());
  if(std::isfinite(item.score)){++scored;if(priority)++flagged;}
  logLine("PULSE file=%s score=%.5f priority=%d revision=%u",path,double(item.score),priority,unsigned(Settings::current.revision));
  if(!network || policy.mode==Mode::Morning){++spills;return;}
  if(strict() && !priority){++deferred;++spills;return;}
  if(count==sizeof(queue)/sizeof(queue[0])){
    // A spill leaves the original and its .upload file for the daylight scan.
    ++spills;
    int low=-1;
    for(size_t i=0;i<count;i++)if(!queue[i].high(Settings::scoreThreshold()) &&
      item.born-queue[i].born<Night::AGE)low=int(i);
    if(!priority || low<0){sendOne(-1);return;}
    eraseAt(low);
  }
  int fresh=int(count);queue[count++]=item;
  sendOne(fresh);
}
// Recovery always uses a new, exclusive scratch name and a fresh session.
// A failed probe never clears the fault or overwrites an old recording.
inline void probe(){
  if(!Recorder::device.sd || FORCE_WIFI_ONLY || !Resilience::ready || sdMounted || logFile ||
      !Resilience::latched || uint64_t(esp_timer_get_time())<nextProbe)return;
  nextProbe=esp_timer_get_time()+300*Night::SECOND;
  off();
  char path[80];uint32_t id=esp_random(),check=0;
  snprintf(path,sizeof(path),"/sd/probe_%08lx.bin",(unsigned long)id);
  bool good=SD.begin(SD_CS,SPI,SD_SPI_HZ) && SD.cardType()!=CARD_NONE && enoughSpace();
  int fd=good?::open(path,O_WRONLY|O_CREAT|O_EXCL,0666):-1;
  bool created=fd>=0;
  good=created && ::write(fd,&id,sizeof(id))==sizeof(id) && ::fsync(fd)==0;
  if(fd>=0 && ::close(fd)!=0)good=false;
  SD.end();
  if(!good || !SD.begin(SD_CS,SPI,SD_SPI_HZ)){SD.end();return;}
  fd=::open(path,O_RDONLY);
  good=fd>=0 && ::read(fd,&check,sizeof(check))==sizeof(check) && id==check;
  if(fd>=0 && ::close(fd)!=0)good=false;
  good=good && ::unlink(path)==0;
  if(!good || !Resilience::recover(true)){SD.end();return;}
  sdMounted=true;
  char stamp[32],session[160];
  time_t now=time(nullptr);struct tm d;gmtime_r(&now,&d);
  strftime(stamp,sizeof(stamp),"%Y%m%dT%H%M%SZ",&d);
  snprintf(folder,sizeof(folder),"/%s_%s_%08lx",clockKnown?"night":"offline",clockKnown?stamp:"UNKNOWN",(unsigned long)esp_random());
  snprintf(session,sizeof(session),"%s/session.txt",folder);
  if(SD.exists(folder) || !SD.mkdir(folder) || !logFile.open(session)){
    Resilience::fault("recovery_folder",folder);SD.end();sdMounted=false;return;
  }
  wifiOnly=storageFault=false;deliveryWaitForCard=false;
  logLine("SESSION_RECOVERED version=1.0.19 clock_known=%d",clockKnown);
}
inline void perform(){
  if(!sdMounted && strncmp(folder,"/bench_",7))probe();
  if(job.audio){
    rotateNightLog();
    ok=persistClip(job);
    ++saves;
  }else sendOne(-1);
  if(!sdMounted || storageFault || Resilience::latched)off();
  nextJob=esp_timer_get_time()+Night::SECOND;
}
inline void launch(){
  cancel.store(false);
  writing.store(true,std::memory_order_release);
  xTaskNotifyGive(workerHandle);
}
inline void tick(){
  if(!workerHandle || working() || !ok || uint64_t(esp_timer_get_time())<nextJob)return;
  if(!count && !radioStart && (sdMounted || FORCE_WIFI_ONLY || uint64_t(esp_timer_get_time())<nextProbe))return;
  job={};launch();
}
inline void wait(bool urgent){
  if(!working())return;
  if(urgent)cancel.store(true);
  uint32_t start=millis();
  while(working()){
    if(uint32_t(millis()-start)>4000)cancel.store(true);
    delay(2);
  }
}
inline void finish(){
  wait(false);off();stats();count=0;
}
inline bool handoff(const char *kind,const char *reason){
  if(!workerHandle || working() || !ok)return false;
  job=snapshot(kind,reason,true);
  clip=slot.pcm;
  slot.pcm=job.audio;
  launch();return true;
}
} // namespace Writer
