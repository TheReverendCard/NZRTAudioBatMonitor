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
        ("void delay(int) { assert(false); }", "void delay(int ms) { assert(ms==1); }"),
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
#include <deque>
#include <fstream>
#include <iterator>
#include <utility>
#define SITE_R8 1
#define SITE_R8_FILE "temporary-line8.bin"
"""


SCENARIO = r"""
unsigned siteBatteryMv() { return 3890; }
bool siteSensorAllowed(const uint8_t *key) { return key[0]!=0xee; }

const string bat="bench-bat01";
const string akey(64,'a'), bkey="aa"+string(62,'b'), tkey(64,'c');
const string detection="BA1,2,1800000000,3805", sprung="TN1,1,1800000000,X,X,3800,0";
const string sample="TM1,B0010001,1,1056,1500,ok";
const string keys[]={"cfg","ap","upload","trial7","line8","line8redo","line8cfg"};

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
  trapGatewayBegin();
  expectedCA=cfg.ca;
  expectedBearer=string("Bearer ")+cfg.token;
  if (step=="new") initialise();
  else if (step=="recover") recover();
  else if (step=="drained") {
    assert(ready && line::online() && !line::pending());
    assert(admin("rx line health").find("health=r1 interval=3600")!=string::npos);
    assert(admin("rx line show 0").find("through=3")!=string::npos);
    assert(siteStartOta());
    assert(record(0,"BA1,4,1800000000,0").empty() && !line::pending());
  } else {
    assert(step=="damaged" && !ready && line::fault && !siteStartOta());
    assert(usb("site line init").find("SITE ERR")==0);
  }
  line::medium.closeFile();
  for (const auto &k:keys) if (nv.count(k)) {
    std::ofstream f("nv-"+k,std::ios::binary);
    f.write(nv[k].data(),nv[k].size());
    assert(f.good());
  }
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
        def boot(step):
            result = subprocess.run([str(exe), step], cwd=folder, stdout=subprocess.PIPE,
                                    text=True, check=True, timeout=60)
            return [json.loads(line) for line in result.stdout.splitlines()]

        first, = boot("new")
        bat_receiver.validate_activity(first)
        self.assertEqual(first["sequence"], 1)
        a, rejected, retry, b, accepted, tank, health = boot("recover")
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
        self.assertEqual(boot("drained"), [])
        media = folder / "temporary-line8.bin"
        damaged = media.read_bytes()[:-1]
        media.write_bytes(damaged)
        self.assertEqual(boot("damaged"), [])
        self.assertEqual(media.read_bytes(), damaged)
