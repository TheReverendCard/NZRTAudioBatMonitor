// SPDX-License-Identifier: GPL-3.0-only
#include "Arduino.h"
#include <cassert>
#include <cstring>
#include <vector>
#define PUB_KEY_SIZE 32
#define PATH_HASH_SIZE 1
struct MyMesh {
  struct Prefs { float freq=917.375f,bw=62.5f; int sf=7,cr=5; } p;
  struct Identity {
    uint8_t pub_key[32]={1};
    void calcSharedSecret(uint8_t* out,const uint8_t*) { memset(out,0x55,32); }
  } self_id;
  Prefs* getNodePrefs(){return &p;}
  std::vector<std::string> messages;
  bool busy=false;
  bool sendBatActivity(const uint8_t* dest,const uint8_t* secret,const char* text,uint8_t) {
    assert(dest[0]==0x22 && secret[0]==0x55);
    if (busy) return false;
    messages.emplace_back(text);return true;
  }
} the_mesh;
#include "../../overlay/nzrt/BA1Impl.h"
using namespace BA1;
constexpr uint32_t epoch=1800000000u;
void reboot() {
  BA1::state=State{}; bound=dirty=fault=waiting=false; due=attempts=sentHead=committed=0;
  nowMs=0; begin();
}
void deliver(const std::string& s,unsigned padding=0,uint8_t flags=0) {
  std::vector<uint8_t> data(5,0); data[4]=flags;
  data.insert(data.end(),s.begin(),s.end());
  data.resize(data.size()+padding);receipt(data.data(),data.size());
}
int main() {
  begin(); observe(epoch); tick(true);
  assert(!bound && !fault && nv.empty() && the_mesh.messages.empty());
  assert(!command("nzrt other") && !command("nzrt ba1fake"));
  assert(command("nzrt ba1 bind x 00") && !bound);
  const std::string bindCmd="nzrt ba1 bind v2-test "+std::string(64,'2');
  assert(command(bindCmd.c_str()) && bound && !state.enabled && commits==1);
  assert(command(bindCmd.c_str()) && commits==1);
  assert(command("nzrt ba1 on wrong") && !state.enabled);
  the_mesh.p.sf=9;command("nzrt ba1 on v2-test");assert(!state.enabled);
  the_mesh.p.sf=7;command("nzrt ba1 on v2-test");assert(state.enabled);
  uint8_t hash=0x22, wrong=0x23;
  assert(gateway(&hash) && !gateway(&wrong));
  observe(0); observe(epoch); observe(epoch-1); observe(epoch+1);
  tick(false); assert(dirty && committed==0 && noClock==2 && state.high==2 && commits==2);
  tick(true);assert(!dirty && committed==2 && commits==3 && the_mesh.messages.empty());
  WildlifeTime::synced=false; tick(true);assert(the_mesh.messages.empty());
  WildlifeTime::synced=true;the_mesh.busy=true; tick(true);
  assert(busy==1 && the_mesh.messages.empty());
  the_mesh.busy=false; nowMs=7500;tick(true);
  assert(the_mesh.messages.size()==1 && the_mesh.messages[0]=="BA1,1,1800000000,0");
  const std::string ack="R8 STORED v2-test 1";
  deliver("R8 STORED v2-test 2");deliver("R8 STORED v2-testX 1");
  deliver(ack,16);deliver(ack,0,4);deliver(ack+"X");deliver(ack+std::string(1,0)+"X");
  assert(refused==6 && !state.confirmed);
  nowMs+=14999;tick(true);assert(the_mesh.messages.size()==1);
  ++nowMs;tick(true);assert(the_mesh.messages.size()==2 && the_mesh.messages[1]==the_mesh.messages[0]);
  deliver(ack,8); assert(state.confirmed==1 && dirty);
  reboot();assert(!state.confirmed && state.high==2 && state.enabled);
  nowMs=8000;tick(true);assert(the_mesh.messages.back()==the_mesh.messages[0]);
  deliver(ack);tick(true);assert(state.confirmed==1 && !dirty);
  reboot();assert(state.confirmed==1 && state.high==2);
  nowMs=8000; tick(true);assert(the_mesh.messages.back()=="BA1,2,1800000001,0");
  deliver("R8 STORED v2-test 2");tick(true);
  for(unsigned i=0;i<33;++i) observe(epoch+10+i);
  assert(dropped==1 && state.high==34 && stamp(3)==epoch+10 && stamp(34)==epoch+41);
  command("nzrt ba1 off"); reboot();nowMs=8000;tick(true);
  assert(!state.enabled && !sentHead && state.high==34 && state.confirmed==2);
  command("nzrt ba1 on v2-test"); tick(true);
  assert(sentHead==3 && the_mesh.messages.back()=="BA1,3,1800000010,0");
  deliver("R8 STORED v2-test 3");failedCommit=true;tick(true);assert(fault);
  failedCommit=false;reboot(); assert(!fault && state.confirmed==2);
  the_mesh.self_id.pub_key[0]^=1;reboot();assert(fault && !bound);
  the_mesh.self_id.pub_key[0]^=1;reboot();assert(bound && !fault);
  damagedWrite=true;command("nzrt ba1 off");assert(fault);
  reboot();assert(fault && !bound);
  std::puts("BA1 tests passed: opt-in, profile, time, persistence, replay, receipts, ring, faults.");
}
