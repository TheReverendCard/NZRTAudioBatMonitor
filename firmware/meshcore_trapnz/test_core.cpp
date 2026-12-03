// SPDX-License-Identifier: GPL-3.0-only
#include "BridgeCore.h"
#include <cassert>
#include <cstdio>
using namespace trapbridge;

int main() {
  Event e={};
  char json[300];
  assert(parse("TN1,7,1796169600,X,X,3750,0",e));
  assert(payload(e,"bench.01",json,sizeof json));
  assert(!strcmp(json,"{\"sensor_id\":\"bench.01\",\"date\":\"2026-12-02T00:00:00Z\","
    "\"event\":\"Sprung\",\"network\":\"MeshCore\",\"sequence\":7,\"status\":\"Sprung\",\"battery_voltage\":3.750}"));
  assert(!payload(e,"bad\"id",json,sizeof json));
  assert(!payload(e,"bench",json,5));
  assert(parse("TN1,8,1796169601,H,U,0,0",e));
  assert(payload(e,"bench",json,sizeof json));
  assert(!strstr(json,"\"status\"") && !strstr(json,"battery_voltage"));
  assert(parse("TN1,9,1796169602,B,U,3000,0",e));
  assert(payload(e,"bench",json,sizeof json) && strstr(json,"\"bait_level\":0"));
  assert(parse("TN1,10,1796169602,S,S,0,0",e));
  assert(payload(e,"bench",json,sizeof json) && strstr(json,"\"status\":\"Set\""));
  const char* invalid[]={
    "hello", "TN2,7,1796169600,X,X,0,0", "TN1,0,1796169600,X,X,0,0",
    "TN1,4294967296,1796169600,X,X,0,0", "TN1,7,1,X,X,0,0",
    "TN1,7,1796169600,H,U,+3500,0", "TN1,7,1796169600,H,U,0,0,extra",
    "TN1,7,1796169600,X,S,0,0", "TN1,7,1796169600,B,U,0,101",
    "TN1,7,1796169600,H,U,0,1", "TN1,7,1796169600,S,S,999,0"};
  for (const char* s : invalid) {
    assert(!parse(s,e));
  }
  Journal j={}; j.magic=Magic;
  assert(parse("TN1,10,1796169602,S,S,0,0",e));
  assert(append(j,e)==ACCEPTED);
  assert(append(j,e)==DUPLICATE_OR_OLDER);
  ++e.seq; --e.utc;
  assert(append(j,e)==OUT_OF_ORDER_TIME);
  ++e.utc;
  for (int i=0;i<7;++i) {
    assert(append(j,e)==ACCEPTED); ++e.seq;
  }
  assert(append(j,e)==FULL && j.high==17 && j.count==8);
  j.phase=IN_FLIGHT;
  Journal rebooted;
  memcpy(&rebooted,&j,sizeof j);
  assert(rebooted.phase!=READY && rebooted.events[0].seq==10);
  finish(j,-1);
  assert(j.count==8 && j.phase==NEEDS_REVIEW);
  finish(j,201);
  assert(j.count==7 && j.phase==READY && j.events[0].seq==11);
  assert(append(j,e)==ACCEPTED && j.high==18);
  puts("Trap.NZ translator tests passed");
}
