// Exercise the unmodified WildlifeTime.cpp with deterministic peripherals.
// No receiver, hardware, system clock or actual Wi-Fi calls are used.
#include <cassert>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>

#ifdef _WIN32
struct timeval { long tv_sec; long tv_usec; };
#else
#include <sys/time.h>
#endif

using std::size_t;
constexpr uint32_t GOOD=1800000000UL;
constexpr uint32_t DAY=86400000UL;
static uint32_t nowMs=0;
static uint32_t hostUTC=0;
static unsigned stage=0;
static bool provisioned=true;
static bool uploadsBusy=false;
static unsigned calls=0;
static uint32_t lastUTC=0;
static void (*notice)(timeval*)=nullptr;
static bool ntp=false;

uint32_t millis(){return nowMs;}
struct String:std::string {
  using std::string::string;
  String substring(size_t from,size_t to)const{return String(substr(from,to-from).c_str());}
};
struct Console {
  std::string line;
  void println(const char* text){line=text;}
  template<typename... T>
  void printf(const char *fmt,T... args) {
    char s[600]={};
    int n=std::snprintf(s,sizeof s,fmt,args...);
    assert(n>0 && size_t(n)<sizeof s);
    line=s;
  }
} Serial;
namespace WildlifeJournal {
struct Writer {
  explicit operator bool() const {return true;}
  template<typename... T> void printf(const char*,T...){}
  void close(){}
};
}
struct Preferences {
  bool begin(const char*,bool){return true;}
  String getString(const char *key,const char*){
    return (provisioned && std::strcmp(key,"ssid")==0)?"test":"";
  }
  size_t putString(const char*,const String& s){return s.size();}
  void end(){}
  void remove(const char*){}
};
namespace mesh {
struct RTCClock {
  uint32_t utc=0;
  uint32_t getCurrentTime(){return utc;}
  void setCurrentTime(uint32_t t){utc=t;}
} rtc;
}
enum { WIFI_OFF, WIFI_STA, WL_CONNECTED };
struct Wireless {
  bool connected=false, powered=false;
  size_t starts=0, stops=0;
  void disconnect(bool){connected=false; ++stops;}
  void mode(int v){powered=(v==WIFI_STA);}
  void setSleep(bool){}
  void begin(const char*,const char*){assert(powered && !uploadsBusy);++starts;}
  int status(){return connected?WL_CONNECTED:0;}
} WiFi;

namespace WildlifeML {unsigned compareStage(){return stage;}}
namespace WildlifeUpload {
bool idleForCompare(){return !uploadsBusy;}
bool tick(const String&,const String&,uint32_t utc) {
  assert(utc && !WiFi.powered && !ntp);
  ++calls;
  lastUTC=utc;
  return uploadsBusy;
}
}
void esp_sntp_stop(){assert(ntp); ntp=false;}
void sntp_set_time_sync_notification_cb(void (*cb)(timeval*)){notice=cb;}
void configTime(int,int,const char*,const char*) {
  assert(WiFi.connected && WiFi.powered && notice && !ntp);
  ntp=true;
}
static time_t simulated_time(const time_t*) {return time_t(hostUTC);}
static void simulated_settime(const timeval *v, const void*) {hostUTC=uint32_t(v->tv_sec);}
#define time simulated_time
#define settimeofday simulated_settime
#include "WildlifeTime.cpp"
#undef time
#undef settimeofday

namespace wt=WildlifeTime;
void begin(uint32_t at=0, bool configured=true) {
  ntp=false; notice=nullptr; hostUTC=0; stage=0; provisioned=configured;
  nowMs=at; mesh::rtc.utc=0; uploadsBusy=false; calls=lastUTC=0;
  WiFi=Wireless{};
  wt::begin(mesh::rtc);
  assert(!wt::valid() && !wt::epochForUptime(nowMs));
}
void step(uint32_t dt) {nowMs+=dt; wt::tick(mesh::rtc);}
void status(const char *expected, unsigned due) {
  wt::printStatus();
  assert(Serial.line.find(expected)!=std::string::npos);
  assert(Serial.line.find(std::string("next_wifi_attempt_in_s=")+std::to_string(due)+"\n")!=std::string::npos);
}
void ready() {
  status("wifi=PENDING",3);
  step(2999); assert(WiFi.starts==0);
  status("wifi=PENDING",1);
  step(1); assert(WiFi.starts==1 && WiFi.powered);
  status("wifi=CONNECTING",0);
}
void connect() {
  WiFi.connected=true;
  step(11999);
  status("wifi=WAIT_NTP",0);
  assert(ntp);
}
void offline(bool association) {
  if(association)connect();
  step(11999);assert(WiFi.powered);
  step(1);assert(!WiFi.powered && !ntp);
}
void synchronise() {
  assert(notice && ntp);
  hostUTC=GOOD;
  notice(nullptr);
  step(1);
  assert(wt::valid() && mesh::rtc.utc==GOOD && !ntp && !WiFi.powered);
  assert(std::strcmp(wt::source(),"WIFI_NTP")==0 && lastUTC==GOOD);
  status("status=SYNCED source=WIFI_NTP",86400);
}

void backoff(uint32_t start) {
  begin(start);
  ready();
  const unsigned expected[]={15,30,60,120,180,180,180};
  for(unsigned i=0;i<sizeof(expected)/sizeof(expected[0]);++i){
    unsigned delay=expected[i];
    offline(i%2!=0);
    assert(Serial.line.find("wifi=OFF next_attempt_in_s="+std::to_string(delay)+"\n")!=std::string::npos);
    assert(!wt::valid() && calls==0 && WiFi.stops==i+1);
    status("wifi=OFF",delay);
    step(delay*1000-1);
    assert(WiFi.starts==i+1 && !WiFi.powered);
    status("wifi=OFF",1);
    step(1);
    assert(WiFi.starts==i+2 && WiFi.powered);
  }
  connect();
  synchronise();
  assert(calls==1);
}
void recovery() {
  // Boot at 2 s, two near-worst-case NTP failures, then NTP success.
  begin(2000);
  ready();
  offline(true);
  step(15000);
  uint32_t clipStart=nowMs;
  offline(true);
  step(30000);
  assert(nowMs==97998 && WiFi.starts==3);
  connect();
  step(11998);
  synchronise();
  assert(nowMs==121996 && nowMs-clipStart<300000);
  assert(wt::epochForUptime(clipStart)==GOOD-78);
  // Never take Wi-Fi away from the uploader when a daily refresh falls due.
  uploadsBusy=true;
  step(DAY);
  assert(WiFi.starts==3);
  status("wifi=OFF",0);
  uploadsBusy=false;
  step(0);
  assert(WiFi.starts==4);
  offline(false);
  assert(wt::valid());
  status("wifi=OFF",86400);
  step(DAY-1);assert(WiFi.starts==4);
  step(1);assert(WiFi.starts==5);
}
void remote() {
  begin();ready();offline(false);
  // Slow drift and an implausible value cannot create trusted UTC.
  mesh::rtc.utc=3;step(1000);assert(!wt::valid() && !calls);
  mesh::rtc.utc=GOOD;step(1000);
  assert(wt::valid() && hostUTC==GOOD && lastUTC==GOOD && calls==1);
  status("source=MESHCORE_REMOTE",86400);
  step(15000);assert(WiFi.starts==1);
  begin();ready();connect();
  mesh::rtc.utc=GOOD;step(1000);
  assert(wt::valid() && !calls && ntp);
  step(11000);
  status("source=MESHCORE_REMOTE",86400);
  step(1);assert(calls==1 && !ntp);
}
void boundaries() {
  begin(0,false);
  step(50000);assert(!WiFi.starts);status("wifi=NOT_CONFIGURED",0);
  wt::configureWiFi("test|");
  ready();connect();
  hostUTC=1;notice(nullptr);step(1);
  assert(!wt::valid() && !calls);
  step(11999);
  status("wifi=OFF",15);
  hostUTC=GOOD;notice(nullptr);step(1);
  assert(!wt::valid() && !calls && !WiFi.powered);
  stage=1;step(15000);stage=2;step(1);
  assert(WiFi.starts==1);
  stage=0;step(1);assert(WiFi.starts==2);
  wt::clearWiFi();step(DAY);
  assert(!WiFi.powered && WiFi.starts==2);
  wt::configureWiFi("test|");
  step(3000);offline(false);
  status("wifi=OFF",15);
}
int main(){
  backoff(0);
  backoff(UINT32_MAX-1000);
  backoff(UINT32_MAX-9500);
  backoff(UINT32_MAX-24500);
  begin(UINT32_MAX-22000);ready();connect();synchronise();
  step(DAY-1);assert(WiFi.starts==1);step(1);assert(WiFi.starts==2);
  recovery();remote();boundaries();
  std::puts("PASS  Clock retries, recovery, UTC, remote sync, uploader ownership, daily refresh, provisioning and timer wrap");
}
