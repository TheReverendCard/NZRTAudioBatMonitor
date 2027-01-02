// SPDX-License-Identifier: GPL-3.0-only
// Host tests only. Never transmit simulated messages on a live mesh.
#include "BA1Route.h"
#include "R8Types.h"
#include "test_line_store.h"
#include <cassert>
#include <string>

namespace {
using namespace r8;
using namespace linestore;
using line_tests::Disk;
using Pool=Store<Disk,MaxStations,Events,PerStation,Reserve>;
constexpr uint32_t utc=1798700000u;

void tank() {
  Tank gauge;
  const char *sample="TM1,B0010001,3,1056,1500,ok";
  const uint32_t start=UINT32_MAX-20000;
  char body[320], retry[320];
  assert(!gauge.fresh(start) && !gauge.accept(sample,false,start,utc));
  for (const char *bad:{"TM1,B0010001,3,1056,1500,ok\n","TM1,B0010001,3,0,0,ok",
                        "TM1,B0010001,3,0,-1,ok","TM1,B0010001,3,0,0,low",
                        "TM1,B0010001,0,1000,10,ok","TM1,B0010001,1,3001,-1,high",
                        "TM1,B0010001,4,2300,5001,ok","TM1,B0010001,4294967296,1000,10,ok",
                        "TM1,B0010001,003,1000,10,ok","TM1,b0010001,1,1000,0,ok"})
    assert(!gauge.accept(bad,true,start,utc));
  assert(gauge.accept(sample,true,start,0));
  assert(!gauge.prepare("tank-1",start,0,body,sizeof body));
  assert(!gauge.prepare("bad/id",start,utc,body,sizeof body));
  assert(gauge.prepare("tank-1",start+25000,utc+25,body,sizeof body));
  assert(!strcmp(body,"{\"event\":\"TankReading\",\"network\":\"MeshCore\","
                      "\"sensor_id\":\"tank-1\",\"boot\":\"B0010001\",\"sequence\":3,"
                      "\"date\":\"2026-12-31T06:53:20Z\",\"mv\":1056,\"depth_mm\":1500,\"status\":\"ok\"}"));
  assert(!gauge.accept(sample,true,start+30000,utc+30));
  assert(!gauge.accept("TM1,B0010001,2,1000,10,ok",true,start+30000,utc+30));
  assert(!gauge.prepare("tank-1",start+30000,utc+30,retry,12));
  assert(gauge.prepare("tank-1",start+119999,utc+365,retry,sizeof retry));
  assert(!strcmp(body,retry)); // retry must not refresh the sample
  assert(!gauge.prepare("tank-1",start+120000,utc+120,body,sizeof body));
  assert(!gauge.accept(sample,true,start+120001,utc+121));
  assert(gauge.accept("TM1,B0010001,4,0,-1,low",true,1,utc));
  const tankgw::Report old=gauge.value;
  assert(gauge.prepare("tank-1",1,utc,body,sizeof body));
  assert(strstr(body,"\"depth_mm\":-1,\"status\":\"low\""));
  assert(gauge.matches(old) && gauge.accept("TM1,B0010002,1,480,0,ok",true,2,utc+1));
  assert(!gauge.matches(old) && !gauge.accept("TM1,B0010001,5,480,0,ok",true,3,utc+2));
  assert(gauge.prepare("tank-1",3,utc+2,body,sizeof body));
  assert(strstr(body,"\"depth_mm\":0,\"status\":\"ok\""));
  Tank reboot;
  assert(!reboot.fresh(0)); // no replay of measurements from RAM
}

void receipts() {
  const char *msg="STORED tank-1 B0010001 3";
  const size_t n=strlen(msg);
  assert(receipt("tank-1","B0010001",3,201,msg,n));
  assert(receipt("tank-1","B0010001",3,200,msg,n));
  assert(!receipt("tank-1","B0010001",3,409,msg,n));
  assert(!receipt("tank-1","B0010002",3,201,msg,n));
  assert(!receipt("tank-1","B0010001",4,201,msg,n));
  assert(!receipt("tank-1","B0010001",3,201,msg,n+1));
  assert(!receipt("tank-1","B0010001",3,201,msg,n-1));
  assert(!receipt("tank-2","B0010001",3,201,msg,n));
  assert(!receipt("tank-1",nullptr,3,201,msg,n));
  assert(!receipt("tank-1","B0010001",3,201,nullptr,n));
  assert(receipt("r1",nullptr,3,201,"STORED r1 3",11));
}

void retryTiming() {
  Retry r;
  uint32_t now=UINT32_MAX-99;
  assert(r.open(now));
  for (unsigned interval:{30000u,60000u,120000u,240000u,480000u,900000u,900000u}) {
    r.fail(now);
    assert(!r.open(now+interval-1) && r.open(now+interval));
    assert(!due(now+interval-1,now+interval) && due(now+interval,now+interval));
    now+=interval;
  }
  r.fail(now);
  assert(!r.open(now));
  r.reset();
  assert(r.open(now));
  r.fail(now);
  assert(!r.open(now+29999) && r.open(now+30000));
}

void power() {
  Policy p={3600,3500,3200,"station-1","192.168.50.2"};
  assert(p.valid());
  Policy bad=p;
  bad.interval=299; assert(!bad.valid());
  bad.interval=86401; assert(!bad.valid());
  bad=p; bad.critical=3500; assert(!bad.valid());
  bad=p; bad.low=6001; assert(!bad.valid());
  bad=p; bad.critical=0; assert(!bad.valid());
  bad=p; strcpy(bad.ntp,"8.8.8.8"); assert(!bad.valid());
  bad=p; strcpy(bad.name,"a/b"); assert(!bad.valid());
  bad=p; bad.name[24]='X'; assert(!bad.valid());
  Battery b;
  auto change=[&](unsigned mv,Power next) {
    assert(!b.sample(p,mv) && !b.sample(p,mv) && b.sample(p,mv));
    assert(b.state==next && !b.sample(p,mv));
  };
  change(3800,P_NORMAL);
  assert(!b.sample(p,3000) && !b.sample(p,3800) && b.state==P_NORMAL);
  change(3500,P_LOW);
  assert(!b.sample(p,3599) && b.state==P_LOW);
  change(3200,P_CRITICAL);
  assert(!b.sample(p,3299) && b.state==P_CRITICAL);
  change(3300,P_LOW);
  change(3600,P_NORMAL);
  assert(!b.sample(p,0) && b.state==P_UNKNOWN && !strcmp(label(b.state),"unknown"));
  assert(batchDelay(P_NORMAL,true)==0 && batchDelay(P_NORMAL,false)==30000);
  assert(batchDelay(P_LOW,true)==300000 && batchDelay(P_LOW,false)==300000);
  assert(batchDelay(P_CRITICAL,true)==900000 && batchDelay(P_CRITICAL,false)==900000);
  p.low=p.critical=0;
  assert(p.valid() && !b.sample(p,3200) && b.state==P_UNKNOWN);
}

void identity(unsigned i,Byte *key,char *id) {
  key[0]=0x27; // all 256 share the same first byte
  put(key+30,i);
  snprintf(id,24,"sensor-%u",i);
}
void mixedOutage() {
  static_assert(MaxStations==256 && Events==8192 && PerStation==2048 && Reserve==512,
                "review this stress profile when changing the firmware configuration");
  constexpr unsigned firstBat=200, firstTank=254, reports=28;
  constexpr unsigned health=reports*firstTank;
  constexpr unsigned peak=Events-health-1;
  Disk disk(Pool::bytes);
  Byte key[32]={};
  char id[24], frame[80], reply[72];
  {
    Pool live(disk);
    assert(live.create());
    for (unsigned i=0;i<MaxStations;++i) {
      identity(i,key,id);
      Role role=i<firstBat?Role::trap:i<firstTank?Role::acoustic:Role::tank;
      assert(live.enrol(key,id,role)==Result::ok);
    }
    Tank gauges[2];
    for (unsigned seq=1;seq<=reports;++seq) {
      for (unsigned i=0;i<firstTank;++i) {
        identity(i,key,id);
        snprintf(frame,sizeof frame,"TN1,%u,%u,H,%s,3600,0",seq,
                 unsigned(utc+21600u*seq),i<firstBat?"S":"U");
        assert(live.ingest(key,frame)==Result::ok);
      }
      // Two independent 15-minute gauge streams during a seven-day outage.
      for (unsigned j=0;j<24;++j) {
        const unsigned sample=(seq-1)*24+j+1;
        snprintf(frame,sizeof frame,"TM1,A0000001,%u,1056,1500,ok",sample);
        for (auto &g:gauges) assert(g.accept(frame,true,900000u*sample,utc+900u*sample));
      }
    }
    assert(live.queued()==health && gauges[0].value.seq==672 && gauges[1].value.seq==672);
    for (unsigned i=1;i<=peak;++i) {
      if (live.queued()==Events-Reserve) {
        identity(1,key,id);
        assert(live.ingest(key,"TN1,29,1799999999,H,S,3300,0")==Result::reserved);
      }
      identity(firstBat,key,id);
      snprintf(frame,sizeof frame,"BA1,%u,1799999999,3800",reports+i);
      assert(live.ingest(key,frame)==Result::ok);
      if(i==1){ unsigned queued=live.queued(); assert(live.ingest(key,frame)==Result::duplicate); assert(live.queued()==queued); }
    }
    identity(0,key,id);
    assert(live.ingest(key,"TN1,29,1799999999,X,X,3300,0")==Result::ok);
    identity(1,key,id);
    assert(live.ingest(key,"TN1,29,1799999999,X,X,3300,0")==Result::full);
    assert(live.queued()==Events);
  }
  Pool restored(disk);
  assert(restored.mount() && restored.registered()==MaxStations && restored.queued()==Events);
  unsigned count[MaxStations]={};
  for (unsigned i=0;i<Events;++i) {
    Delivery d={};
    assert(restored.poll(d,[i](unsigned station){ return i>=1000 || station!=0; })==Result::ok);
    assert(i>=1000 || d.station!=0);
    identity(d.station,key,id);
    assert(!strcmp(d.id,id) && d.station<firstTank && d.event.seq==++count[d.station]);
    if (d.event.seq<=reports) assert(d.event.kind==trapbridge::HEARTBEAT);
    else if (d.station==firstBat) assert(d.event.kind==site::BatActivity);
    else assert(!d.station && d.event.kind==trapbridge::SPRUNG);
    int n=snprintf(reply,sizeof reply,"STORED %s %u",id,count[d.station]);
    if (!i) assert(restored.confirm(d,409,reply,size_t(n))==Result::receipt);
    assert(restored.confirm(d,201,reply,size_t(n))==Result::ok);
    if (i==4000) assert(restored.mount() && restored.queued()==Events-4001);
  }
  for (unsigned i=0;i<firstTank;++i)
    assert(count[i]==reports+(i==firstBat?peak:i==0?1u:0u));
  assert(!restored.queued());
  identity(1,key,id);
  assert(restored.ingest(key,"TN1,29,1799999999,X,X,3300,0")==Result::ok);
  identity(firstBat,key,id);
  for (unsigned i=1;i<=PerStation+1;++i) {
    snprintf(frame,sizeof frame,"BA1,%u,1800000000,3800",reports+peak+i);
    assert(restored.ingest(key,frame)==(i>PerStation?Result::quota:Result::ok));
  }
  assert(restored.mount() && restored.queued()==PerStation+1);
  printf("Mixed pool: %u registrations, %u health, %u acoustic, 1 alarm, %u records reconciled\n",
         MaxStations,health,peak,Events);
}
} // namespace

int main() {
  tank();
  assert(!BatRoute::fallback(0) && BatRoute::fallback(1) && BatRoute::fallback(UINT32_MAX));
  assert(BatRoute::addressed(true,false) && BatRoute::addressed(false,true) && !BatRoute::addressed(false,false));
  assert(BatRoute::durableReceipt(true,false) && BatRoute::durableReceipt(false,true) && !BatRoute::durableReceipt(false,false));
  receipts();
  retryTiming();
  power();
  mixedOutage();
  puts("R8 tank, policy, retry, receipt and mixed-pool tests passed");
}
