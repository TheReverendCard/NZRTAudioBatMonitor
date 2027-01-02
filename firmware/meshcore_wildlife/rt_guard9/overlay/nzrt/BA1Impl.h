// SPDX-License-Identifier: GPL-3.0-only
// Include once from examples/simple_repeater/main.cpp, on the repeater loop.
#pragma once
#include "BA1.h"
#include "BA1Gateway/BatActivity.h"
#include "WildlifeTime.h"
#include <esp_crc.h>
#include <nvs.h>
#include <stddef.h>
#include <string.h>

extern MyMesh the_mesh;
namespace BA1 {
namespace {
constexpr uint32_t magic=0x31414232u;
constexpr unsigned capacity=32;
constexpr char space[]="nzrt-ba1", key[]="queue1";
struct State {
  uint32_t tag, high, confirmed, utc[capacity];
  uint8_t self[32], peer[32];
  char id[49];
  uint8_t enabled, spare[2];
  uint32_t crc;
};
static_assert(sizeof(State)==260,"BA1 persistent format");
static_assert(PUB_KEY_SIZE==32 && PATH_HASH_SIZE==1,"Review MeshCore peer API");
State state={};
uint8_t shared[PUB_KEY_SIZE]={};
bool bound=false, fault=false, dirty=false, profileAtBoot=false;
uint32_t sentHead=0, due=0, attempts=0, accepted=0, refused=0, ignored=0,
         dropped=0, noClock=0, writes=0, submitted=0, routed=0, busy=0, committed=0;
bool waiting=false;
bool profile() {
  const auto p=the_mesh.getNodePrefs();
  return p->freq==917.375f && p->bw==62.5f && p->sf==7 && p->cr==5;
}
uint32_t checksum(const State& s) {
  return esp_crc32_le(0,reinterpret_cast<const uint8_t*>(&s),offsetof(State,crc));
}
uint32_t stamp(uint32_t seq) { return state.utc[(seq-1)%capacity]; }
bool sameUnit() { return !memcmp(state.self,the_mesh.self_id.pub_key,32); }
bool valid() {
  if (state.tag!=magic || state.crc!=checksum(state) || state.enabled>1 ||
      !sameUnit() || state.id[48] || !trapbridge::sensorId(state.id) ||
      !memcmp(state.self,state.peer,32) || state.high<state.confirmed ||
      state.high-state.confirmed>capacity) return false;
  uint32_t last=0;
  const uint32_t count=state.high<capacity?state.high:capacity;
  for (uint32_t i=count; i; --i) {
    const uint32_t seq=state.high-i+1, utc=stamp(seq);
    if (!site::validBatActivity(seq,utc,0) || utc<last) return false;
    last=utc;
  }
  return true;
}
bool preparePeer() {
  uint8_t any=0;
  for (uint8_t b:state.peer) any|=b;
  if (!any || !memcmp(state.peer,state.self,32)) return false;
  the_mesh.self_id.calcSharedSecret(shared,state.peer);
  any=0;
  for (uint8_t b:shared) any|=b;
  return any!=0;
}
void stop() {
  fault=true;
  Serial.println("NZRT BA1 stopped storage_or_identity_fault verify_before_restart");
}
// NVS replaces one blob. High water, ring, enabled flag and enrolment commit together.
// Any ambiguous write stops dispatch for this boot, even if readback might later work.
bool save() {
  if (fault) return false;
  state.crc=checksum(state);
  nvs_handle_t h;
  if (!valid() || nvs_open(space,NVS_READWRITE,&h)!=ESP_OK) { stop(); return false; }
  State readback={};
  size_t size=sizeof(readback);
  bool ok=nvs_set_blob(h,key,&state,sizeof state)==ESP_OK &&
          nvs_commit(h)==ESP_OK &&
          nvs_get_blob(h,key,&readback,&size)==ESP_OK && size==sizeof state &&
          !memcmp(&state,&readback,sizeof state);
  nvs_close(h);
  if (!ok) { stop(); return false; }
  dirty=false; committed=state.high; ++writes;
  return true;
}
bool bind(const char* spec) {
  const char* sep=strchr(spec,' ');
  if (bound || fault || !sep || sep-spec<1 || sep-spec>48 || strlen(sep+1)!=64) return false;
  State candidate={};
  memcpy(candidate.id,spec,sep-spec);
  if (!trapbridge::sensorId(candidate.id)) return false;
  for (unsigned i=0; i<32; ++i) {
    int a=trapbridge::hexDigit(sep[1+i*2]), b=trapbridge::hexDigit(sep[2+i*2]);
    if (a<0 || b<0) return false;
    candidate.peer[i]=uint8_t(16*a+b);
  }
  candidate.tag=magic;
  memcpy(candidate.self,the_mesh.self_id.pub_key,32);
  state=candidate;
  if (!preparePeer()) { state=State{}; return false; }
  bound=save();
  return bound;
}
}
void begin() {
  profileAtBoot=profile();
  nvs_handle_t h;
  esp_err_t result=nvs_open(space,NVS_READONLY,&h);
  if (result==ESP_ERR_NVS_NOT_FOUND) return; // no writes to unprovisioned monitors
  if (result!=ESP_OK) { stop(); return; }
  size_t size=sizeof state;
  result=nvs_get_blob(h,key,&state,&size);
  nvs_close(h);
  if (result!=ESP_OK || size!=sizeof state || !valid() || !preparePeer()) {
    stop(); return;
  }
  bound=true; committed=state.high;
  due=millis()+7500u; waiting=true;
}
void observe(uint32_t utc) {
  if (!bound || fault || !state.enabled) { ++ignored; return; }
  if (!site::validBatActivity(1,utc,0) || (state.high && utc<stamp(state.high))) {
    ++noClock; return;
  }
  if (state.high==UINT32_MAX || state.high-state.confirmed>=capacity) { ++dropped; return; }
  state.utc[state.high%capacity]=utc;
  ++state.high; ++accepted; dirty=true;
}
bool gateway(const uint8_t* hash) {
  return bound && !fault && sameUnit() && !memcmp(hash,state.peer,PATH_HASH_SIZE);
}
void copySecret(uint8_t* dest) { memcpy(dest,shared,PUB_KEY_SIZE); }
void receipt(const uint8_t* data,size_t len) {
  // Called only after successful MeshCore DM authentication against the pinned R1.
  if (!bound || fault || !sentHead || state.confirmed+1!=sentHead ||
      sentHead>committed || len<6 || data[4]!=0 || !sameUnit()) { ++refused; return; }
  char expected[80];
  int n=snprintf(expected,sizeof expected,"R8 STORED %s %lu",state.id,(unsigned long)sentHead);
  if (n<=0 || size_t(n)>=sizeof expected || len<size_t(n)+5 ||
      len-size_t(n)-5>15 || memcmp(data+5,expected,size_t(n))) { ++refused; return; }
  for (size_t i=5+size_t(n); i<len; ++i) if (data[i]) { ++refused; return; }
  state.confirmed=sentHead; sentHead=0; dirty=true; attempts=0;
  due=millis()+7500u; waiting=true;
}
void tick(bool quiet) {
  if (!bound || fault || !quiet) return;
  if (!sameUnit()) { stop(); return; }
  if (dirty) { save(); return; } // no radio launch on the same tick as flash
  if (!state.enabled || state.confirmed==state.high || !profileAtBoot || !profile() ||
      !WildlifeTime::valid()) return;
  const uint32_t now=millis();
  if (waiting && int32_t(now-due)<0) return;
  const uint32_t seq=state.confirmed+1;
  char text[site::BatFrameSize];
  if (!site::encodeBatActivity(seq,stamp(seq),0,text,sizeof text)) { stop(); return; }
  waiting=true;
  if (!the_mesh.sendBatActivity(state.peer,shared,text,attempts)) {
    ++busy; due=now+7500u; return;
  }
  sentHead=seq; ++submitted;
  if (attempts) ++routed;
  // One outstanding message. First direct, later encrypted routed retries.
  // Back off to one attempt per 15 minutes.
  const uint32_t pause[]={15000u,45000u,120000u,300000u,900000u};
  due=now+pause[attempts<4?attempts:4];
  if (attempts<UINT32_MAX) ++attempts;
}
void status(Print& out) {
  out.printf("NZRT BA1 bound=%u id=%s enabled=%u fault=%u nz_narrow=%u high=%lu "
      "stored=%lu pending=%lu committed=%lu dirty=%u sent_head=%lu attempts=%lu "
      "accepted=%lu ignored=%lu clock_reject=%lu full=%lu submitted=%lu busy=%lu "
      "bad_receipt=%lu writes=%lu routed=%lu\n",unsigned(bound),bound?state.id:"-",
      unsigned(bound&&!fault&&state.enabled),unsigned(fault),unsigned(profileAtBoot&&profile()),
      (unsigned long)state.high,(unsigned long)state.confirmed,
      (unsigned long)(state.high-state.confirmed),(unsigned long)committed,unsigned(dirty),
      (unsigned long)sentHead,(unsigned long)attempts,(unsigned long)accepted,
      (unsigned long)ignored,(unsigned long)noClock,(unsigned long)dropped,
      (unsigned long)submitted,(unsigned long)busy,(unsigned long)refused,(unsigned long)writes,(unsigned long)routed);
}
bool command(const char* line) {
  if (strncmp(line,"nzrt ba1",8) || (line[8] && line[8]!=' ')) return false;
  const char* cmd=line+8;
  if (*cmd==' ') ++cmd;
  if (!strcmp(cmd,"status") || !*cmd) { status(Serial); return true; }
  if (!strcmp(cmd,"history") && bound) {
    const uint32_t count=state.high<capacity?state.high:capacity;
    for (uint32_t i=count;i;--i) {
      const uint32_t seq=state.high-i+1;
      Serial.printf("NZRT BA1 seq=%lu utc=%lu gateway_stored=%u committed=%u\n",
          (unsigned long)seq,(unsigned long)stamp(seq),unsigned(seq<=state.confirmed),
          unsigned(seq<=committed));
    }
    return true;
  }
  if (!strcmp(cmd,"peer") && bound) {
    Serial.print("NZRT BA1 gateway_public=");
    for (auto b: state.peer) Serial.printf("%02x",unsigned(b));
    Serial.println("");
    return true;
  }
  bool ok=false;
  if (!strncmp(cmd,"bind ",5)) ok=bind(cmd+5);
  else if (bound && !fault && sameUnit()) {
    bool on=!strncmp(cmd,"on ",3) && !strcmp(cmd+3,state.id);
    if (!strcmp(cmd,"off") || (on && profileAtBoot && profile())) {
      if (state.enabled!=uint8_t(on)) { state.enabled=uint8_t(on); dirty=true; }
      ok=!dirty || save();
    }
  }
  if (!ok) Serial.println("NZRT BA1 refused check_binding_identity_profile_storage");
  status(Serial);
  return true;
}
}
