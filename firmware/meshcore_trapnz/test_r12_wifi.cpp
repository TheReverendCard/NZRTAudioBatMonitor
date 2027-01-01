// SPDX-License-Identifier: GPL-3.0-only
// Exercise both actual Wi-Fi headers with in-memory board, NVS and web doubles.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "ReceiverChange.h"
#include "LineStore.h"
using namespace site;
using String=std::string;
static Config cfg={}, draft={}, disk={}, original={};
static Maintenance window={};
static ReceiverChange change={};
static bool ready=true, uploading=false, provisioning=false, saved=false, bootClockPending=false;
static int worker=1,mutex=1,lastCheck=0,joins=0,challenge=0,association=0,proof=200;
static uint32_t tick=0;
static unsigned failures=0,writes=0,signals=0,boots=0;
uint32_t millis() { return tick; }
struct Guard { Guard() {} };
enum { WIFI_OFF, WIFI_AP, ESP_RST_SW=5, GOOD, BAD, HTTP_GET, HTTP_POST };
static int reason=ESP_RST_SW;
int esp_reset_reason() { return reason; }
void xTaskNotifyGive(int) { ++signals; }
void esp_fill_random(void *out,size_t n) { memset(out,0x2c,n); }
struct { void restart() { ++boots; } } ESP;
struct {
  int state=WIFI_OFF;
  struct Address { String toString() const { return "192.168.4.1"; } };
  void mode(int m) { state=m; }
  int getMode() { return state; }
  Address softAPIP() { return {}; }
} WiFi;
namespace line {
  bool active=true;
  unsigned count=0,recovered=0;
  struct { bool state; } stage={};
  unsigned pending() { return count; }
  bool online() { return active; }
}
static bool failSave=false, mismatch=false, failRead=false;
bool saveItem(const char *key,const Config &value) {
  assert(!strcmp(key,"cfg"));
  ++writes;
  if (failSave) return false;
  memcpy(&disk,&value,sizeof value);
  return true;
}
int loadItem(const char *key,Config &value) {
  assert(!strcmp(key,"cfg"));
  if (failRead || (mismatch && writes==1)) return BAD;
  memcpy(&value,&disk,sizeof value);
  return GOOD;
}
const char name[]="test_2% network", password[]="simulated &+ only";
int connectSite(const char *s,const char *p) {
  assert(!WiFi.state && !window.active && uploading && change.checkOnly);
  assert(!strcmp(s,name) && !strcmp(p,password));
  assert(!memcmp(&cfg,&original,sizeof cfg) && !writes);
  ++joins;
  return association;
}
int proveReceiver(char *,char *) {
  assert(!strcmp(change.host,original.host) && change.port==original.port);
  assert(!strcmp(change.ca,original.ca) && change.phase==ReceiverChange::PROBE);
  ++challenge;
  return proof;
}
#define RTC_NOINIT_ATTR
#define ARDUINO_ARCH_ESP32
#include "R12Wifi.h"
bool siteWifiSubmit(const char *s,size_t sn,const char *p,size_t pn) {
  return wifi12::submit(s,sn,p,pn);
}
const char *siteUploadPassword() { return "test-upload"; }
struct Param {
  String v;
  const String &value() const { return v; }
};
struct AsyncWebServerRequest {
  bool login=true,asked=false;
  String uri="/wifi",ap="192.168.4.1",origin="http://192.168.4.1";
  Param token={""},ssid={name},secret={password};
  int code=0;
  String body;
  size_t fields=3;
  bool noStore=false;
  const String &host() const { return ap; }
  const String &url() const { return uri; }
  bool hasHeader(const char *) const { return !origin.empty(); }
  const String &header(const char *) const { return origin; }
  bool authenticate(const char *u,const char *p) const {
    assert(!strcmp(u,"update") && !strcmp(p,siteUploadPassword())); return login;
  }
  void requestAuthentication() { asked=true; }
  AsyncWebServerRequest *beginResponse(int c,const char *,const char *b) {
    code=c; body=b; return this;
  }
  void addHeader(const char *k,const char *v) {
    if (!strcmp(k,"Cache-Control")) noStore=!strcmp(v,"no-store");
  }
  void send(AsyncWebServerRequest *) {
    assert(noStore && body.find(password)==String::npos && body.find(name)==String::npos);
  }
  size_t params() const { return fields; }
  size_t contentLength() const { return 108; }
  String contentType() const { return "application/x-www-form-urlencoded"; }
  const Param *getParam(const char *k,bool post) const {
    assert(post); return *k=='s'?&ssid:*k=='p'?&secret:&token;
  }
};
struct AsyncWebServer {
  unsigned handlers=0;
  void on(const char *s,int,void (*)(AsyncWebServerRequest*)) {
    assert(!strcmp(s,"/wifi")); ++handlers;
  }
};
#include "R12WifiWeb.h"

void reset() {
  memcpy(&cfg,&original,sizeof cfg);
  memcpy(&disk,&original,sizeof disk);
  window={true,tick};
  WiFi.state=WIFI_AP;
  failures=writes=signals=boots=0;
  lastCheck=joins=challenge=association=0;
  proof=200;
  reason=ESP_RST_SW;
  line::count=0;
  line::active=true;
  uploading=failSave=mismatch=failRead=false;
  wifi12::phase=wifi12::idle;
  wifi12::otaStarted=false;
  wifi12::result=0;
  wifi12::retained={};
  change.clear();
}
void stage() {
  assert(siteWifiSubmit(name,strlen(name),password,strlen(password)));
  assert(!siteWifiSubmit(name,strlen(name),password,strlen(password)));
  assert(!wifi12::otaChunk());
  tick+=1999;
  assert(wifi12::poll() && !boots && !writes);
  ++tick;
  assert(wifi12::poll() && boots==1 && !writes && !wifi12::candidate.ssid[0]);
  // Emulate an ESP software restart with only retention memory intact.
  wifi12::phase=wifi12::idle;
  window={};
  WiFi.state=WIFI_OFF;
}
String status() {
  char buf[100];
  wifi12::status(buf,sizeof buf);
  return buf;
}
void trial() {
  stage();
  wifi12::begin();
  assert(wifi12::phase==wifi12::testing && signals==1 && !wifi12::retained.tag);
  assert(wifi12::run() && !uploading && joins==1 && !wifi12::run());
  assert(!*wifi12::candidate.pass && !*draft.wifi && change.phase==ReceiverChange::IDLE);
}
int main() {
  original.version=Version;
  strcpy(original.ssid,"old-network");
  strcpy(original.wifi,"old-password");
  strcpy(original.host,"192.168.2.17");
  strcpy(original.ca,"-----BEGIN CERTIFICATE-----\nAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n-----END CERTIFICATE-----\n");
  strcpy(original.token,"mock token retained");
  original.port=8771;
  reset();
  assert(!siteWifiSubmit("x",1,"short",5));
  assert(!siteWifiSubmit("bad\n",4,password,strlen(password)));
  assert(!siteWifiSubmit(name,strlen(name),"bad\0test",8));
  assert(!siteWifiSubmit(name,33,password,strlen(password)));
  assert(!siteWifiSubmit(name,strlen(name),password,64));
  line::count=1;
  assert(!siteWifiSubmit(name,strlen(name),password,strlen(password)));
  line::count=0; line::active=false;
  assert(!siteWifiSubmit(name,strlen(name),password,strlen(password)));
  line::active=true; tick+=600000;
  assert(!siteWifiSubmit(name,strlen(name),password,strlen(password)));
  reset();
  assert(wifi12::otaChunk() && !siteWifiSubmit(name,strlen(name),password,strlen(password)));
  reset(); stage(); reason=0; wifi12::begin(); // external power loss
  assert(!signals && !writes && !wifi12::retained.tag);
  reset(); stage(); wifi12::retained.pair.pass[0]^=1; wifi12::begin();
  assert(!signals && !writes);
  reset(); stage(); ++cfg.port; wifi12::begin(); // receiver binding changed
  assert(!signals && !writes);
  reset(); stage(); wifi12::begin();
  assert(signals==1 && uploading && !wifi12::retained.tag);
  wifi12::phase=wifi12::idle; uploading=false; change.clear(); wifi12::begin();
  assert(signals==1 && !uploading && !writes); // interrupted trial cannot loop
  reset(); association=-102; trial();
  assert(!writes && !challenge && status()=="RX wifi=unchanged result=-102");
  reset(); proof=-107; trial();
  assert(!writes && challenge==1 && status()=="RX wifi=unchanged result=-107");
  reset(); failRead=true; trial();
  assert(!writes && status()=="RX wifi=verify-storage result=-108");
  reset(); failSave=true; trial();
  assert(writes==1 && !memcmp(&disk,&original,sizeof disk) && failures==1);
  reset(); mismatch=true; trial();
  assert(writes==2 && !memcmp(&disk,&original,sizeof disk) && failures==1);
  tick=0xffffff00u; reset(); trial();
  assert(writes==1 && !failures && lastCheck==200 && status()=="RX wifi=verified result=200");
  assert(!strcmp(cfg.ssid,name) && !strcmp(cfg.wifi,password));
  assert(!memcmp(&disk,&cfg,sizeof cfg));
  memcpy(disk.ssid,original.ssid,sizeof disk.ssid);
  memcpy(disk.wifi,original.wifi,sizeof disk.wifi);
  assert(!memcmp(&disk,&original,sizeof disk));
  reset();
  AsyncWebServer server;
  wifi12web::mount(&server);
  assert(server.handlers==2);
  AsyncWebServerRequest req;
  req.fields=0; req.login=false;
  wifi12web::form(&req); assert(req.asked && !req.code);
  req.login=true; wifi12web::form(&req);
  assert(req.code==200 && req.body.find(wifi12web::nonce)!=String::npos);
  req.fields=3;
  wifi12web::submit(&req); assert(req.code==403);
  req.token.v=wifi12web::nonce;
  req.origin="http://other.invalid";
  wifi12web::submit(&req); assert(req.code==403);
  req.origin.clear(); req.ap="other.invalid";
  wifi12web::submit(&req); assert(req.code==403);
  req.ap="192.168.4.1"; WiFi.state=WIFI_OFF;
  wifi12web::submit(&req); assert(req.code==403);
  WiFi.state=WIFI_AP; req.fields=4;
  wifi12web::submit(&req); assert(req.code==400);
  req.fields=3; req.login=req.asked=false;
  wifi12web::submit(&req); assert(req.asked && wifi12::phase==wifi12::idle);
  req.login=true; wifi12web::submit(&req);
  assert(req.code==202 && !writes && !joins && !signals);
  wifi12web::submit(&req); assert(req.code==409);
  puts("r12 Wi-Fi maintenance, challenge, interruption and readback checks passed");
}
