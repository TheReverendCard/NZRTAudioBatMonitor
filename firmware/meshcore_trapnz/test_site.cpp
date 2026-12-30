// SPDX-License-Identifier: GPL-3.0-only
#include "SiteCore.h"
#include <cassert>
#include <string>
using namespace site;

static bool apply(Config &c, std::string cmd) {
  assert(cmd.size()+5<=158);
  return stage(c,&cmd[0]);
}

int main() {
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
  assert(apply(c,"peer "+std::string(64,'b')+" sensor_1"));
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
  puts("D5-01 configuration and receipt tests passed");
}
