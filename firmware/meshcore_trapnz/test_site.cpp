// SPDX-License-Identifier: GPL-3.0-only
#include "ReceiverChange.h"
#include "BatActivity.h"
#include "test_line.h"
#include "test_line_store.h"
#include <cassert>
#include <string>
using namespace site;

static bool apply(Config &c, std::string cmd) {
  assert(cmd.size()+5<=158);
  return stage(c,&cmd[0]);
}

static void testBatActivity() {
  char frame[BatFrameSize], body[320];
  Event e={};
  assert(encodeBatActivity(UINT32_MAX,2145916799,6000,frame,sizeof frame));
  assert(!strcmp(frame,"BA1,4294967295,2145916799,6000"));
  assert(parseField(frame,e) && e.seq==UINT32_MAX && e.mv==6000);
  assert(!encodeBatActivity(UINT32_MAX,2145916799,6000,frame,sizeof frame-1) && !frame[0]);
  assert(!encodeBatActivity(1,1798700000,0,nullptr,0));
  assert(!encodeBatActivity(0,1798700000,3400,frame,sizeof frame));
  assert(!encodeBatActivity(1,1798700000,65536,frame,sizeof frame));
  for (const char *bad: {"BA1,", "BA1,1", "BA1,1,1798700000", "BA1,1,1798700000,",
                         "BA1,01,1798700000,0", "BA1,4294967296,1798700000,0",
                         "BA1,0,1798700000,0", "BA1,1,1704067199,0", "BA1,1,2145916800,0",
                         "BA1,1,1798700000,999", "BA1,1,1798700000,6001",
                         "BA1,1,1798700000,-1", "BA1,1,1798700000,00",
                         "BA1,1,1798700000,0,1", "BA1,1,1798700000,0\n",
                         "BA1,1,1798700000,H,U,0,0", "TN1,1,1798700000,A,U,0,0"}) {
    assert(!parseField(bad,e));
  }
  assert(encodeBatActivity(13,1798700000,3805,frame,sizeof frame));
  assert(!strcmp(frame,"BA1,13,1798700000,3805"));
  assert(!trapbridge::parse(frame,e)); // Trap.NZ never interprets BA1
  assert(parseField(frame,e) && e.kind==BatActivity && !e.state && !e.bait);
  assert(!trapbridge::payload(e,"bat.1",body,sizeof body));
  assert(!fieldPayload(e,"bad/id",body,sizeof body));
  assert(!fieldPayload(e,"bat.1",body,16));
  assert(fieldPayload(e,"bat.1",body,sizeof body));
  assert(!strcmp(body,"{\"sensor_id\":\"bat.1\",\"date\":\"2026-12-31T06:53:20Z\","
                      "\"event\":\"BatActivity\",\"network\":\"MeshCore\",\"sequence\":13,"
                      "\"battery_voltage\":3.805}"));
  e.state=1;
  assert(!fieldPayload(e,"bat.1",body,sizeof body));
  e.state=0; e.bait=1;
  assert(!fieldPayload(e,"bat.1",body,sizeof body));
  assert(parseField("BA1,14,1704067200,0",e) && fieldPayload(e,"bat.1",body,sizeof body));
  assert(!strcmp(body,"{\"sensor_id\":\"bat.1\",\"date\":\"2024-01-01T00:00:00Z\","
                      "\"event\":\"BatActivity\",\"network\":\"MeshCore\",\"sequence\":14}"));
  assert(parseField("TN1,15,1798700000,H,U,0,0",e) && e.kind==HEARTBEAT);
  char original[320];
  assert(fieldPayload(e,"bat.1",body,sizeof body) &&
         trapbridge::payload(e,"bat.1",original,sizeof original) && !strcmp(body,original));
}

int main() {
  testLineStore();
  linepolicy::testHeartbeatSpans();
  linepolicy::testRelayWindows();
  testBatActivity();
  Maintenance window={};
  assert(!window.chunk(1) && !window.expired(600000));
  window.active=true;
  window.last=UINT32_MAX-1000;
  assert(window.chunk(1000));
  assert(!window.expired(600999) && window.expired(601000));
  assert(!window.chunk(601001));
  assert(privateIP("192.168.1.2") && privateIP("10.0.0.1") && privateIP("172.31.255.255"));
  assert(!privateIP("172.32.0.1") && !privateIP("192.168.0.1234") && !privateIP("10.3.2"));
  assert(!privateIP("10.0.0.01") && !privateIP("10.0.0.1/") && !privateIP("0.0.0.0"));
  Config c={};
  c.version=Version;
  Peer peers[MaxSensors];
  assert(!valid(c,peers));
  assert(apply(c,"ssid 54657374") && !strcmp(c.ssid,"Test"));
  assert(apply(c,"wifi "+std::string(126,'3')));
  assert(apply(c,"host 192.168.1.9 8771"));
  assert(apply(c,"token "+std::string(64,'1')));
  // Framing only. Provisioning validates the real certificate and TLS verifies the chain.
  assert(apply(c,"ca 2d2d2d2d2d424547494e2043455254494649434154452d2d2d2d2d0a"));
  assert(apply(c,"ca "+std::string(80,'4')));
  assert(apply(c,"ca 0a2d2d2d2d2d454e442043455254494649434154452d2d2d2d2d0a"));
  assert(valid(c,peers)); // explicit receiver-only commit, no sensor authority
  Config empty=c;
  assert(apply(c,"peer "+std::string(64,'b')+" sensor_1"));
  assert(compatible(empty,c) && !compatible(c,empty));
  assert(valid(c,peers));
  Config next=c;
  assert(apply(next,"peer "+std::string(64,'c')+" sensor_2"));
  assert(valid(next,peers) && compatible(c,next) && !compatible(next,c));
  next.port++;
  assert(!compatible(c,next));
  next=c;
  next.devices[0].id[0]='x';
  assert(!compatible(c,next));
  next=c;
  assert(apply(next,"peer "+std::string(64,'c')+" sensor_1") && !valid(next,peers));
  next=c;
  assert(!apply(next,"peer "+std::string(64,'c')+" x/y"));
  assert(!apply(next,"ca "+std::string(122,'4')));
  assert(!apply(next,"ca 00"));
  assert(!apply(next,"ca 0"));
  assert(!apply(next,"ca gg"));
  assert(!apply(next,"ssid 3131"));
  assert(!apply(next,"host 10.0.0.1 80"));
  assert(valid(c,peers));
  Journal j;
  initialise(j,peers[0],false);
  Event e;
  assert(parse("TN1,12,1798700000,X,X,3850,0",e) && append(j,e)==ACCEPTED);
  assert(parse("TN1,11,1798699999,S,S,3850,0",e) && append(j,e)==ACCEPTED);
  const char msg[]="STORED sensor_1 12";
  const size_t n=sizeof msg-1;
  assert(!acceptReceipt(j,12,201,nullptr,0));
  assert(!acceptReceipt(j,12,409,msg,n));
  assert(!acceptReceipt(j,12,201,msg,n-1));
  assert(!acceptReceipt(j,12,200,msg,n+1));
  assert(!acceptReceipt(j,12,201,"STORED sensor_2 12",n));
  assert(!acceptReceipt(j,11,201,msg,n));
  assert(j.count==2);
  Journal staged=j;
  assert(acceptReceipt(staged,12,201,msg,n) && staged.count==1);
  // Lose the local flash write, restart from the old queue, and receive a replay receipt.
  assert(acceptReceipt(j,12,200,msg,n) && j.count==1);
  assert(!acceptReceipt(j,12,200,msg,n));
  assert(acceptReceipt(j,11,201,"STORED sensor_1 11",n));
  assert(!j.count && j.lastState==2 && j.high==12 && append(j,e)==DUPLICATE);
  ReceiverChange rx={};
  uint8_t admin[32]={1}, other[32]={2};
  const uint32_t t=UINT32_MAX-5000;
  assert(!rx.begin(admin,"8.8.8.8",8771,t));
  assert(!rx.begin(admin,"10.0.0.2",65536,t));
  assert(!rx.begin(admin,"10.0.0.2",0,t));
  assert(rx.begin(admin,"10.0.0.2",8771,t));
  assert(!rx.begin(other,"10.0.0.3",8771,t) && !rx.owned(other));
  assert(!rx.expired(t+599999u) && rx.expired(t+600000u));
  const std::string line(64,'A'), hash(64,'1');
  assert(!rx.addLine(1,"AAAA") && !rx.addLine(0,"A=\nA"));
  assert(!rx.addLine(0,"AA=A") && !rx.addLine(0,"A==="));
  assert(rx.addLine(0,line.c_str()) && rx.addLine(0,line.c_str()));
  assert(!rx.addLine(0,"AAAA") && !rx.addLine(0,std::string(64,'B').c_str()));
  assert(rx.addLine(1,"AA==") && !rx.addLine(2,"BBBB"));
  assert(rx.probe(c) && !rx.addLine(1,"AA=="));
  assert(!rx.permits(admin,"",false,0,t));
  rx.finishProbe(-107,"","",t+10000u);
  assert(rx.phase==ReceiverChange::FAILED && !rx.permits(admin,"",false,0,t+10000u));
  assert(rx.probe(c));
  rx.finishProbe(200,hash.c_str(),"abcd1234",t+11000u);
  assert(!rx.permits(other,"abcd1234",false,0,t+12000u));
  assert(!rx.permits(admin,"abcd1235",false,0,t+12000u));
  assert(!rx.permits(admin,"abcd1234",false,1,t+12000u));
  assert(!rx.permits(admin,"abcd1234",true,0,t+12000u));
  assert(rx.permits(admin,"abcd1234",true,1,t+12000u));
  assert(rx.permits(admin,"abcd1234",false,0,t+12000u));
  assert(!rx.permits(admin,"abcd1234",false,0,t+600000u));
  next=c;
  rx.copyEndpoint(next);
  assert(!strcmp(next.host,"10.0.0.2") && next.port==8771 && valid(next,peers));
  assert(!strcmp(next.token,c.token) && !strcmp(next.ssid,c.ssid) && !strcmp(next.wifi,c.wifi));
  assert(!memcmp(c.devices,next.devices,sizeof c.devices) && !compatible(c,next));
  rx.clear();
  assert(!rx.permits(admin,"abcd1234",false,0,t+12500u));
  assert(rx.begin(admin,c.host,c.port,t,true) && !rx.addLine(0,line.c_str()));
  assert(rx.probe(c) && !strcmp(rx.ca,c.ca));
  rx.finishProbe(200,hash.c_str(),"abcd1234",t+1);
  assert(!rx.permits(admin,"abcd1234",false,0,t+2));
  rx.clear();
  assert(rx.begin(admin,c.host,c.port,t));
  unsigned k=0;
  while (rx.addLine(k,line.c_str())) ++k;
  assert(k==26 && strlen(rx.ca)<sizeof rx.ca);
  assert(rx.probe(c));
  rx.finishProbe(200,hash.c_str(),"abcd1234",t+600001u);
  assert(rx.phase==ReceiverChange::IDLE);
  puts("D5-01 configuration, receiver change and receipt tests passed");
}
