# SPDX-License-Identifier: GPL-3.0-only
"""Linux host integration of the actual gateway with simulated ESP32 peripherals."""
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

import bat_receiver
import provision
import receiver
import test_field_overlay


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("g++"),
                     "requires Linux with g++ and OpenSSL development headers")
class DeviceTest(unittest.TestCase):
    def test_receiver_change(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for name in ("Arduino.h", "HTTPClient.h", "WiFi.h", "WiFiClientSecure.h",
                         "esp_system.h", "nvs.h", "SPIFFS.h", "mbedtls/md.h"):
                header = folder / name
                header.parent.mkdir(exist_ok=True)
                header.touch()
            # Exercise both generated radio branches with the real site gateway.
            mesh, _ = test_field_overlay.generate()
            dispatch = mesh[mesh.index("      if (is_retry)"):mesh.index("      int text_len")]
            sensor = mesh[mesh.index("  // MeshCore verified"):mesh.index("  } else if (type ==")]
            exe = folder / "device"
            subprocess.run(["g++", "-std=c++17", "-I", tmp, "-I", str(Path(__file__).parent),
                            "-x", "c++", "-", "-lcrypto", "-o", str(exe)],
                           input=HARNESS.replace("// DISPATCH", dispatch).replace("// SENSOR", sensor),
                           text=True, check=True, timeout=60)

            root = folder / "receiver"
            wifi = folder / "wifi"
            wifi.write_text("test-network\ntest-password\n")
            args = SimpleNamespace(config_dir=root, host="192.168.1.10", port=8771,
                                   peer=["ab" * 32 + "=bench.01"], receiver_only=False, wifi_file=wifi)
            receiver.setup(root, args.host)
            usb = provision.commands(args)
            args.peer, args.receiver_only = [], True
            unbound = provision.commands(args)
            args.host, args.port = "192.168.1.11", 8872
            receiver.change_tls(root, args.host)
            plan, fingerprint = provision.admin_plan(args)
            ca = provision.active_ca(root)
            token = (root / "token.txt").read_bytes()
            for mode in ("wrong", "good", "queued", "write-failure", "unbound", "activity", "trial", "mixed"):
                with self.subTest(mode=mode):
                    key = b"0" * 64 if mode == "wrong" else token
                    proof = receiver.probe_proof(key, b"a5" * 16, ca, args.host, args.port)
                    steps = unbound if mode in ("unbound", "trial") else usb
                    data = [mode, proof.decode(), ca.decode().replace("\n", "|"), fingerprint, *steps, *plan]
                    result = subprocess.run([str(exe)], input="\n".join(data) + "\n",
                                            stdout=subprocess.PIPE, text=True, check=True, timeout=10)
                    if mode == "activity":
                        first, retry, health = result.stdout.splitlines()
                        self.assertEqual(first, retry)
                        obj = json.loads(first, object_pairs_hook=receiver.unique_keys)
                        self.assertEqual(obj, dict(sensor_id="bench.01", sequence=1,
                                                   date="2027-01-15T08:00:00Z", network="MeshCore",
                                                   event="BatActivity", battery_voltage=3.805))
                        bat_receiver.validate_activity(obj)
                        with self.assertRaises(ValueError):
                            receiver.validate(first.encode("ascii"))
                        self.assertEqual(json.loads(health)["event"], "Heartbeat")
                        receiver.validate(health.encode("ascii"))
                        # Use the actual two stores, without opening a listening socket.
                        local = SimpleNamespace()
                        receiver.Receiver.load_receiver(local, root)
                        bat_receiver.prepare(root)
                        allowed = {"bench.01"}
                        db = local.database
                        self.assertEqual(bat_receiver.save(db, set(), first.encode())[0], 403)
                        for body, code in ((first, 201), (retry, 200), (health, 201)):
                            self.assertEqual(bat_receiver.save(db, allowed, body.encode())[0], code)
                        stream, _ = bat_receiver.stream_info(root)
                        events = bat_receiver.page(db, stream, 0, 10)["events"]
                        self.assertEqual([row["event_id"] for row in events], ["bench.01:1"])


HARNESS = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <iostream>
#include <map>
#include <string>
#include <openssl/evp.h>
#include <openssl/hmac.h>
using std::min;
using std::string;
struct String: string {
  using string::string;
  String(const string &s): string(s) {}
  String(unsigned n): string(std::to_string(n)) {}
};

using mbedtls_md_info_t = EVP_MD;
#define MBEDTLS_MD_SHA256 1
const EVP_MD* mbedtls_md_info_from_type(int type) {
  assert(type==MBEDTLS_MD_SHA256); return EVP_sha256();
}
int mbedtls_md(const EVP_MD *md, const uint8_t *p, size_t n, uint8_t *out) {
  return EVP_Digest(p,n,out,nullptr,md,nullptr)==1 ? 0 : -1;
}
int mbedtls_md_hmac(const EVP_MD *md,const uint8_t *key,size_t k,
                    const uint8_t *p,size_t n,uint8_t *out) {
  return HMAC(md,key,k,p,n,out,nullptr) ? 0 : -1;
}

using esp_err_t=int; using nvs_handle_t=int;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READWRITE };
std::map<string,string> nv;
bool failWrite=false;
int nvs_open(const char*,int,int*) { return ESP_OK; }
int nvs_get_blob(int,const char* key,void* out,size_t* len) {
  if (!nv.count(key)) return ESP_ERR_NVS_NOT_FOUND;
  assert(*len>=nv[key].size()); *len=nv[key].size();
  memcpy(out,nv[key].data(),*len); return ESP_OK;
}
int nvs_set_blob(int,const char* key,const void* data,size_t len) {
  if (failWrite) return -1;
  nv[key]=string((const char*)data,len); return ESP_OK;
}
int nvs_commit(int) { return ESP_OK; }
void esp_fill_random(void* p,size_t n) {
  static int i=0; memset(p,n>=16 ? 0xa5 : ++i,n);
}
using TaskHandle_t=void*; using SemaphoreHandle_t=void*;
enum { portMAX_DELAY, pdTRUE, pdPASS, WIFI_OFF, WIFI_STA, WL_CONNECTED,
       HTTPC_DISABLE_FOLLOW_REDIRECTS };
bool notified=false;
void* xSemaphoreCreateMutex() { return &notified; }
void xSemaphoreTake(void*,int) {}
void xSemaphoreGive(void*) {}
void ulTaskNotifyTake(int,int) {}
void xTaskNotifyGive(void*) { notified=true; }
int xTaskCreate(void(*)(void*),const char*,int,void*,int,void** task) {
  *task=&notified; return pdPASS;
}
uint32_t millis() { return 1000; }
void delay(int) { assert(false); }
void configTime(int,int,const char*,const char*) { assert(false); }
struct { void println(const char*) {} } Serial;
struct {
  void restart() { assert(false); }
  unsigned getFreeHeap() {return 80000;}
  unsigned getMinFreeHeap() {return 71000;}
  unsigned getMaxAllocHeap() {return 35000;}
} ESP;
struct {
  size_t totalBytes() {return 1000000;}
  size_t usedBytes() {return 250000;}
} SPIFFS;
struct nvs_stats_t {size_t free_entries;};
int nvs_get_stats(const char*,nvs_stats_t *s){s->free_entries=133;return ESP_OK;}
unsigned uxTaskGetStackHighWaterMark(void*){return 4400;}
struct {
  void persistent(bool) {} bool mode(int) { return true; }
  void setAutoReconnect(bool) {} void begin(const char*,const char*) {}
  int status() { return WL_CONNECTED; }
} WiFi;

string expectedCA, proof, expectedBearer;
int posts=0;
struct WiFiClient {
  size_t readBytes(char* out,size_t n) {
    assert(n==proof.size()); memcpy(out,proof.data(),n); return n;
  }
};
// Model the stop semantics of the pinned Arduino-ESP32 client. Its HTTP
// owner stops the borrowed client and its base destructor stops it again.
// Count invalid closes without touching the test runner's actual stdin.
unsigned socketCloses=0, zeroCloses=0;
struct WiFiClientSecure: WiFiClient {
 protected:
  struct Context { int socket=-1; } context;
  Context *sslclient=&context;
 public:
  void connectMock() { sslclient->socket=48; }
  virtual void stop() {
    if (sslclient->socket==0) ++zeroCloses;
    else if (sslclient->socket>=0) ++socketCloses;
    sslclient->socket=0; // stop_ssl_socket clears the context
  }
  virtual ~WiFiClientSecure() { stop(); }
  void setCACert(const char* ca) { assert(ca==expectedCA); }
  void setHandshakeTimeout(int) {}
};
struct HTTPClient {
  WiFiClient stream;
  WiFiClientSecure *borrowed=nullptr;
  bool event=false, content=false, auth=false;
  void setReuse(bool) {} void setConnectTimeout(int) {} void setTimeout(int) {}
  void setFollowRedirects(int x) { assert(x==HTTPC_DISABLE_FOLLOW_REDIRECTS); }
  bool begin(WiFiClientSecure& client,const string& url) {
    borrowed=&client;
    borrowed->connectMock();
    event=url=="https://192.168.1.11:8872/mesh-event";
    assert(event || url=="https://192.168.1.11:8872/mesh-check"); return true;
  }
  void addHeader(const string& name,const string& value) {
    if (name=="Authorization") {
      assert(event && value==expectedBearer); auth=true;
    } else {
      assert(name=="Content-Type" && value==(event ? "application/json" : "text/plain"));
      content=true;
    }
  }
  int POST(uint8_t* data,size_t n) {
    assert(content && auth==event);
    if (event) {
      std::cout<<string((char*)data,n)<<'\n';
      ++posts; return 201;
    }
    assert(n==32 && string((char*)data,n)=="a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5");
    ++posts; return 200;
  }
  int getSize() { return proof.size(); }
  WiFiClient* getStreamPtr() { return &stream; }
  void end() { borrowed->stop(); }
};

#define time(arg) time_t(1800000000)
#include "SiteGateway.cpp"
#undef time

enum { TXT_TYPE_PLAIN=0, TXT_TYPE_CLI_DATA=1, TXT_TYPE_CLI_COMMAND=3 };
enum { PERM_ACL_READ_ONLY=1, PAYLOAD_TYPE_TXT_MSG=2 };
void sensorFrame(const string &text, int type=PAYLOAD_TYPE_TXT_MSG, int perm=PERM_ACL_READ_ONLY,
                 bool shared=false, int flags=TXT_TYPE_PLAIN, bool bound=true) {
  struct Sensor {
    bool shared_login;
    int permissions;
    struct { uint8_t pub_key[32]; } id;
  } peer={shared,perm,{}};
  if (bound) memcpy(peer.id.pub_key,peers[0].key,32);
  Sensor *client=&peer;
  string packet=string(5,'\0')+text+string(3,'\0');
  packet[4]=char((flags<<2)|1);
  const uint8_t *data=reinterpret_cast<const uint8_t*>(packet.data());
  size_t len=packet.size();
  // SENSOR
}
void testActivity() {
  char frame[site::BatFrameSize];
  assert(site::encodeBatActivity(1,1800000000,3805,frame,sizeof frame));
  sensorFrame(frame,3);  // group or another payload
  sensorFrame(frame,2,7);  // wrong role
  sensorFrame(frame,2,1,true);
  sensorFrame(frame,2,1,false,TXT_TYPE_CLI_DATA);
  sensorFrame(frame,2,1,false,TXT_TYPE_CLI_COMMAND);
  sensorFrame(frame,2,1,false,TXT_TYPE_PLAIN,false);
  sensorFrame(string(frame)+'\0'+"junk");
  sensorFrame("BA1,1,1800000000,0,");
  assert(!received && !journal[0].count && !journal[0].high);
  failWrite=true; sensorFrame(frame); failWrite=false;
  assert(!received && !journal[0].count && !journal[0].high);
  sensorFrame(frame);
  sensorFrame("TN1,2,1800000001,H,U,0,0");
  assert(received==2 && journal[0].count==2 && !journal[0].lastState);
  expectedBearer=string("Bearer ")+cfg.token;
  proof="STORED bench.01 2"; // stale receipt cannot release the first event
  sitePoll(); assert(uploading); runUpload(); assert(journal[0].count==2);
  ready=false; journal[0]={}; trapGatewayBegin();
  assert(ready && journal[0].count==2 && journal[0].events[0].kind==site::BatActivity);
  sensorFrame(frame);
  assert(duplicates==1 && received==2 && journal[0].count==2);
  proof="STORED bench.01 1";
  sitePoll(); assert(uploading); runUpload(); assert(journal[0].count==1);
  assert(journal[0].events[0].kind==trapbridge::HEARTBEAT);
  retryAt[0]=millis(); proof="STORED bench.01 2";
  sitePoll(); assert(uploading); runUpload();
  assert(delivered==2 && !journal[0].count && posts==4);
}
struct RadioAdmin {
  bool shared_login=false;
  bool isAdmin() const { return true; }
  struct { uint8_t pub_key[32]={7}; } id;
};
void handleCommand(uint32_t, char *command, char *reply) {
  assert(!strcmp(command,"clock"));
  strcpy(reply,"mock UTC");
}
void radioFrame(char *command, char *reply, uint8_t flags) {
  RadioAdmin peer;
  RadioAdmin *client=&peer;
  bool is_retry=false, region_load_active=false;
  uint32_t sender_timestamp=1;
  // DISPATCH
}
string adminCommand(string command, uint8_t flags=TXT_TYPE_CLI_DATA) {
  char reply[160]={};
  radioFrame(command.data(),reply,flags);
  return reply;
}
string usbCommand(string command) {
  char reply[160]={};
  siteCommand(command.data(),reply,sizeof reply);
  return reply;
}
void testTrial(bool permanent) {
  const string savedCfg=nv.at("cfg");
  const string original=permanent ? nv.at("j0") : "";
  const string key(64,'c');
  const string on="trial on "+key+" bench-bat01";
  const string off="trial off bench-bat01";
  const unsigned i=permanent ? 1 : 0;
  assert(cfg.count==i && !trialMode && laneCount()==i);
  assert(adminCommand("rx resources").find("RX heap=80000 min=71000 block=35000 fs=750000 nvs=133 stack=4400 io=0")==0);
  assert(usbCommand("site resources").find("SITE OK heap=")==0);
  assert(adminCommand("rx trial")=="RX trial=none");
  assert(usbCommand("site trial")=="SITE OK trial=none");
  assert(!nv.count("trial7"));
  assert(adminCommand("rx trial on "+key+" field").find("RX error")==0);
  assert(adminCommand("rx trial on "+string(64,'0')+" bench-bat01").find("RX error")==0);
  if (permanent) {
    string dup;
    for (int j=0;j<32;j++) dup+="ab";
    assert(adminCommand("rx trial on "+dup+" bench-bat01").find("RX error")==0);
  }
  assert(!nv.count("trial7"));
  window.active=true;
  assert(adminCommand("rx "+on).find("RX error")==0);
  window.active=false;
  failWrite=true;
  assert(adminCommand("rx "+on).find("RX error")==0);
  assert(!nv.count("trial7") && !trialMode);
  failWrite=false; failures=0;
  assert(usbCommand("site "+on)=="SITE OK trial=active id=bench-bat01 q=0 high=0");
  assert(laneCount()==i+1 && cfg.count==i && trialMode==TrialOn);
  assert(usbCommand("site begin").find("SITE ERR")==0 && !provisioning);
  assert(adminCommand("rx status").find("peers="+std::to_string(i+1)+" q=0")!=string::npos);
  string originalTrial=nv.at("trial7");
  assert(adminCommand("rx "+on).find("RX trial=active")==0 && nv.at("trial7")==originalTrial);
  assert(adminCommand("rx trial off bench-other").find("RX error")==0);
  const string frame="BA1,1,1800000000,3805";
  if (i==0) sensorFrame(frame);
  else trapGatewayReceive(peers[i].key,frame.c_str());
  assert(received==1 && journal[i].count==1 && journal[i].high==1);
  assert(adminCommand("rx "+off).find("queue not empty")!=string::npos);
  assert(nv.at("cfg")==savedCfg && !nv.count(slots[i]));
  auto reboot=[&](){
    ready=writable=false; trialMode=0; journal[i]={}; peers[i]={}; failures=0;
    trapGatewayBegin();
  };
  reboot();
  assert(ready && laneCount()==i+1 && journal[i].count==1);
  assert(adminCommand("ab|rx trial")=="ab|RX trial=active id=bench-bat01 q=1 high=1");
  expectedBearer=string("Bearer ")+cfg.token;
  proof="STORED bench-bat01 1";
  sitePoll(); assert(uploading);
  assert(adminCommand("rx "+off).find("RX error")==0);
  failWrite=true; runUpload(); failWrite=false;
  assert(journal[i].count==1 && failures==1);
  reboot();
  assert(ready && journal[i].count==1);
  sitePoll(); assert(uploading); runUpload();
  assert(journal[i].count==0 && delivered==1);
  assert(adminCommand("rx "+off)=="RX trial=paused id=bench-bat01 q=0 high=1");
  uint8_t known[32]; memset(known,0xcc,32);
  trapGatewayReceive(known,frame.c_str());
  assert(rejected==1 && laneCount()==i && cfg.count==i);
  reboot();
  assert(ready && trialMode==TrialPaused && laneCount()==i);
  assert(adminCommand("rx trial on "+string(64,'d')+" bench-bat01").find("RX error")==0);
  assert(adminCommand("rx trial on "+key+" bench-another").find("RX error")==0);
  assert(adminCommand("rx "+on)=="RX trial=active id=bench-bat01 q=0 high=1");
  trapGatewayReceive(known,frame.c_str());
  assert(duplicates==1 && journal[i].count==0);
  assert(usbCommand("site "+off).find("SITE OK trial=paused")==0);
  assert(!nv.count(slots[i]) && nv.at("cfg")==savedCfg);
  if (permanent) assert(nv.at("j0")==original);
  nv["trial7"]="invalid";
  reboot();
  assert(!ready && !writable);
}
int main() {
  string mode,fingerprint,line;
  std::getline(std::cin,mode); std::getline(std::cin,proof);
  std::getline(std::cin,expectedCA); std::getline(std::cin,fingerprint);
  std::replace(expectedCA.begin(),expectedCA.end(),'|','\n');
  trapGatewayBegin();
  assert(adminCommand("clock")=="mock UTC");
  assert(adminCommand("rx status")=="D5-01-r7 USB setup required");
  assert(adminCommand("ab|rx status")=="ab|D5-01-r7 USB setup required");
  assert(adminCommand("rx status",TXT_TYPE_CLI_COMMAND)=="D5-01-r7 USB setup required");
  while (std::getline(std::cin,line)) {
    if (line.empty()) continue;
    char reply[160]={};
    bool commit=line.rfind("site commit",0)==0;
    siteCommand(line.data(),reply,sizeof reply);
    assert(!strncmp(reply,"SITE OK",7));
    if (commit) break;
  }
  assert(saved); saved=false; trapGatewayBegin(); assert(ready);
  assert(cfg.count==((mode=="unbound" || mode=="trial") ? 0 : 1));
  bool queued=mode=="queued";
  if (queued) {
    trapGatewayReceive(peers[0].key,"TN1,1,1777777777,S,S,3400,0");
    assert(journal[0].count==1);
  }
  const auto original=nv;
  string status;
  while (std::getline(std::cin,line)) {
    status=adminCommand(line);
    if (line=="rx test") {
      sitePoll(); assert(notified && uploading); runUpload(); assert(!uploading);
    }
  }
  assert(posts==1 && nv==original && string(cfg.host)=="192.168.1.10");
  string action=queued ? "rx move " : "rx apply ";
  const size_t pos=status.find(action);
  if (mode=="wrong") {
    assert(status.find("failed")!=string::npos && pos==string::npos);
    adminCommand("rx apply 12345678");
    assert(nv==original && string(cfg.host)=="192.168.1.10");
  } else {
    assert(pos!=string::npos && status.find(fingerprint)!=string::npos);
    string code=status.substr(pos+action.size(),8);
    if (queued) {
      adminCommand("rx apply "+code);
      assert(nv==original && string(cfg.host)=="192.168.1.10");
    }
    failWrite=mode=="write-failure";
    string reply=adminCommand(action+code);
    if (failWrite) {
      assert(reply.find("save failed")!=string::npos && nv==original);
      assert(string(cfg.host)=="192.168.1.10"); return 0;
    }
    assert(reply.find("RX saved")==0);
    assert(string(cfg.host)=="192.168.1.11" && cfg.port==8872 && cfg.ca==expectedCA);
    assert(nv["cfg"]==string((char*)&cfg,sizeof cfg));
    if (queued) assert(nv["j0"]==original.at("j0") && journal[0].count==1);
    if (mode=="activity") testActivity();
    if (mode=="trial" || mode=="mixed") testTrial(mode=="mixed");
  }
}
"""


if __name__ == "__main__":
    unittest.main()
