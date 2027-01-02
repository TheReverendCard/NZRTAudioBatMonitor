"""Run the sketch's actual daylight retry loop on a simulated card and radio.

No Arduino, network, real time, serial port or private configuration is used.
test_day.py exercises the scan itself, test_transport.py the socket exchange.
Here scripted scan results and link transitions test the code around both.
"""
import os
from pathlib import Path
import subprocess
import tempfile


SKETCH = Path(__file__).resolve().parent / "xiao_bat_overnight"


def between(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first)]


def source():
    ino = (SKETCH / "xiao_bat_overnight.ino").read_text(encoding="utf-8-sig")
    link = (SKETCH / "DayLink.h").read_text(encoding="utf-8-sig")
    day = (SKETCH / "DayDelivery.h").read_text(encoding="utf-8-sig")
    return "\n".join((
        MOCKS,
        # Reuse station preparation, AP tag and checkpoint policy on fake hardware.
        between(link, "inline void prepareStation()", "inline uint64_t ms()"),
        between(link, "struct Report {", "inline void begin("),
        CLOCK,
        between(link, "inline bool interrupted()", "inline bool retryable()"),
        "} // DayLink\nnamespace DayDelivery {",
        between(day, "struct Totals {", "static const char *DONE"),
        SCAN,
        "#define time simulatedTime",
        between(ino, "bool canScheduleDayDelivery(){", "void maybeSleepDaytime("),
        between(ino, "void deliveryCheckpoint(const char *phase){", "void deliveryTest(){"),
        "#undef time",
        TESTS,
    ))


MOCKS = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
using std::string;
using String = std::string;
using std::vector;
constexpr int MALLOC_CAP_SPIRAM=1, MALLOC_CAP_8BIT=2;
void *heap_caps_realloc(void *p,size_t n,int){return realloc(p,n);}
#include "DeliveryPlan.h"
#include "SleepPolicy.h"

constexpr time_t epoch=14*86400;
uint64_t tick;
uint32_t millis(){return uint32_t(tick);}
time_t simulatedTime(void*){return epoch+time_t(tick/1000);}
void delay(uint32_t ms){tick+=ms; assert(tick<3600000);}
constexpr int WIFI_OFF=0,WIFI_STA=1,WL_CONNECTED=3,WIFI_FAST_SCAN=4;
constexpr int WIFI_ALL_CHANNEL_SCAN=5,WIFI_CONNECT_AP_BY_SIGNAL=6;
constexpr int SD_CS=1,SPI=2,SD_SPI_HZ=20000000,CLIP=8,RECORD_RATIO=2;
constexpr bool FORCE_WIFI_ONLY=false, ENABLE_DAY_BULK=true;
constexpr int PRE_NIGHT_WAKE_SECONDS=300,DELIVERY_DRAIN_SECONDS=45;
time_t deliveryNextEpoch=0;
uint8_t deliveryNoProgress=0;
bool deliveryWaitForCard=false, configured=true;
constexpr uint32_t DAY_DELIVERY_IDLE_SECONDS=1800;
constexpr auto BACKUP_BASE_URL="http://receiver.invalid";
constexpr auto WIFI_SSID="fake", WIFI_PASSWORD="fake", BACKUP_TOKEN="fake";
bool sdMounted=false, micRunning=false, logFile=false, clockKnown=true;
unsigned deliveryLastSent;
int32_t deliveryAuditWeek;
int16_t pcm[CLIP*RECORD_RATIO];
auto *clip=pcm;
bool requestActiveCpu(){return true;}
bool backupConfigured(){return configured;}
int commands=0;
namespace V1USB {
  bool host=false, audio=false;
  uint64_t openAt=UINT64_MAX;
  bool mounted(){return host;}
  bool active(){return audio || tick>=openAt;}
}
struct {int available(){return commands;} void println(const char*){} operator bool()const{return false;}
    template<class... A> void printf(A...){} } Serial;
struct Card {
    int starts=0, ends=0, fail=0;
    bool begin(int,int,int){assert(!sdMounted); return ++starts>fail;}
    void end(){++ends;}
} SD;
struct Radio {
    bool online=false, sleep=true, automatic=true;
    int modeId=WIFI_OFF, method=WIFI_FAST_SCAN, sort=0;
    unsigned joins=0, disconnects=0, missed=0;
    int status()const{return online?WL_CONNECTED:0;}
    int getMode()const{return modeId;}
    void mode(int m){modeId=m;}
    void setHostname(const char*){}
    void setAutoReconnect(bool b){automatic=b;}
    void setScanMethod(int m){method=m;}
    void setSortMethod(int m){sort=m;}
    void begin(const char*,const char*){
        assert(modeId==WIFI_STA && sdMounted && !online && joins<2);
        assert(!automatic && method==WIFI_ALL_CHANNEL_SCAN && sort==WIFI_CONNECT_AP_BY_SIGNAL);
        online=++joins>missed;
    }
    bool getSleep()const{return sleep;}
    void setSleep(bool state){sleep=state;}
    void disconnect(bool off,bool erase){
        assert(off && !erase && disconnects<2);
        online=false;
        ++disconnects;
    }
    int channel()const{return joins==2?11:6;}
    int RSSI()const{return -70;}
    bool BSSID(uint8_t *b)const{
        memset(b,0,6); b[5]=uint8_t(channel()); return online;
    }
} WiFi;
vector<string> notes, posted;
namespace EventUpload { bool busy(){return false;} void checkConnected(){} }
namespace Resilience {
    bool latched=false;
    const char *hostname(){return "fake";}
    void record(const char *msg){notes.emplace_back(msg, std::min(strlen(msg),size_t(191)));}
}
bool postJournalConnected(){
    assert(WiFi.online && !notes.empty());
    posted.push_back(notes.back());
    return true;
}
namespace DayLink {
    std::atomic<int> disconnectReason{0};
    uint64_t ms(){return tick;}
'''

CLOCK = r'''
void begin(time_t deadline){
    stats=Report{};
    stats.active=true;
    stats.start=stats.lastReport=ms();
    stats.end=uint64_t(deadline-epoch)*1000;
}
'''

SCAN = r'''
struct Step {
    const char *stop;
    unsigned events=0, routine=0, recovered=0, elapsed=1000;
    bool pending=false;
};
vector<Step> plan;
size_t scans=0;
bool scan(const char *url,const char *journal,const char *token,uint8_t *buffer,
          size_t cap,time_t deadline,uint32_t idle,bool bench,bool audit,Totals &t,
          void (*progress)(),bool (*interrupted)()){
    assert(string(url)==string(BACKUP_BASE_URL)+"/clip");
    assert(string(journal)==string(BACKUP_BASE_URL)+"/journal" && !strcmp(token,BACKUP_TOKEN));
    assert(buffer==reinterpret_cast<uint8_t*>(pcm) && cap==sizeof(pcm));
    assert(deadline>simulatedTime(nullptr) && idle==(bench?0:DAY_DELIVERY_IDLE_SECONDS));
    assert(sdMounted && WiFi.online && !WiFi.sleep && DayLink::stats.active && audit);
    assert(scans<plan.size() && !t.sent && !t.pending && !t.failed);
    const auto &s=plan[scans++];
    t.folders=4;
    t.stop=s.stop;
    assert((interrupted==nullptr)==bench);
    if(!strcmp(s.stop,"usb_requested")){
        commands=1;
        assert(interrupted && interrupted());
        commands=0;
        assert(interrupted()); // even a short request stays latched for this pass
        t.pending=true;
        return false;
    }
    t.triggeredSent=s.events;
    t.routineSent=s.routine;
    t.sent=s.events+s.routine;
    t.recovered=s.recovered;
    t.pending=s.pending || strcmp(s.stop,"scan_finished");
    t.done=t.pending?0:4;
    auto &v=DayLink::stats;
    v.wav+=t.sent; v.bytes+=t.sent*1000;
    delay(s.elapsed);
    assert(progress);
    progress();
    if(!strcmp(s.stop,"wifi_disconnected") || !strcmp(s.stop,"receiver_unavailable")){
        t.failed=1; v.errors++; v.error=-7; v.failedBytes=333;
        if(!strcmp(s.stop,"wifi_disconnected")){
            WiFi.online=false;
            DayLink::disconnectReason.store(201);
        }
    }
    return !t.pending;
}
} // DayDelivery
'''

TESTS = r'''
using DayDelivery::scans;
void reset(vector<DayDelivery::Step> steps={}){
    DayDelivery::plan=steps; scans=0; tick=0;
    commands=0; V1USB::host=V1USB::audio=false;V1USB::openAt=UINT64_MAX;
    dayPausedForUSB=false;usbGrace=true;lastUSBActivity=0;
    SD=Card{}; WiFi=Radio{}; notes.clear(); posted.clear();
    DayLink::stats={}; DayLink::disconnectReason.store(0);
    deliveryLastSent=99; deliveryAuditWeek=-1;
    micRunning=false; sdMounted=false;
    deliveryWaitForCard=false; deliveryNextEpoch=0; deliveryNoProgress=0; configured=true;
}
bool has(const string &s,const string &part){return s.find(part)!=string::npos;}
unsigned count(const string &prefix){
    return unsigned(std::count_if(notes.begin(),notes.end(),
        [&](const string &s){return s.rfind(prefix,0)==0;}));
}
void closed(bool ok,unsigned sent,unsigned attempts,bool bench=false){
    assert(!sdMounted && SD.starts==1 && SD.ends==1);
    assert(!DayLink::stats.active && !WiFi.online && WiFi.modeId==WIFI_OFF);
    assert(WiFi.method==WIFI_FAST_SCAN && WiFi.disconnects==attempts);
    assert(deliveryLastSent==sent && deliveryAuditWeek==(ok && !bench?2:-1));
    assert(scans==DayDelivery::plan.size());
    assert(count("DAY_LINK ")==attempts && count("DAY_REJOIN_PENDING ")==attempts-1);
    assert(count("DAY_RESULT ")==1 && count("DAY_DELIVERY_DONE ")==1);
    const string &last=notes.back();
    assert(has(last,ok?" complete=1 ":" complete=0 "));
    assert(has(last,ok?" pending=0 ":" pending=1 "));
    assert(has(last," sent="+std::to_string(sent)+" "));
}
int main(){
    // Abort in the middle of delivery. The single allowed rejoin keeps the
    // card mounted and preserves counts, link errors and prior progress.
    reset({{"wifi_disconnected",64,0,1},{"scan_finished",2,1,2}});
    assert(runDayDelivery(false,epoch+900));
    closed(true,67,2);
    assert(WiFi.joins==2 && WiFi.sleep && tick==2400);
    assert(posted.size()==4 && has(posted[0],"DAY_START ap=") && has(posted[0]," ps=0 "));
    assert(has(posted[1],"DAY_PROGRESS ") && has(posted[1]," wav_ack=64 "));
    assert(has(posted[2],"DAY_REJOIN ") && has(posted[2]," wav_ack=64 "));
    assert(has(posted[2]," ch=11 ") && has(posted[2]," err=1 code=-7 sent_bytes=333 "));
    assert(posted[3]==notes.back() && has(posted[3],"recovered=3 event=66 routine=1"));
    assert(count("DAY_REJOIN_PENDING stop=wifi_disconnected sent=64 ")==1);
    assert(count("DAY_LINK bench=0 try=2 reuse=0 ")==1);
    assert(has(notes[notes.size()-2],"link_errors=1 code=-7 "));
    puts("PASS interrupted scan, one rejoin, one mount, cumulative counts and journal checkpoints");

    reset({{"wifi_disconnected",2},{"wifi_disconnected",1}});
    assert(!runDayDelivery(false,epoch+900));
    closed(false,3,2);
    assert(WiFi.joins==2 && posted.size()==2 && WiFi.sleep);
    assert(has(notes.back(),"stop=wifi_disconnected failures=1 pending=1"));
    assert(has(notes[notes.size()-2],"link_errors=2 ") && has(notes[notes.size()-2]," reason=201 "));

    reset({{"receiver_unavailable",1},{"scan_finished",1}});
    WiFi.online=true; WiFi.sleep=false;
    assert(runDayDelivery(false,epoch+900));
    closed(true,2,2);
    assert(count("DAY_LINK bench=0 try=1 reuse=1 ")==1 && WiFi.joins==1 && !WiFi.sleep);
    assert(count("DAY_REJOIN_PENDING stop=receiver_unavailable ")==1);
    puts("PASS repeated disconnect defers, receiver outage on a reused link and sleep restoration");

    reset(); WiFi.missed=2;
    assert(!runDayDelivery(false,epoch+900));
    closed(false,0,2);
    assert(tick==40400 && WiFi.joins==2 && posted.empty());
    assert(has(notes.back(),"stop=wifi_connect_failed"));
    reset({{"scan_finished",1}}); WiFi.missed=1;
    assert(runDayDelivery(false,epoch+900));
    closed(true,1,2);
    assert(tick==21400 && posted.size()==2 && has(posted.front(),"DAY_REJOIN "));

    reset(); WiFi.missed=2;
    assert(!runDayDelivery(false,epoch+2));
    closed(false,0,1);
    assert(tick==2000 && WiFi.joins==1);
    reset({{"wifi_disconnected",1}});
    assert(!runDayDelivery(false,epoch+26)); // exactly 25 s left, no rejoin
    closed(false,1,1);
    assert(tick==1000 && WiFi.joins==1);
    reset({{"no_progress"}});
    assert(!runDayDelivery(false,epoch+900));
    closed(false,0,1);
    puts("PASS bounded association waits, failed startup recovery, deadline and idle stop");

    reset({{"scan_finished",1,0,0,300000,true},{"scan_finished",0,1}});
    assert(runDayDelivery(false,epoch+900));
    closed(true,2,1);
    assert(count("DAY_PROGRESS ")==1 && WiFi.joins==1 && scans==2);
    reset({{"scan_finished",0,0,0,1000,true}});
    assert(!runDayDelivery(false,epoch+900));
    closed(false,0,1);
    reset({{"scan_finished",1,0,0,1000,true}});
    assert(!runDayDelivery(true,epoch+300));
    closed(false,1,1,true);
    reset(); micRunning=true;
    assert(!runDayDelivery(false,epoch+900) && !SD.starts && !WiFi.joins);
    reset();
    assert(!runDayDelivery(false,epoch) && !SD.starts && !WiFi.joins);
    reset(); SD.fail=2;
    assert(!runDayDelivery(false,epoch+900) && SD.starts==2 && SD.ends==2);
    assert(!WiFi.joins && !sdMounted && count("DAY_DELIVERY_MOUNT_FAILED ")==1);
    puts("PASS productive rescan only, time checkpoint, bench isolation and entry guards");

    // Exercise the real scheduler including dawn hand-off, no-card suppression
    // while awake and the sleep decision. A missing card cannot prove completion.
    const time_t start=epoch+8*3600;
    reset({{"usb_requested"},{"scan_finished",1}});
    V1USB::host=true;
    WiFi.online=true;WiFi.mode(WIFI_STA);
    assert(!serviceDayDelivery(epoch,start) && !SD.starts && WiFi.getMode()==WIFI_OFF);
    WiFi=Radio{}; tick=29999;
    assert(!serviceDayDelivery(epoch+29,start) && !scans);
    deliveryNoProgress=3;deliveryNextEpoch=epoch;
    tick=30000;
    assert(serviceDayDelivery(epoch+30,start) && scans==1 && dayPausedForUSB);
    assert(!sdMounted && SD.ends==1 && !DayLink::stats.active && !WiFi.online);
    assert(deliveryNoProgress==3 && deliveryNextEpoch==epoch && deliveryAuditWeek==-1);
    assert(has(notes.back(),"stop=usb_requested failures=0 pending=1") && posted.size()==1);
    tick+=29999;
    assert(!serviceDayDelivery(epoch+59,start));
    ++tick;V1USB::audio=true;
    assert(!serviceDayDelivery(epoch+60,start));
    V1USB::audio=false;commands=1;
    assert(!serviceDayDelivery(epoch+60,start));
    commands=0;
    assert(serviceDayDelivery(epoch+60,start) && scans==2 && !dayPausedForUSB);
    assert(deliveryLastSent==1 && deliveryAuditWeek==2 && !deliveryNoProgress);
    reset(); WiFi.missed=2;V1USB::openAt=150;
    assert(serviceDayDelivery(epoch,start) && dayPausedForUSB && tick==150);
    closed(false,0,1);
    assert(!deliveryNoProgress && !deliveryNextEpoch && posted.empty());
    assert(has(notes.back(),"stop=usb_requested failures=0 pending=1"));
    reset({{"scan_finished",1}});V1USB::host=true;
    assert(runDayDelivery(true,epoch+300));
    closed(true,1,1,true);
    puts("PASS USB grace, command preemption, radio cancellation, resumed audit and explicit bench");
    reset(); SD.fail=2; deliveryNoProgress=4; deliveryNextEpoch=epoch;
    WiFi.mode(WIFI_STA);WiFi.online=true;
    assert(serviceDayDelivery(epoch,start));
    assert(SD.starts==2 && SD.ends==2 && !sdMounted && !scans && !WiFi.joins);
    assert(!WiFi.online && WiFi.getMode()==WIFI_OFF && WiFi.disconnects==1);
    assert(deliveryWaitForCard && !deliveryNextEpoch && !deliveryWakeEpoch() && !deliveryNoProgress);
    assert(deliveryAuditWeek==-1 && deliveryLastSent==0 && !Resilience::latched && posted.empty());
    assert(count("DAY_DELIVERY_MOUNT_FAILED bench=0 wait_card=1 retry_wake=0")==1);
    for(int t: {1,120,300,600,900,1800,3600,7200})assert(!serviceDayDelivery(epoch+t,start));
    assert(SD.starts==2 && notes.size()==1);
    assert(RecorderSleep::wakeAt(epoch,start,0,deliveryWakeEpoch(),300)==epoch+6*3600);
    assert(RecorderSleep::wakeAt(epoch,start,epoch+900,deliveryWakeEpoch(),300)==epoch+900);
    assert(RecorderSleep::wakeAt(epoch,start-10800,0,deliveryWakeEpoch(),300)==start-10800-300);
    // Ordinary RAM is initialised afresh at an independent timer wake.
    deliveryWaitForCard=false;
    DayDelivery::plan={{"scan_finished",2}};
    assert(serviceDayDelivery(epoch,start) && deliveryLastSent==2 && scans==1);
    assert(deliveryNextEpoch==simulatedTime(nullptr)+86400 && !deliveryWaitForCard);
    assert(!serviceDayDelivery(epoch+120,start));
    puts("PASS no card suppresses delivery wakes, releases dawn radio and resumes with card");

    reset();deliveryNextEpoch=epoch+600;deliveryNoProgress=3;SD.fail=2;
    assert(!runDayDelivery(true,epoch+300));
    assert(count("DAY_DELIVERY_MOUNT_FAILED bench=1")==1);
    assert(!deliveryWaitForCard && deliveryWakeEpoch()==epoch+600 && deliveryNoProgress==3);
    assert(!serviceDayDelivery(epoch,start));
    reset({{"scan_finished",1}});SD.fail=1;
    assert(serviceDayDelivery(epoch,start) && !deliveryWaitForCard && SD.starts==2 && scans==1);
    assert(deliveryLastSent==1 && deliveryNextEpoch==simulatedTime(nullptr)+86400);
    reset();configured=false;
    assert(!serviceDayDelivery(epoch,start) && !SD.starts && !deliveryWakeEpoch());
    reset();assert(!serviceDayDelivery(epoch,epoch+345) && !SD.starts);
    puts("PASS manual bench isolation, transient mount recovery, disabled receiver and solar cutoff");

    reset();WiFi.missed=2;
    assert(serviceDayDelivery(epoch,start) && !deliveryWaitForCard);
    assert(deliveryNoProgress==1 && deliveryWakeEpoch()==simulatedTime(nullptr)+120);
    assert(!serviceDayDelivery(deliveryNextEpoch-1,start));
    tick=uint64_t(deliveryNextEpoch-epoch)*1000;WiFi=Radio{};WiFi.missed=2;
    assert(serviceDayDelivery(simulatedTime(nullptr),start));
    assert(deliveryNoProgress==2 && deliveryWakeEpoch()==simulatedTime(nullptr)+300);
    reset({{"receiver_unavailable",1},{"receiver_unavailable",1}});deliveryNoProgress=4;
    assert(serviceDayDelivery(epoch,start));
    assert(deliveryLastSent==2 && !deliveryNoProgress && deliveryWakeEpoch()==simulatedTime(nullptr)+120);
    puts("PASS mounted receiver failures keep backoff and incomplete progress keeps two-minute retry");
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cpp = work / "rejoin.cpp"
        cpp.write_text(source(), encoding="utf-8")
        exe = work / ("rejoin.exe" if os.name == "nt" else "rejoin")
        if os.name == "nt":
            cmd = ["cl", "/nologo", "/utf-8", "/std:c++17", "/EHsc",
                   "/D_CRT_SECURE_NO_WARNINGS", "/I" + str(SKETCH), str(cpp), "/Fe:" + str(exe)]
        else:
            cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-I" + str(SKETCH),
                   str(cpp), "-o", str(exe)]
        subprocess.run(cmd, cwd=work, check=True)
        subprocess.run([str(exe)], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    main()
