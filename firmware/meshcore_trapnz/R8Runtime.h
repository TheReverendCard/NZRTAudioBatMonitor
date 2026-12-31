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
struct Media {
  FILE *f=nullptr;
  uint8_t marker=0;
  unsigned operations=0;
  bool opening=false;
  void closeFile() { if (f) fclose(f); f=nullptr; }
  bool openExisting(unsigned length) {
    closeFile();
    f=fopen(SITE_R8_FILE,"r+b");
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
    f=fopen(SITE_R8_FILE,"r+b");
    return f!=nullptr;
  }
  bool provision(unsigned length) {
    const size_t total=SPIFFS.totalBytes(), used=SPIFFS.usedBytes();
    if (used>total || total-used<length+total/4) return false;
    // Exclusive create at the VFS layer, never truncate a prior file.
    int fd=::open(SITE_R8_FILE,O_RDWR|O_CREAT|O_EXCL,0600);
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
bool restore() {
  uint32_t tag=0;
  ReadResult r=loadItem("line8",tag);
  if (r==MISSING) {
    // Never fall back to old replay counters if line storage is present.
    struct stat info={};
    if (!::stat(SITE_R8_FILE,&info) || errno!=ENOENT) return stopLine();
    return true;
  }
  if (r!=GOOD || tag!=Pool::bytes || !medium.openExisting(Pool::bytes) || !pool.mount())
    return stopLine();
  uint8_t bitmap[(MaxStations+7)/8]={};
  if (loadItem("line8held",bitmap)==BAD) return stopLine();
  for (unsigned i=0;i<MaxStations;++i) held[i]=(bitmap[i/8]&(1u<<(i%8)))!=0;
  ReadResult settings=loadItem("line8cfg",policy);
  if (settings==BAD || !policy.valid()) return stopLine();
  for (unsigned i=0;i<pool.registered();++i) if (!refresh(i)) return stopLine();
  active=true;
  nextHealth=nextSample=nextBatch=millis();
  return true;
}
bool initialiseLine() {
  // R7 does not record a role for permanent keys. Refuse ambiguous imports.
  if (active || fault || cfg.count || failures || !ready) return false;
  TrialRecord r={};
  if (trialMode && (loadItem("trial7",r)!=GOOD || !validTrial(r) || r.data.count)) return false;
  const uint32_t pending=0, tag=Pool::bytes;
  if (!saveItem("line8",pending) || !medium.provision(tag)) return stopLine();
  medium.opening=true;
  bool created=pool.create();
  medium.opening=false;
  if (!created || !medium.openExisting(tag) || !pool.mount()) return stopLine();
  if (trialMode) {
    if (pool.enrol(r.data.owner,r.data.sensor,Role::acoustic,r.data)!=Result::ok ||
        (trialMode==TrialPaused && pool.pause(0,true)!=Result::ok) || !refresh(0)) return stopLine();
  }
  if (!saveItem("line8",tag)) return stopLine();
  active=true;
  nextHealth=nextSample=nextBatch=millis();
  return true;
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
    snprintf(out,n,"%s line=%s stations=%u/%u events=%u/%u blocked=%u refused=%u",pre,
      fault?"fault":active?"active":"legacy",pool.registered(),MaxStations,pool.queued(),
      Events,blocked(),refused);
    return;
  }
  if (!ready || saved || fault || failures || uploading || provisioning || window.active ||
      change.phase!=ReceiverChange::IDLE) return;
  if (!strcmp(s,"line init") && usb) {
    if (initialiseLine()) snprintf(out,n,"SITE OK line active");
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
