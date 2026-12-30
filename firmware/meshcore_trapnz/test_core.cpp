// SPDX-License-Identifier: GPL-3.0-only
#include "BridgeCore.h"
#include "BenchTransport.h"
#include <cassert>
#include <cstdio>
using namespace trapbridge;

static unsigned calls=0;
void trapGatewayReceive(const uint8_t *key,const char *text) {
  assert(key && key[31]==1);
  assert(!strcmp(text,"TN1,10,1796169602,S,S,0,0"));
  ++calls;
}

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

  assert(parse("TN1,10,1796169602,V,U,0,0",e));
  assert(payload(e,"bench",json,sizeof json) && strstr(json,"\"event\":\"Vibration\""));
  assert(!strstr(json,"\"status\"") && !strstr(json,"Sprung"));
  assert(!parse("TN1,10,1796169602,V,X,0,0",e));
  assert(!parse("TN1,10,1796169602,V,U,0,1",e));

  const char *a="0000000000000000000000000000000000000000000000000000000000000001";
  const char *b="0000000000000000000000000000000000000000000000000000000000000002";
  Peer peers[MaxSensors]={};
  Binding cfg[]={{a,"test.a"},{a,"test.b"}};
  assert(!configure(peers,cfg,2));
  cfg[1]={b,"test.a"};
  assert(!configure(peers,cfg,2));
  cfg[1]={"","test.b"};
  assert(!configure(peers,cfg,2));
  cfg[1]={b,"test.b"};
  assert(configure(peers,cfg,2));
  assert(lookup(peers,2,peers[1].key)==1);
  uint8_t stranger[32]={};
  assert(lookup(peers,2,stranger)<0);
  assert(!configure(peers,cfg,MaxSensors+1));

  uint8_t packet[96]={};
  const char *text="TN1,10,1796169602,S,S,0,0";
  memcpy(packet+5,text,strlen(text));
  receivePlain(peers[0].key,packet,sizeof packet);
  receivePlain(peers[0].key,packet,5);
  packet[14]=0;
  receivePlain(peers[0].key,packet,sizeof packet);
  memset(packet+9,'x',sizeof packet-9);
  receivePlain(peers[0].key,packet,sizeof packet);
  assert(calls==1);

  Journal j, other;
  initialise(j,peers[0],false);
  initialise(other,peers[1],false);
  assert(matches(j,peers[0],false));
  assert(!matches(j,peers[1],false) && !matches(j,peers[0],true));
  assert(parse(text,e) && append(j,e)==ACCEPTED && append(other,e)==ACCEPTED);
  ++e.seq; --e.utc;
  assert(append(j,e)==OUT_OF_ORDER_TIME);
  assert(parse("TN1,12,1796169604,S,S,0,0",e) && append(j,e)==ACCEPTED);
  assert(parse("TN1,11,1796169603,X,X,3750,0",e) && append(j,e)==ACCEPTED);
  assert(j.count==3 && j.high==12 && j.lastState==1 && j.late==4);
  assert(j.events[2].utc==1796169603 && j.events[2].state==2);
  assert(!startSubmission(j));
  Journal rebooted;
  memcpy(&rebooted,&j,sizeof j);
  assert(matches(rebooted,peers[0],false));
  assert(append(rebooted,e)==DUPLICATE);
  assert(parse("TN1,12,1796169604,S,S,0,0",e));
  assert(append(rebooted,e)==DUPLICATE && rebooted.count==3);
  while (j.count<Capacity) {
    ++e.seq; ++e.utc;
    assert(append(j,e)==ACCEPTED);
  }
  ++e.seq; ++e.utc;
  assert(j.count==32 && append(j,e)==FULL && j.high==e.seq-1);
  assert(other.count==1 && other.high==10);
  e.seq=200;
  assert(append(other,e)==ACCEPTED);
  e.seq=136;
  assert(append(other,e)==TOO_OLD);
  e.seq=137;
  assert(append(other,e)==ACCEPTED && append(other,e)==DUPLICATE);

  initialise(j,peers[0],true);
  initialise(other,peers[1],true);
  assert(parse(text,e) && append(j,e)==ACCEPTED && append(other,e)==ACCEPTED);
  assert(startSubmission(j));
  memcpy(&rebooted,&j,sizeof j);
  assert(!startSubmission(rebooted) && rebooted.phase==IN_FLIGHT);
  finish(j,-1);
  assert(j.count==1 && j.phase==NEEDS_REVIEW && !startSubmission(j));
  finish(j,201);
  assert(j.count==1);
  assert(startSubmission(other));
  finish(other,201);
  assert(other.count==0 && other.phase==READY && append(other,e)==DUPLICATE);
  --e.seq;
  assert(append(other,e)==ACCEPTED);
  assert(!startSubmission(other) && other.phase==NEEDS_REVIEW);
  puts("Trap.NZ translator tests passed");
}
