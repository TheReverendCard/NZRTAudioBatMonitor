// SPDX-License-Identifier: GPL-3.0-only
// Included in SiteGateway.cpp under its existing lock. No radio or Wi-Fi calls.
namespace line {
using linestore::Station;
using linestore::Role;
using linestore::Result;
using linestore::Delivery;
using namespace r8;

// The redo switch lives in a separate NVS item. SPIFFS holds the checked
// records. Do not format or recreate missing media on boot. A bad readback
// freezes the store. Actual power-failure behaviour still needs bench tests.
#ifndef SITE_R8_FILE
#define SITE_R8_FILE "/spiffs/site-line8.bin"
#endif
constexpr char DraftFile[]=SITE_R8_FILE ".part";
struct Media {
  bool staging=false;
  const char *path() const { return staging ? DraftFile : SITE_R8_FILE; }
  FILE *f=nullptr;
  uint8_t marker=0;
  unsigned operations=0;
  bool opening=false;
  void closeFile() { if (f) fclose(f); f=nullptr; }
  bool openExisting(unsigned length) {
    closeFile();
    f=fopen(path(),"r+b");
    return f && !fseek(f,0,SEEK_END) && ftell(f)==long(length) &&
           loadItem("line8redo",marker)==GOOD && marker<=1;
  }
  bool read(unsigned offset,uint8_t *data,size_t len) {
    if (!(++operations%128)) delay(1);
    if (!f || fseek(f,long(offset),SEEK_SET) || fread(data,1,len,f)!=len) return false;
    if (!opening && offset<=16 && len>16-offset) data[16-offset]=marker;
    return true;
  }
  bool write(unsigned offset,const uint8_t *data,size_t len) {
    if (!f) return false;
    if (offset==16 && len==1) {
      if (!saveItem("line8redo",*data) || loadItem("line8redo",marker)!=GOOD) return false;
      return marker==*data;
    }
    if (fseek(f,long(offset),SEEK_SET) || fwrite(data,1,len,f)!=len || fflush(f)) return false;
    if (opening) return true;
    // Close before verification so verification crosses the file boundary.
    int rc=fclose(f); f=nullptr;
    if (rc) return false;
    f=fopen(path(),"r+b");
    return f!=nullptr;
  }
  bool room(unsigned length) const {
    const size_t total=SPIFFS.totalBytes(), used=SPIFFS.usedBytes();
    return used<=total && total-used>=length+total/4;
  }
  bool provision(unsigned length) {
    if (!staging || !room(length)) return false;
    // Exclusive create at the VFS layer, never truncate a prior file.
    int fd=::open(path(),O_RDWR|O_CREAT|O_EXCL,0600);
    if (fd<0) return false;
    uint8_t buf[512]; memset(buf,0xff,sizeof buf);
    unsigned count=0;
    while (count<length) {
      size_t n=length-count<sizeof buf?length-count:sizeof buf;
      if (::write(fd,buf,n)!=ssize_t(n)) break;
      count+=n;
      if (count%8192==0) delay(1);
    }
    return ::close(fd)==0 && count==length && saveItem("line8redo",marker) && openExisting(length);
  }
};
Media medium;
using Pool=linestore::Store<Media,MaxStations,Events,PerStation,Reserve>;
Pool pool(medium);
bool active=false, fault=false;
uint8_t prefix[MaxStations]={};
bool enabled[MaxStations]={}, held[MaxStations]={};
Tank *tanks[MaxStations]={};
Retry cooldown[MaxStations], network;
Policy policy={3600,0,0,"",""};
Battery battery;
uint32_t nextHealth=0,nextSample=0,nextBatch=0;
unsigned mv=0,tankCursor=0,refused=0;
bool gaugesFirst=false;
enum Kind { JOB_NONE, JOB_NOTICE, JOB_GAUGE, JOB_HEALTH };
struct Job {
  Kind kind=JOB_NONE;
  Delivery delivery={};
  tankgw::Report gauge={};
  uint32_t stamp=0,arrival=0;
};
Job work;
bool online() { return active && !fault && pool.mounted(); }
bool stopLine() {
  if (!fault) ++failures;
  fault=true;
  return false;
}
bool good(Result status) {
  if (status==Result::io) return stopLine();
  return status==Result::ok;
}
bool setHeld(unsigned i,bool state) {
  if (held[i]==state) return true;
  uint8_t bitmap[(MaxStations+7)/8]={};
  for (unsigned j=0;j<MaxStations;++j)
    if (j==i ? state:held[j]) bitmap[j/8]|=uint8_t(1u<<(j%8));
  if (!saveItem("line8held",bitmap)) return stopLine();
  held[i]=state;
  return true;
}
bool refresh(unsigned i) {
  Station st={};
  if (!good(pool.describe(i,st))) return false;
  prefix[i]=st.key[0]; enabled[i]=!st.paused;
  if (st.role==Role::tank && !tanks[i]) {
    tanks[i]=new(std::nothrow) Tank();
    if (!tanks[i]) return stopLine();
  }
  if (st.paused && tanks[i]) tanks[i]->pending=false;
  return true;
}
// "line8" is one atomic NVS blob. Only a Published marker ever admits
// messages. Bind pending work to the unchanged, drained r7 configuration.
constexpr uint32_t Building=0x38424c44u, Sealed=0x38534541u, Published=Pool::bytes;
struct Activation { uint32_t state, source; };
Activation stage={};
using Holds=uint8_t[(MaxStations+7)/8];
int presence(const char *path) {
  struct stat info={};
  if (!::stat(path,&info)) return 1;
  return errno==ENOENT ? 0 : -1;
}
bool pristine() {
  Activation a={};
  uint8_t redo=0;
  Holds bitmap={};
  Policy p={};
  return loadItem("line8",a)==MISSING && loadItem("line8redo",redo)==MISSING &&
         loadItem("line8held",bitmap)==MISSING && loadItem("line8cfg",p)==MISSING &&
         presence(SITE_R8_FILE)==0 && presence(DraftFile)==0;
}
bool checkpoint(uint32_t state,uint32_t source) {
  Activation a={state,source}, check={};
  if (!saveItem("line8",a) || loadItem("line8",check)!=GOOD ||
      check.state!=state || check.source!=source) return stopLine();
  stage=a;
  return true;
}
bool sourceRecord(TrialRecord &r,uint32_t &sum) {
  if (cfg.count) return false; // No role for legacy permanent keys.
  auto got=loadItem("trial7",r);
  if (trialMode) {
    if (got!=GOOD || r.mode!=trialMode || !validTrial(r) || !Pool::canImport(r.data) ||
        !siteSensorAllowed(r.data.owner)) return false;
  } else if (got!=MISSING) return false;
  sum=linestore::crc(reinterpret_cast<const uint8_t*>(&r),sizeof r,
                     linestore::crc(reinterpret_cast<const uint8_t*>(&cfg),sizeof cfg));
  return true;
}
bool resumable(uint32_t sum) {
  if (stage.source!=sum) return false;
  const int draft=presence(DraftFile), live=presence(SITE_R8_FILE);
  if (draft<0 || live<0) return false;
  if (stage.state==Building) return !live;
  return stage.state==Sealed && live+draft==1;
}
bool activate() {
  for (unsigned i=0;i<pool.registered();++i) if (!refresh(i)) return stopLine();
  active=true;
  stage={};
  nextHealth=nextSample=nextBatch=millis();
  return true;
}
bool restore() {
  Activation a={};
  ReadResult r=loadItem("line8",a);
  if (r==MISSING) return pristine() || stopLine();
  if (r!=GOOD) return stopLine();
  if (a.state!=Published) {
    stage=a;
    TrialRecord trial={};
    uint32_t sum=0;
    return (sourceRecord(trial,sum) && resumable(sum)) || stopLine();
  }
  Holds bitmap={};
  if (presence(DraftFile)!=0 || loadItem("line8held",bitmap)!=GOOD ||
      !medium.openExisting(Pool::bytes) || !pool.mount()) return stopLine();
  for (unsigned i=0;i<MaxStations;++i) held[i]=(bitmap[i/8]&(1u<<(i%8)))!=0;
  ReadResult settings=loadItem("line8cfg",policy);
  if (settings==BAD || !policy.valid()) return stopLine();
  return activate();
}
bool verifyImport(const TrialRecord &r) {
  Holds bitmap={};
  if (loadItem("line8held",bitmap)!=GOOD) return false;
  for (auto v:bitmap) if (v) return false;
  // Never replay a redo log while deciding whether a sealed file is genuine.
  if (!medium.openExisting(Pool::bytes) || medium.marker || !pool.mount()) return false;
  return trialMode ? pool.exactImport(r.data,trialMode==TrialPaused) :
                     (!pool.registered() && !pool.queued());
}
bool initialiseLine(bool retry) {
  if (active || fault || failures || !ready || retry!=bool(stage.state)) return false;
  TrialRecord r={};
  uint32_t sum=0;
  if (!sourceRecord(r,sum)) return false;
  nvs_stats_t stats={};
  if (nvs_get_stats(nullptr,&stats)!=ESP_OK || stats.free_entries<16) return false;
  if (!retry) {
    if (!pristine() || !medium.room(Pool::bytes)) return false;
    if (!checkpoint(Building,sum)) return false;
  } else {
    Activation a={};
    if (loadItem("line8",a)!=GOOD || a.state!=stage.state || a.source!=sum ||
        !resumable(sum)) return stopLine();
  }
  if (stage.state==Building) {
    // Only this unpublished scratch file can be replaced. A live file, an
    // ambiguous path or a different r7 source always blocks the operation.
    const int draft=presence(DraftFile);
    if (presence(SITE_R8_FILE)!=0 || draft<0 ||
        (draft && ::unlink(DraftFile)!=0)) return stopLine();
    medium.staging=true;
    medium.marker=0;
    Holds clear={};
    if (!saveItem("line8held",clear) || !medium.provision(Pool::bytes)) return stopLine();
    medium.opening=true;
    bool created=pool.create();
    medium.opening=false;
    if (!created || !medium.openExisting(Pool::bytes) || !pool.mount()) return stopLine();
    if (trialMode && (pool.enrol(r.data.owner,r.data.sensor,Role::acoustic,r.data)!=Result::ok ||
        (trialMode==TrialPaused && pool.pause(0,true)!=Result::ok))) return stopLine();
    if (!verifyImport(r) || !checkpoint(Sealed,sum)) return stopLine();
  }
  if (stage.state!=Sealed || !resumable(sum)) return stopLine();
  if (presence(DraftFile)==1) {
    if (!medium.staging) {
      medium.staging=true;
      if (!verifyImport(r)) return stopLine();
    }
    medium.closeFile();
    if (presence(SITE_R8_FILE)!=0 || ::rename(DraftFile,SITE_R8_FILE)) return stopLine();
  }
  medium.staging=false;
  if (presence(DraftFile)!=0 || !verifyImport(r) || !checkpoint(Published,sum)) return stopLine();
  return activate();
}
unsigned pending() {
  unsigned count=pool.queued();
  for (unsigned i=0;i<pool.registered();++i) if (tanks[i] && tanks[i]->fresh(millis())) ++count;
  return count;
}
unsigned blocked() {
  unsigned count=0;
  for (unsigned i=0;i<pool.registered();++i) if (held[i]) ++count;
  return count;
}
const char *name(Role role) {
  return role==Role::tank?"tank":role==Role::acoustic?"bat":"trap";
}
void describe(unsigned i,char *out,size_t n,const char *pre) {
  Station st={};
  if (!good(pool.describe(i,st))) return;
  snprintf(out,n,"%s %u %s %s %s q=%u high=%lu through=%lu hold=%u",pre,i,
      name(st.role),st.id,st.paused?"paused":"active",unsigned(st.count),
      (unsigned long)st.high,(unsigned long)st.through,unsigned(held[i]));
}
void command(char *s,char *out,size_t n,bool usb) {
  const char *pre=usb?"SITE OK":"RX";
  snprintf(out,n,"%s line refused",usb?"SITE ERR":"RX error");
  if (!strcmp(s,"line")) {
    snprintf(out,n,"%s line=%s stations=%u/%u events=%u/%u blocked=%u refused=%u init=2",pre,
      fault?"fault":active?"active":stage.state?"pending":"legacy",pool.registered(),MaxStations,pool.queued(),
      Events,blocked(),refused);
    return;
  }
  if (!ready || saved || fault || failures || uploading || provisioning || window.active ||
      change.phase!=ReceiverChange::IDLE) return;
  if (usb && (!strcmp(s,"line init") || !strcmp(s,"line retry-init"))) {
    if (initialiseLine(!strcmp(s,"line retry-init"))) snprintf(out,n,"SITE OK line active");
    return;
  }
  if (!online()) return;
  uint32_t index=0;
  if (!strncmp(s,"line show ",10) && number(s+10,index) && index<pool.registered()) {
    describe(index,out,n,pre);
    return;
  }
  if (!strncmp(s,"line add ",9)) {
    char *role=s+9, *id=strchr(role,' ');
    if (!id) return;
    *id++=0;
    char *hex=strchr(id,' ');
    if (!hex) return;
    *hex++=0;
    if (strlen(hex)!=64 || !sensorId(id) || !strcmp(id,policy.name)) return;
    if (strcmp(role,"trap") && strcmp(role,"bat") && strcmp(role,"tank")) return;
    Role type=!strcmp(role,"trap")?Role::trap:!strcmp(role,"bat")?Role::acoustic:Role::tank;
    Binding b={hex,id}; Peer peer={};
    if (!configure(&peer,&b,1) || !siteSensorAllowed(peer.key)) return;
    if (good(pool.enrol(peer.key,id,type)) && refresh(pool.registered()-1))
      describe(pool.registered()-1,out,n,pre);
    return;
  }
  bool pause=!strncmp(s,"line pause ",11), resume=!strncmp(s,"line resume ",12);
  if (pause || resume || !strncmp(s,"line retry ",11)) {
    char *idx=s+(resume?12:11), *id=strchr(idx,' ');
    if (!id) return;
    *id++=0;
    Station st={};
    if (!number(idx,index) || index>=pool.registered() ||
        !good(pool.describe(index,st)) || strcmp(id,st.id)) return;
    if ((pause || resume) && (!good(pool.pause(index,pause)) || !refresh(index))) return;
    if (!pause && !resume) { if (!setHeld(index,false)) return; cooldown[index].reset(); }
    describe(index,out,n,pre);
    return;
  }
  if (!strncmp(s,"line health ",12)) {
    // A single validated and persisted policy, with explicit disabled defaults.
    char *f[5]={s+12};
    for (unsigned i=1;i<5;++i) {
      char *p=strchr(f[i-1],' ');
      if (!p) return;
      *p++=0; f[i]=p;
    }
    Policy p={};
    uint32_t lo=0,crit=0;
    if (strlen(f[0])>24 || !*f[0] || strlen(f[4])>15 || !*f[4] ||
        !number(f[1],p.interval) || !number(f[2],lo) || !number(f[3],crit) ||
        lo>6000 || crit>6000) return;
    if (strcmp(f[0],"-")) strcpy(p.name,f[0]);
    if (strcmp(f[4],"-")) strcpy(p.ntp,f[4]);
    p.low=uint16_t(lo); p.critical=uint16_t(crit);
    if (!p.valid() || (!*p.name && lo)) return;
    for (unsigned i=0;i<pool.registered();++i) {
      Station st={};
      if (!good(pool.describe(i,st)) || !strcmp(st.id,p.name)) return;
    }
    if (!saveItem("line8cfg",p)) { stopLine(); return; }
    policy=p; battery=Battery(); nextHealth=nextSample=millis();
  } else if (strcmp(s,"line health")) return;
  snprintf(out,n,"%s health=%s interval=%lu low=%u critical=%u ntp=%s mv=%u power=%s",pre,
      *policy.name?policy.name:"off",(unsigned long)policy.interval,unsigned(policy.low),
      unsigned(policy.critical),*policy.ntp?policy.ntp:"default",mv,label(battery.state));
}
} // namespace line
