# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the r8 gateway with the existing ESP32 doubles and real file I/O.

Each boot gets a new process.  Only the temporary NVS blobs and pool survive.
No radio, broker, web server or live credentials are used.
"""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import bat_receiver
import receiver
from test_device import HARNESS


def harness():
    # Reuse all the board, NVS and TLS doubles.  Supply one scripted HTTP
    # status/body per request so an extra POST in a batch also fails the test.
    source = HARNESS[:HARNESS.index("enum { TXT_TYPE_PLAIN")]
    for original, replacement in (
        ("uint32_t millis() { return 1000; }", "uint32_t tick=1000; uint32_t millis() { return tick; }"),
        ("void delay(int) { assert(false); }",
         "void delay(int ms) { if (ms==100) tick+=100; else assert(ms==1); }"),
        ("#define time(arg) time_t(1800000000)", "#define time(arg) time_t(simUtc)"),
        ("void configTime(int,int,const char*,const char*) { assert(false); }",
         """void configTime(int,int,const char*,const char*) {
  ++syncCalls;
  if (syncOk) simUtc=1800000000;
}"""),
        ("bool mode(int) { return true; }", "bool mode(int m) { wifiOn=m!=WIFI_OFF; return true; }"),
        ("int status() { return WL_CONNECTED; }", "int status() { return wifiOk?WL_CONNECTED:-1; }"),
        ("size_t usedBytes() {return 250000;}", "size_t usedBytes() {return lowSpace ? 999999 : 250000;}"),
        ("nv[key]=string((const char*)data,len); return ESP_OK;", """
  if (failRedo && !strcmp(key,"line8redo")) { failRedo=false; return -1; }
  const bool tag=!strcmp(key,"line8");
  if (tag && ++tagBoundary==cut) powerCut();
  nv[key]=string((const char*)data,len);
  if (failAfterRedo && !strcmp(key,"line8redo")) { failAfterRedo=false; return -1; }
  if (tag && ++tagBoundary==cut) powerCut();
  if (cut==AFTER_REDO && !strcmp(key,"line8redo")) powerCut();
  return ESP_OK;"""),
        ("int posts=0;", "int posts=0; std::deque<std::pair<int,string>> responses;"),
        ("++posts; return 201;", """++posts; assert(!responses.empty());
      int status=responses.front().first; proof=responses.front().second;
      responses.pop_front(); return status;"""),
    ):
        if source.count(original) != 1:
            raise AssertionError("Update the r8 adapter for the changed test_device harness")
        source = source.replace(original, replacement)
    return PRELUDE + source + SCENARIO


PRELUDE = r"""
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iterator>
#include <utility>
#define SITE_R8 1
#define SITE_R11 1
#define SITE_R8_FILE "temporary-line8.bin"
// The line8 marker transitions from absent to Building, Sealed and Published.
enum Cut { NO_CUT, BEFORE_PENDING, AFTER_PENDING, BEFORE_SEALED, AFTER_SEALED,
           BEFORE_ACTIVE, AFTER_ACTIVE, AFTER_REDO };
Cut cut=NO_CUT;
unsigned tagBoundary=0;
bool lowSpace=false, denyTrial=false;
bool failRedo=false, failAfterRedo=false;
bool syncOk=true, wifiOk=true, wifiOn=false;
unsigned syncCalls=0;
long simUtc=1800000000;
[[noreturn]] void powerCut();
"""


SCENARIO = r"""
unsigned siteBatteryMv() { return 3890; }
uint32_t siteUptimeSeconds() { return 5000000u+tick/1000; }
r11::Sample siteRadioSample() {
  r11::Sample sample;
  sample.noise=-115;
  sample.heard(siteUptimeSeconds()-17,-83.5f,-3.25f);
  return sample;
}
bool siteSensorAllowed(const uint8_t *key) { return key[0]!=0xee && !(denyTrial && key[0]==0xaa); }

const string bat="bench-bat01";
const string akey(64,'a'), bkey="aa"+string(62,'b'), tkey(64,'c');
const string detection="BA1,2,1800000000,3805", sprung="TN1,1,1800000000,X,X,3800,0";
const string sample="TM1,B0010001,1,1056,1500,ok";
const string keys[]={"cfg","ap","upload","trial7","line8","line8redo","line8cfg","line8held","line9err"};

void saveNv() {
  for (const auto &k:keys) if (nv.count(k)) {
    std::ofstream f("nv-"+k,std::ios::binary);
    f.write(nv[k].data(),nv[k].size());
    f.close();
    assert(f.good());
  }
}
[[noreturn]] void powerCut() {
  // NVS is persistent at the simulated write boundary.  Let the OS close
  // the media descriptor without flushing any remaining userspace buffers.
  saveNv();
  std::_Exit(77);
}

string usb(string s) {
  char reply[180]={};
  siteCommand(s.data(),reply,sizeof reply);
  return reply;
}
string admin(string s) {
  uint8_t who[32]={7};
  char reply[180]={};
  siteAdmin(who,s.data(),reply,sizeof reply);
  return reply;
}
string record(unsigned index,const string &text,bool direct=true,unsigned flags=0) {
  uint8_t key[32];
  assert(siteKey(index,key));
  string packet=string(5,'\0')+text+string(3,'\0');
  packet[4]=char(flags);
  char answer[96]={};
  return siteRecord(key,reinterpret_cast<const uint8_t*>(packet.data()),packet.size(),
                    direct,answer,sizeof answer) ? string(answer) : "";
}
void upload(std::initializer_list<std::pair<int,string>> replies) {
  assert(responses.empty());
  responses=replies;
  tick+=2000;
  notified=false;
  sitePoll();
  assert(uploading && notified && !siteStartOta());
  runUpload();
  assert(!uploading && responses.empty());
}
void candidateCheck() {
  int ids[SitePeers]={};
  uint8_t key[32];
  assert(siteCandidates(0xaa,ids,32)==2 && ids[0]==32 && ids[1]==33);
  assert(siteKey(1,key) && key[0]==0xaa && key[1]==0xbb);
  assert(!siteKey(35,key)); // paused beyond the old client table
  assert(siteKey(34,key));
}
void initialise() {
  assert(ready && !siteLineActive());
  assert(usb("site trial on "+akey+" "+bat).find("SITE OK trial=active")==0);
  trapGatewayReceive(peers[0].key,"BA1,1,1800000000,3805");
  assert(journal[0].count==1);
  assert(usb("site line init").find("SITE ERR")==0);  // drain first
  upload({{201,"STORED "+bat+" 1"}});
  const auto original=nv;
  assert(admin("rx line init").find("RX error")==0);
  assert(usb("site line init")=="SITE OK line active");
  assert(line::online() && line::pool.registered()==1);
  assert(original.at("trial7")==nv.at("trial7") && original.at("cfg")==nv.at("cfg"));
  assert(admin("rx line show 0").find("high=1 through=1")!=string::npos);
  assert(record(0,"BA1,1,1800000000,3805").empty()); // old body no longer verifiable
  assert(admin("rx line add trap forbidden "+string(64,'e')).find("RX error")==0);
  assert(admin("rx line add trap spring "+bkey).find("RX 1 trap spring")==0);
  assert(usb("site line add tank tank01 "+tkey).find("SITE OK 2 tank tank01")==0);
  for (int i=3;i<=35;++i) {
    const string name="spare"+std::to_string(i);
    const string k="dd"+string(60,'0')+std::to_string(100+i).substr(1);
    assert(admin("rx line add bat "+name+" "+k).find("RX "+std::to_string(i)+" bat "+name)==0);
  }
  assert(admin("rx line pause 35 spare35").find("paused")!=string::npos);
  candidateCheck();
  assert(record(0,sprung).empty() && record(1,detection).empty());
  assert(record(0,sample).empty() && record(2,detection).empty());
  assert(record(0,detection,true,4).empty());
  assert(record(0,detection+'\0'+"injected").empty());
  assert(line::pending()==0);
  assert(record(0,detection)=="R8 STORED "+bat+" 2");
  assert(record(0,detection)=="R8 STORED "+bat+" 2");
  assert(record(0,"BA1,2,1800000000,3806").empty());
  assert(record(0,"BA1,3,1799999999,3805")=="R8 STORED "+bat+" 3");
  assert(record(2,sample).empty()); // volatile tank cache gets no durable receipt
  assert(line::pool.queued()==2 && line::pending()==3 && !siteStartOta());
}
void recover() {
  assert(ready && line::online() && line::pool.registered()==36);
  candidateCheck();
  assert(line::pending()==2 && !siteStartOta());  // stale gauge forgotten after reboot
  assert(record(0,detection)=="R8 STORED "+bat+" 2" && line::pending()==2);
  upload({{201,"STORED "+bat+" 3"}});  // wrong receipt cannot release sequence 2
  assert(line::pending()==2 && lastResult==-105);
  assert(record(1,sprung,false).empty() && line::pending()==3);
  upload({{409,""}});  // A cooling down, B held for review
  assert(line::blocked()==1 && line::pending()==3);
}
void afterHold() {
  assert(ready && line::online() && line::blocked()==1 && line::pending()==3);
  assert(admin("rx line show 1").find("hold=1")!=string::npos);
  tick+=30000;
  upload({{200,"STORED "+bat+" 2"},{201,"STORED "+bat+" 3"}});
  assert(line::pending()==1 && line::blocked()==1);
  assert(admin("rx line retry 1 wrong").find("RX error")==0 && line::blocked()==1);
  assert(admin("rx line retry 1 spring").find("hold=0")!=string::npos);
  upload({{201,"STORED spring 1"}});
  assert(!line::pending() && !line::blocked());
  assert(record(2,sample,false).empty() && !line::pending());
  assert(record(2,sample).empty() && line::pending()==1);
  assert(record(2,"TM1,B0010001,2,0,-1,low").empty() && line::pending()==1);
  upload({{201,"STORED tank01 B0010001 2"}});
  assert(!line::pending());
  assert(record(2,"TM1,B0010001,3,1056,1500,ok").empty() && line::pending()==1);
  tick+=120000;
  sitePoll();
  assert(!uploading && !line::pending());
  assert(admin("rx line health r1 3600 3600 3200 192.168.1.1").find("RX health=r1")==0);
  upload({{201,"STORED r1 1800000000"}});
  assert(lastResult==201 && !line::pending());
}
void migrate(const string &step) {
  const auto before=nv;
  if (step=="orphan") {
    assert(!ready && !writable && !siteStartOta());
    assert(usb("site begin").find("SITE ERR")==0);
    assert(usb("site line init").find("SITE ERR")==0);
    assert(usb("site line retry-init").find("SITE ERR")==0);
    assert(nv==before);
    return;
  }
  if (step=="pending") {
    assert(usb("site line").find("line=pending")!=string::npos);
    assert(admin("rx status").find("line=pending")!=string::npos);
    assert(!line::online() && !siteStartOta());
    assert(usb("site trial off "+bat).find("SITE ERR")==0);
    assert(admin("rx trial off "+bat).find("trial=paused")==string::npos);
    assert(usb("site line init").find("SITE ERR")==0);
    assert(admin("rx line retry-init").find("line active")==string::npos);
    trapGatewayReceive(peers[0].key,detection.c_str());
    assert(nv==before && !journal[0].count);
    assert(usb("site line retry-init")=="SITE OK line active");
  } else if (step=="imported") {
    assert(ready && line::online() && line::pool.registered()==1 && !line::pending());
    assert(usb("site line retry-init").find("SITE ERR")==0);
    assert(admin("rx line show 0").find("high=3 through=1")!=string::npos);
    assert(record(0,"BA1,3,1800000000,3805").empty());
    assert(record(0,detection)=="R8 STORED "+bat+" 2");
    assert(admin("rx line show 0").find("high=3 through=3")!=string::npos);
  } else {
    assert(ready && !siteLineActive());
    if (step=="gap") {
      trapGatewayReceive(peers[0].key,"BA1,3,1800000000,3805");
      upload({{201,"STORED "+bat+" 3"}});
      assert(!journal[0].count && journal[0].high==3 && journal[0].seen==5);
      return;
    }
    lowSpace=step=="no-space";
    denyTrial=step=="acl";
    if (lowSpace || denyTrial) {
      assert(usb("site line init").find("SITE ERR")==0);
      assert(!siteLineActive() && nv==before);
      return;
    }
    if (step=="before-pending") cut=BEFORE_PENDING;
    else if (step=="after-pending") cut=AFTER_PENDING;
    else if (step=="before-sealed") cut=BEFORE_SEALED;
    else if (step=="after-sealed") cut=AFTER_SEALED;
    else if (step=="before-active") cut=BEFORE_ACTIVE;
    else if (step=="after-active") cut=AFTER_ACTIVE;
    else assert(step=="legacy");
    assert(usb("site line init")=="SITE OK line active");
  }
  assert(line::online() && nv.at("trial7")==before.at("trial7") && nv.at("cfg")==before.at("cfg"));
}
void continuous(const string &step) {
  if (step=="chain-empty") {
    assert(ready && !trialMode && usb("site line init")=="SITE OK line active");
    return;
  }
  if (step=="chain-new" || step=="chain-paused") {
    assert(ready && !siteLineActive() && journal[0].high==1);
    for (unsigned n=2;n<=3;++n) {
      string text="BA1,"+std::to_string(n)+",1800000000,3805";
      trapGatewayReceive(peers[0].key,text.c_str());
      upload({{201,"STORED "+bat+" "+std::to_string(n)}});
    }
    assert(journal[0].high==3 && journal[0].seen==7 && !journal[0].count);
    if (step=="chain-paused")
      assert(usb("site trial off "+bat).find("trial=paused")!=string::npos);
    return;
  }
  if (step=="chain-init") {
    assert(usb("site line").find("init=3")!=string::npos);
    assert(usb("site line init")=="SITE OK line active");
    return;
  }
  assert(ready && line::online());
  const string fourth="BA1,4,1800000001,3805";
  if (step=="chain-cut") {
    cut=AFTER_REDO;
    record(0,fourth);
    assert(false);
  } else if (step=="chain-resume") {
    assert(admin("rx line show 0")=="RX 0 bat "+bat+" paused q=0 high=3 through=3 hold=0");
    assert(admin("rx line resume 0 "+bat).find(" active ")!=string::npos);
  } else if (step=="chain-deliver") {
    assert(line::pending()==1 && !siteStartOta());
    assert(record(0,fourth)=="R8 STORED "+bat+" 4");
    upload({{200,"STORED "+bat+" 4"}});
    assert(!line::pending());
  } else if (step=="chain-done") {
    assert(!line::pending() && record(0,fourth)=="R8 STORED "+bat+" 4");
    assert(!line::pending() && line::pool.registered()==1);
    assert(admin("rx line show 0").find("high=4 through=4")!=string::npos);
  } else {
    assert(step=="chain-send");
    assert(admin("rx line show 0")=="RX 0 bat "+bat+" active q=0 high=3 through=3 hold=0");
    linestore::Station st={};
    assert(line::pool.describe(0,st)==linestore::Result::ok && st.lastUtc==1800000000);
    for (auto octet:st.key) assert(octet==0xaa);  // full key, including a paused import
    for (unsigned n=1;n<=3;++n)
      assert(record(0,"BA1,"+std::to_string(n)+",1800000000,3805").empty());
    assert(!line::pending() && record(0,fourth)=="R8 STORED "+bat+" 4");
    upload({{201,""}});  // server committed but no usable receipt arrived
    assert(line::pending()==1 && !siteStartOta());
  }
}
void checkReadFault() {
  for (const string &reply : {admin("rx fault"),usb("site fault")}) {
    for (const char *field : {"op=read","seq=5","http=201","step=8"})
      assert(reply.find(field)!=string::npos);
  }
}
string poolImage() {
  std::ifstream file(SITE_R8_FILE,std::ios::binary);
  assert(file.good());
  return string(std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>());
}
void flipStationByte() {
  // First byte after the LNS2 header, publication byte and redo.
  std::fstream file(SITE_R8_FILE,std::ios::in|std::ios::out|std::ios::binary);
  file.seekg(230);
  int b=file.get();
  assert(b!=EOF);
  file.seekp(230);
  file.put(char(b^1));
  file.close();
  assert(file.good());
}
void tlsCleanup(const string &step) {
  assert(ready && line::online() && !line::pending());
  if (step=="tls-reboot") {
    assert(admin("rx line show 0").find("q=0 high=6 through=6 hold=0")!=string::npos);
    assert(admin("rx fault")=="RX fault=clear log=none" && !failures);
    return;
  }
  // Negative control. The original unguarded mock must expose the fault.
  {
    WiFiClientSecure plain;
    plain.connectMock();
    plain.stop();
  }
  assert(socketCloses==1 && zeroCloses==1);
  socketCloses=zeroCloses=0;
  {
    SiteTlsClient client;
    WiFiClientSecure &borrowed=client;
    borrowed.stop(); // no connection established
    borrowed.connectMock();
    borrowed.stop();
    borrowed.stop(); // explicit second stop, then base destruction
  }
  assert(socketCloses==1 && !zeroCloses);
  socketCloses=0;
  assert(record(0,"BA1,5,1800000002,0")=="R8 STORED "+bat+" 5");
  upload({{201,"STORED "+bat+" 5"}});
  assert(!line::pending() && socketCloses==1 && !zeroCloses);
  assert(record(0,"BA1,6,1800000003,0")=="R8 STORED "+bat+" 6");
  assert(line::medium.savedTag.step==12);
  wifiOk=false;
  upload({});
  assert(lastResult==-102 && line::pending()==1 && socketCloses==1);
  tick+=30000;
  wifiOk=true;
  // Test a fresh receipt, or a lost receipt followed by an idempotent reply.
  const bool retry=step=="tls-duplicate";
  if (retry) {
    upload({{201,""}});
    assert(line::pending()==1 && !failures && !zeroCloses);
    tick+=60000; // second consecutive failure for this station
  }
  upload({{retry ? 200 : 201,"STORED "+bat+" 6"}});
  assert(socketCloses==(retry?3u:2u) && !zeroCloses);
  assert(delivered==2 && !failures && line::online() && !line::pending());
  assert(admin("rx line show 0").find("q=0 high=6 through=6 hold=0")!=string::npos);
  assert(admin("rx fault")=="RX fault=clear log=none");
}
void outage(const string &step) {
  assert(ready && line::online() && line::pool.registered()==1 && !line::pending());
  if (step=="outage-reboot") {
    checkReadFault();
    assert(admin("rx line show 0").find("q=0 high=5 through=5 hold=0")!=string::npos);
    tick+=120000;
    sitePoll();
    assert(!uploading && !notified && !posts && !delivered);
    return;
  }
  assert(admin("rx line show 0").find("q=0 high=4 through=4 hold=0")!=string::npos);
  assert(record(0,"BA1,5,1800000002,0")=="R8 STORED "+bat+" 5");
  const auto marker=nv.at("line8redo");
  assert(marker.size()==16 && uint8_t(marker[8])==8);
  const string accepted="STORED "+bat+" 5";
  wifiOk=false;
  upload({});
  assert(!line::fault && lastResult==-102 && line::pending()==1 && !posts);
  tick+=30000;
  notified=false;
  sitePoll();
  assert(uploading && notified);
  // A failed connection has no receipt. Even a missing stream must not
  // trip a read during this callback. This fixture stops before another poll.
  if (step=="outage-timeout") line::medium.closeFile();
  runUpload();
  assert(!uploading && !line::fault && lastResult==-102 && line::pending()==1 && !posts);
  if (step=="outage-timeout") return;
  assert(admin("rx line show 0").find("q=1 high=5 through=5 hold=0")!=string::npos);
  tick+=60000;
  wifiOk=true;
  notified=false;
  sitePoll();
  assert(uploading && notified);
  // Deliberately lose the stream after selecting the job, so the HTTP
  // request still uses the real queued payload. No outage on the host LAN.
  const bool nvsFault=step=="outage-nvs";
  const bool wrong=step=="outage-wrong";
  if (step=="outage-odd") failAfterRedo=true;
  else if (nvsFault) failRedo=true;
  else line::medium.closeFile();
  responses={{201,wrong ? "STORED "+bat+" 4" : accepted}};
  runUpload();
  assert(!uploading && !failRedo && posts==1 && responses.empty() && !delivered);
  if (step=="outage-odd") {
    // A write reported an error after the NVS publication actually took.
    // Live recovery must not run the cold-boot redo path or send again.
    assert(!failAfterRedo && line::fault && line::pending()==1);
    const auto odd=nv.at("line8redo"), image=poolImage();
    assert(uint8_t(odd[8])==9);
    notified=false;
    for (int i=0;i<3;++i) { tick+=900000; sitePoll(); }
    assert(!uploading && !notified && line::fault && !line::online());
    assert(!siteStartOta() && poolImage()==image && nv.at("line8redo")==odd);
    return;
  }
  assert(lastResult==-105 && line::pending()==1 && nv.at("line8redo")==marker);
  if (wrong) {
    assert(!line::fault && !failures);
    return;
  }
  assert(line::fault && !line::online() && !siteStartOta());
  assert(admin("rx resources").find("io=1")!=string::npos);
  assert(admin("rx line").find("line=fault")!=string::npos);
  if (!nvsFault) checkReadFault();
  assert(usb("site line init").find("SITE ERR")==0);
  const bool damaged=step=="outage-corrupt", mismatch=step=="outage-mismatch";
  if (damaged) flipStationByte();
  if (mismatch) nv.at("line8redo")[0]^=1;
  const auto image=poolImage(), tag=nv.at("line8redo");
  notified=false;
  tick+=6000;
  sitePoll();
  assert(!uploading && !notified && posts==1 && !delivered);
  assert(nv.at("line8redo")==tag && poolImage()==image);
  if (damaged || mismatch) {
    assert(line::fault && !line::online() && !siteStartOta());
    // Repair only the test fixture. A second unattended remount would now
    // succeed, exposing an unbounded recovery loop.
    line::medium.closeFile();
    if (damaged) flipStationByte();
    if (mismatch) nv.at("line8redo")=marker;
    const auto repaired=poolImage();
    for (int i=0;i<3;++i) { tick+=900000; sitePoll(); }
    assert(!uploading && !notified && line::fault && !line::online());
    assert(!siteStartOta() && poolImage()==repaired && nv.at("line8redo")==marker);
    return;
  }
  assert(line::online() && !line::fault && line::pending()==1);
  if (step=="outage-limit") {
    for (int i=2;i<=4;++i) {
      line::medium.closeFile();
      admin("rx line show 0");
      assert(line::fault && !line::online());
      tick+=6000;
      sitePoll();
      assert(!uploading && !notified && line::online()==(i<=3));
    }
    assert(line::fault && !siteStartOta() && nv.at("line8redo")==marker);
    assert(poolImage()==image && line::pending()==1 && posts==1);
    return;
  }
  tick+=60000;
  upload({{200,accepted}});
  assert(lastResult==200 && posts==2 && received==1 && delivered==1 && !line::pending());
  assert(admin("rx line show 0").find("q=0 high=5 through=5 hold=0")!=string::npos);
  if (!nvsFault) checkReadFault();
}
void checkClock(const string &step) {
  const auto before=nv;
  assert(ready && !journal[0].count && (!siteLineActive() || (line::online() && !line::pending())));
  tick+=29999;
  sitePoll();
  assert(!notified && !uploading);
  tick++;
  if (step=="clock-data") {
    trapGatewayReceive(peers[0].key,"BA1,4,1800000000,3805");
    upload({{201,"STORED "+bat+" 4"}});
    assert(!journal[0].count && journal[0].high==4 && syncCalls==1 && posts==1);
  } else {
    wifiOk=step!="clock-offline";
    syncOk=step!="clock-timeout";
    provisioning=true; stagedAt=tick;
    sitePoll();
    assert(!notified && !uploading);
    provisioning=false;
    const auto start=tick;
    sitePoll();
    if (step=="clock-valid") assert(!uploading && !notified && !syncCalls);
    else {
      assert(uploading && notified && !siteStartOta());
      runUpload();
      assert(syncCalls==unsigned(wifiOk) && needsClock()==(!wifiOk || !syncOk));
      assert(tick-start==(!wifiOk ? 12000u : !syncOk ? 9000u : 0u));
    }
    assert(nv==before && !posts && !lastCheck && !lastResult);
  }
  notified=false; tick+=120000; sitePoll();
  assert(!uploading && !notified && !wifiOn && !journal[0].count);
}
int main(int argc,char **argv) {
  assert(argc==2);
  const string step=argv[1];
  if (step=="new") {
    site::Config fresh={};
    fresh.version=site::Version;
    strcpy(fresh.ssid,"test-network"); strcpy(fresh.wifi,"test-password");
    strcpy(fresh.host,"192.168.1.11"); fresh.port=8872;
    strcpy(fresh.token,string(64,'a').c_str());
    strcpy(fresh.ca,"-----BEGIN CERTIFICATE-----\nexample-only\n-----END CERTIFICATE-----\n");
    nv["cfg"]=string((char*)&fresh,sizeof fresh);
  } else {
    for (const auto &k:keys) {
      std::ifstream f("nv-"+k,std::ios::binary);
      if (f) nv[k]=string(std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>());
    }
  }
  const bool bootTest=step.find("clock-")==0;
  if (bootTest && step!="clock-valid") simUtc=step=="clock-future"?2145916800:1772323200;
  trapGatewayBegin();
  expectedCA=cfg.ca;
  expectedBearer=string("Bearer ")+cfg.token;
  if (bootTest) checkClock(step);
  else if (step.find("chain-")==0) continuous(step);
  else if (step.find("outage-")==0) outage(step);
  else if (step.find("tls-")==0) tlsCleanup(step);
  else if (step=="new") initialise();
  else if (step=="recover") recover();
  else if (step=="after-hold") afterHold();
  else if (step=="metrics") {
    assert(admin("rx line metrics").find("metrics=extended")!=string::npos);
    upload({{400,""}});
    assert(lastResult==400 && admin("rx line metrics").find("metrics=basic")!=string::npos);
    tick+=300000;
    simUtc+=302;
    upload({{201,"STORED r1 1800000302"}});
    assert(lastResult==201 && line::pending()==0);
    tick+=21600000;
    simUtc+=21602;
    upload({{201,"STORED r1 1800021904"}});
    assert(lastResult==201 && admin("rx line metrics").find("metrics=extended")!=string::npos);
  }
  else if (step=="drained") {
    assert(ready && line::online() && !line::pending());
    assert(admin("rx line health").find("health=r1 interval=3600")!=string::npos);
    assert(admin("rx line show 0").find("through=3")!=string::npos);
    assert(siteStartOta());
    assert(record(0,"BA1,4,1800000000,0").empty() && !line::pending());
  } else if (step=="damaged") {
    assert(!ready && line::fault && !siteStartOta());
    assert(usb("site line init").find("SITE ERR")==0);
  } else migrate(step);
  line::medium.closeFile();
  saveNv();
}
"""


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("g++"),
                     "requires Linux with g++ and OpenSSL development headers")
class R8DeviceTest(unittest.TestCase):
    def test_cold_boot_delivery_and_recovery(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for name in ("Arduino.h", "HTTPClient.h", "WiFi.h", "WiFiClientSecure.h",
                         "esp_system.h", "nvs.h", "SPIFFS.h", "mbedtls/md.h"):
                header = folder / name
                header.parent.mkdir(exist_ok=True)
                header.touch()
            exe = folder / "device"
            subprocess.run(["g++", "-std=c++17", "-I", tmp, "-I", str(Path(__file__).parent),
                            "-x", "c++", "-", "-lcrypto", "-o", str(exe)],
                           input=harness(), text=True, check=True, timeout=60)
            self.exercise(folder, exe)

    def exercise(self, folder, exe):
        def boot(step, cwd=folder, expected=0):
            result = subprocess.run([str(exe), step], cwd=cwd, stdout=subprocess.PIPE,
                                    text=True, timeout=60)
            self.assertEqual(result.returncode, expected, step)
            return [json.loads(line) for line in result.stdout.splitlines()]

        first, = boot("new")
        bat_receiver.validate_activity(first)
        self.assertEqual(first["sequence"], 1)
        a, rejected = boot("recover")
        retry, b, accepted, tank, health = boot("after-hold")
        self.assertEqual(a, retry)
        self.assertEqual(rejected, accepted)
        for data in (a, b):
            bat_receiver.validate_activity(data)
        self.assertEqual([a["sequence"], b["sequence"]], [2, 3])
        self.assertLess(b["date"], a["date"])
        self.assertEqual(rejected["event"], "Sprung")
        receiver.validate(json.dumps(accepted).encode("ascii"))
        self.assertEqual((tank["event"], tank["sequence"], tank["status"], tank["depth_mm"]),
                         ("TankReading", 2, "low", -1))
        self.assertEqual((health["event"], health["mv"], health["queued"]),
                         ("GatewayHealth", 3890, 0))
        self.assertGreater(health["uptime_s"], 5000000)
        self.assertEqual([health[k] for k in ("rssi_dbm","snr_q4","rx_age_s","noise_dbm")],
                         [-84,-13,17,-115])
        import gateway_health
        with tempfile.TemporaryDirectory() as tmp:
            db = Path(tmp) / "health.sqlite3"
            db.touch()
            opts = gateway_health.settings({"id": "r1"})
            gateway_health.prepare(db, opts)
            now = health["sequence"]
            self.assertEqual(gateway_health.save(db, opts, health, now)[0], 201)
            self.assertEqual(gateway_health.snapshot(db, opts, now)["snr_db"], -3.25)
        probe, basic, resumed = boot("metrics")
        self.assertEqual(probe["snr_q4"], -13)
        self.assertEqual(resumed["snr_q4"], -13)
        self.assertEqual(set(probe)-set(basic),
                         {"rssi_dbm","snr_q4","noise_dbm","rx_age_s","uptime_s"})
        self.assertEqual(boot("drained"), [])
        media = folder / "temporary-line8.bin"
        self.check_migration(folder, boot)
        self.check_contiguous(folder, boot)
        for absent in ("nv-cfg", "nv-line8held", "nv-line8", "nv-line8redo", "all-nvs"):
            with self.subTest(absent=absent):
                orphan = folder / absent.replace("nv-", "missing-")
                orphan.mkdir()
                shutil.copy(media, orphan)
                if absent != "all-nvs":
                    for blob in folder.glob("nv-*"):
                        if blob.name != absent:
                            shutil.copy(blob, orphan)
                original = {p.name: p.read_bytes() for p in orphan.iterdir()}
                self.assertEqual(boot("orphan", orphan), [])
                self.assertEqual({p.name: p.read_bytes() for p in orphan.iterdir()}, original)
        damaged = media.read_bytes()[:-1]
        media.write_bytes(damaged)
        self.assertEqual(boot("damaged"), [])
        self.assertEqual(media.read_bytes(), damaged)

    def check_contiguous(self, folder, boot):
        # Use only the original r7 blobs from the simulated device.
        base = folder / "source"
        base.mkdir()
        for key in ("ap", "upload", "cfg", "trial7"):
            shutil.copy(folder / ("nv-" + key), base)
        empty = shutil.copytree(base, folder / "no-trial")
        (empty / "nv-trial7").unlink()
        boot("chain-empty", empty)
        media = "temporary-line8.bin"
        for paused in (False, True):
            root = shutil.copytree(base, folder / ("paused" if paused else "contiguous"))
            records = boot("chain-paused" if paused else "chain-new", root)
            self.assertEqual([r["sequence"] for r in records], [2, 3])
            original = (root / "nv-trial7").read_bytes()
            boot("chain-init", root)
            if paused:
                self.assertEqual(boot("chain-resume", root), [])
            # Stop immediately after publishing redo, before the data write.
            # A lost inactive footer must be repairable. The old redo for
            # the previous transaction must never be replayed as the new one.
            abrupt = shutil.copytree(root, folder / (root.name + "-pending"))
            self.assertEqual(boot("chain-cut", abrupt, expected=77), [])
            wrong = shutil.copytree(abrupt, folder / (root.name + "-wrong-redo"))
            shutil.copy(root / media, wrong)
            before = (wrong / media).read_bytes()
            self.assertEqual(boot("damaged", wrong), [])
            self.assertEqual((wrong / media).read_bytes(), before)
            data = bytearray((abrupt / media).read_bytes())
            sequence = int.from_bytes((abrupt / "nv-line8redo").read_bytes()[8:12], "little")
            self.assertEqual(sequence % 2, 1)
            inactive = len(data) - 32 + 16 * (((sequence >> 1) & 1) ^ 1)
            data[inactive:inactive+7] = b"partial"
            (abrupt / media).write_bytes(data)
            self.assertEqual(boot("chain-deliver", abrupt)[0]["sequence"], 4)
            self.assertEqual(boot("chain-done", abrupt), [])
            snapshot = {f: (root / f).read_bytes() for f in (media, "nv-line8redo")}
            fourth, = boot("chain-send", root)
            bat_receiver.validate_activity(fourth)
            self.assertEqual(fourth["sequence"], 4)
            # Each substitution is individually well formed. Reject mixed
            # generations or lost source metadata before modifying any file.
            for fault in ("empty", "old-file", "old-marker", "missing-trial", "old-trial", "old-format"):
                with self.subTest(paused=paused, fault=fault):
                    damaged = shutil.copytree(root, folder / (root.name + "-" + fault))
                    if fault == "empty":
                        shutil.copy(empty / media, damaged)
                    elif fault == "old-file":
                        (damaged / media).write_bytes(snapshot[media])
                    elif fault == "old-marker":
                        (damaged / "nv-line8redo").write_bytes(snapshot["nv-line8redo"])
                    elif fault == "missing-trial":
                        (damaged / "nv-trial7").unlink()
                    elif fault == "old-trial":
                        shutil.copy(base / "nv-trial7", damaged)
                    else:
                        (damaged / "nv-line8redo").write_bytes(bytes(1))
                    old = {p.name: p.read_bytes() for p in damaged.iterdir()}
                    self.assertEqual(boot("damaged", damaged), [])
                    self.assertEqual({p.name: p.read_bytes() for p in damaged.iterdir()}, old)
            self.assertEqual(boot("chain-deliver", root), [fourth])
            self.assertEqual(boot("chain-done", root), [])
            self.assertEqual((root / "nv-trial7").read_bytes(), original)
            if not paused:
                self.check_outage(folder, root, boot)
                for case in ("tls-new", "tls-duplicate"):
                    with self.subTest(cleanup=case):
                        where = shutil.copytree(root, folder / case)
                        bodies = boot(case, where)
                        expected = [5, 6] if case == "tls-new" else [5, 6, 6]
                        self.assertEqual([row["sequence"] for row in bodies], expected)
                        for body in bodies:
                            bat_receiver.validate_activity(body)
                        self.assertEqual(bodies[1], bodies[-1])
                        self.assertEqual(boot("tls-reboot", where), [])

    def check_outage(self, folder, drained, boot):
        # Copy the real migration fixture after 1..3 were imported and 4 drained.
        for case in ("timeout", "wrong", "read", "nvs", "corrupt", "mismatch", "odd", "limit"):
            with self.subTest(outage=case):
                name = "outage-" + case
                where = shutil.copytree(drained, folder / name)
                bodies = boot(name, where)
                expected = 0 if case == "timeout" else 2 if case in ("read", "nvs") else 1
                self.assertEqual(len(bodies), expected)
                for body in bodies:
                    bat_receiver.validate_activity(body)
                    self.assertEqual((body["sensor_id"], body["sequence"]), ("bench-bat01", 5))
                    self.assertEqual(body, bodies[0])
                if case == "read":
                    self.assertTrue((where / "nv-line9err").is_file())
                    self.assertEqual(boot("outage-reboot", where), [])

    def check_migration(self, folder, boot):
        # Recover the untouched r7 blobs.  Deliver 3 before 2 so a migration
        # that copies only the high counter will fail the delayed event check.
        legacy = folder / "legacy"
        legacy.mkdir()
        for name in ("cfg", "ap", "upload", "trial7"):
            shutil.copy(folder / ("nv-" + name), legacy)
        third, = boot("gap", legacy)
        self.assertEqual(third["sequence"], 3)
        original = {p.name: p.read_bytes() for p in legacy.iterdir()}
        for clock in ("valid", "sync", "future", "offline", "timeout", "data"):
            with self.subTest(clock=clock):
                where = shutil.copytree(legacy, folder / ("clock-" + clock))
                records = boot("clock-" + clock, where)
                self.assertEqual([r["sequence"] for r in records], [4] if clock == "data" else [])
        for reason in ("no-space", "acl"):
            with self.subTest(refusal=reason):
                self.assertEqual(boot(reason, legacy), [])
                self.assertEqual({p.name: p.read_bytes() for p in legacy.iterdir()}, original)
        for phase, resume in (("before-pending", "legacy"), ("after-pending", "pending"),
                              ("before-sealed", "pending"), ("after-sealed", "pending"),
                              ("before-active", "pending"), ("after-active", None)):
            with self.subTest(cut=phase):
                trial = shutil.copytree(legacy, folder / phase)
                self.assertEqual(boot(phase, trial, expected=77), [])
                if resume:
                    self.assertEqual(boot(resume, trial), [])
                if phase == "after-active":
                    for clock in ("sync", "valid", "timeout", "offline"):
                        with self.subTest(shared_clock=clock):
                            self.assertEqual(boot("clock-" + clock, trial), [])
                self.assertEqual(boot("imported", trial), [])
                for name, blob in original.items():
                    self.assertEqual((trial / name).read_bytes(), blob)
