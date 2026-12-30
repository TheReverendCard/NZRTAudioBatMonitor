# SPDX-License-Identifier: GPL-3.0-only
"""Linux host integration of the actual gateway with simulated ESP32 peripherals."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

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
                         "esp_system.h", "nvs.h", "mbedtls/md.h"):
                header = folder / name
                header.parent.mkdir(exist_ok=True)
                header.touch()
            # Drive the generated radio command handler and real siteAdmin together.
            mesh, _ = test_field_overlay.generate()
            dispatch = mesh[mesh.index("      if (is_retry)"):mesh.index("      int text_len")]
            exe = folder / "device"
            subprocess.run(["g++", "-std=c++17", "-I", tmp, "-I", str(Path(__file__).parent),
                            "-x", "c++", "-", "-lcrypto", "-o", str(exe)],
                           input=HARNESS.replace("// DISPATCH", dispatch), text=True, check=True, timeout=60)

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
            for mode in ("wrong", "good", "queued", "write-failure", "unbound"):
                with self.subTest(mode=mode):
                    key = b"0" * 64 if mode == "wrong" else token
                    proof = receiver.probe_proof(key, b"a5" * 16, ca, args.host, args.port)
                    steps = unbound if mode == "unbound" else usb
                    data = [mode, proof.decode(), ca.decode().replace("\n", "|"), fingerprint, *steps, *plan]
                    subprocess.run([str(exe)], input="\n".join(data) + "\n",
                                   text=True, check=True, timeout=10)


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
struct { void restart() { assert(false); } } ESP;
struct {
  void persistent(bool) {} bool mode(int) { return true; }
  void setAutoReconnect(bool) {} void begin(const char*,const char*) {}
  int status() { return WL_CONNECTED; }
} WiFi;

string expectedCA, proof;
int posts=0;
struct WiFiClient {
  size_t readBytes(char* out,size_t n) {
    assert(n==proof.size()); memcpy(out,proof.data(),n); return n;
  }
};
struct WiFiClientSecure: WiFiClient {
  void setCACert(const char* ca) { assert(ca==expectedCA); }
  void setHandshakeTimeout(int) {}
};
struct HTTPClient {
  WiFiClient stream;
  bool plain=false;
  void setReuse(bool) {} void setConnectTimeout(int) {} void setTimeout(int) {}
  void setFollowRedirects(int x) { assert(x==HTTPC_DISABLE_FOLLOW_REDIRECTS); }
  bool begin(WiFiClientSecure&,const string& url) {
    assert(url=="https://192.168.1.11:8872/mesh-check"); return true;
  }
  void addHeader(const string& name,const string& value) {
    assert(name=="Content-Type" && value=="text/plain"); plain=true;
  }
  int POST(uint8_t* data,size_t n) {
    assert(plain && n==32 && string((char*)data,n)=="a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5");
    ++posts; return 200;
  }
  int getSize() { return proof.size(); }
  WiFiClient* getStreamPtr() { return &stream; }
  void end() {}
};

#define time(arg) time_t(1800000000)
#include "SiteGateway.cpp"
#undef time

enum { TXT_TYPE_PLAIN=0, TXT_TYPE_CLI_DATA=1, TXT_TYPE_CLI_COMMAND=3 };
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
int main() {
  string mode,fingerprint,line;
  std::getline(std::cin,mode); std::getline(std::cin,proof);
  std::getline(std::cin,expectedCA); std::getline(std::cin,fingerprint);
  std::replace(expectedCA.begin(),expectedCA.end(),'|','\n');
  trapGatewayBegin();
  assert(adminCommand("clock")=="mock UTC");
  assert(adminCommand("rx status")=="D5-01-r5 USB setup required");
  assert(adminCommand("ab|rx status")=="ab|D5-01-r5 USB setup required");
  assert(adminCommand("rx status",TXT_TYPE_CLI_COMMAND)=="D5-01-r5 USB setup required");
  while (std::getline(std::cin,line)) {
    if (line.empty()) continue;
    char reply[160]={};
    bool commit=line.rfind("site commit",0)==0;
    siteCommand(line.data(),reply,sizeof reply);
    assert(!strncmp(reply,"SITE OK",7));
    if (commit) break;
  }
  assert(saved); saved=false; trapGatewayBegin(); assert(ready);
  assert(cfg.count==(mode=="unbound" ? 0 : 1));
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
  }
}
"""


if __name__ == "__main__":
    unittest.main()
