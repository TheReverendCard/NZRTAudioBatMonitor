// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LineStore.h"
#include <cassert>
#include <vector>

namespace line_tests {
using namespace linestore;
struct Disk {
  std::vector<Byte> data;
  int fail=0, silent=0;
  bool after=false;
  explicit Disk(size_t n):data(n,0xff) {}
  bool read(unsigned off,Byte *p,size_t n) {
    if (off>data.size() || n>data.size()-off) return false;
    memcpy(p,data.data()+off,n);
    return true;
  }
  bool write(unsigned off,const Byte *p,size_t n) {
    if (off>data.size() || n>data.size()-off) return false;
    const bool lost=fail && !--fail;
    if (silent && !--silent) return true;
    memcpy(data.data()+off,p,lost && !after ? n/2 : n);
    return !lost;
  }
};
using Tiny=Store<Disk,3,5,3,1>;
inline void registrationCuts() {
  const Byte key[32]={7}, nextKey[32]={8};
  Disk blank(Tiny::bytes);
  Tiny original(blank);
  assert(original.create() && original.enrol(key,"bat",Role::acoustic)==Result::ok);
  assert(original.ingest(key,"BA1,1,1798700000,3800")==Result::ok);
  for (int step=1;step<=4;++step) for (bool after:{false,true}) {
    Disk disk=blank;
    Tiny first(disk);
    assert(first.mount());
    disk.fail=step; disk.after=after;
    assert(first.enrol(nextKey,"new",Role::trap)==Result::io && !first.mounted());
    Tiny second(disk);
    const bool published=step>2 || (step==2 && after);
    assert(second.mount() && second.registered()==1u+unsigned(published));
    assert(second.enrol(nextKey,"new",Role::trap)== (published ? Result::conflict : Result::ok));
    Delivery d={};
    assert(second.queued()==1 && second.poll(d)==Result::ok);
    assert(!strcmp(d.id,"bat") && d.event.seq==1 && d.station==0);
  }
}
inline void powerCuts() {
  const Byte key[32]={7};
  const char *frame="BA1,1,1798700000,3800";
  Disk blank(Tiny::bytes);
  Tiny original(blank);
  assert(!original.mount() && original.create() && !original.create());
  assert(original.enrol(key,"bat",Role::acoustic)==Result::ok);
  for (int step=1;step<=5;++step) for (bool after:{false,true}) {
    Disk disk=blank;
    Tiny first(disk);
    assert(first.mount());
    disk.fail=step; disk.after=after;
    assert(first.ingest(key,frame)==Result::io && !first.mounted());
    assert(first.ingest(key,frame)==Result::io);
    Tiny second(disk);
    const bool published=step>2 || (step==2 && after);
    assert(second.mount() && second.queued()==unsigned(published));
    assert(second.ingest(key,frame)==(published ? Result::duplicate : Result::ok));
    Delivery d={};
    assert(second.poll(d)==Result::ok && d.event.kind==site::BatActivity);
    disk.fail=step;
    assert(second.confirm(d,201,"STORED bat 1",12)==Result::io);
    Tiny finalStore(disk);
    assert(finalStore.mount() && finalStore.queued()==unsigned(!published));
    if (!published) assert(finalStore.confirm(d,200,"STORED bat 1",12)==Result::ok);
    assert(finalStore.queued()==0 && finalStore.ingest(key,frame)==Result::duplicate);
  }
  assert(original.ingest(key,frame)==Result::ok);
  Tiny reboot(blank);
  blank.data.back()^=1;
  assert(!reboot.mount() && !reboot.create());
  blank.data.back()^=1;
  blank.data[Tiny::bytes-5*23+4]^=1;
  assert(!reboot.mount()); // damaged queued payload
  blank.data[Tiny::bytes-5*23+4]^=1;
  blank.data[230]^=1;
  assert(!reboot.mount()); // damaged key
}
inline void recoveryCuts() {
  const Byte key[32]={1};
  const char *frame="BA1,1,1798700000,3300";
  Disk initial(Tiny::bytes);
  Tiny base(initial);
  assert(base.create() && base.enrol(key,"bat",Role::acoustic)==Result::ok);
  for (int step=1;step<=5;++step) {
    Disk disk=initial;
    Tiny store(disk);
    assert(store.mount());
    disk.silent=step; // media claims success but failed to persist the write
    assert(store.ingest(key,frame)==Result::io && !store.mounted());
    assert(store.mount() && store.queued()==unsigned(step>2));
    assert(store.ingest(key,frame)==(step>2 ? Result::duplicate : Result::ok));
  }
  for (int step=1;step<=3;++step) for (bool after:{false,true}) {
    Disk disk=initial;
    Tiny first(disk);
    assert(first.mount());
    disk.fail=3;
    assert(first.ingest(key,frame)==Result::io);
    Tiny second(disk);
    disk.fail=step; disk.after=after; // interrupt replay during recovery too
    assert(!second.mount() && second.ingest(key,frame)==Result::io);
    Tiny third(disk);
    assert(third.mount() && third.queued()==1);
    assert(third.ingest(key,frame)==Result::duplicate);
    assert(third.ingest(key,"BA1,1,1798700000,3400")==Result::conflict);
  }
  for (int step=1;step<=4;++step) for (bool after:{false,true}) {
    Disk disk=initial;
    Tiny first(disk);
    assert(first.mount());
    disk.fail=step; disk.after=after;
    assert(first.pause(0,true)==Result::io && !first.mounted());
    Station info={};
    assert(first.mount() && first.lookup(key,info)==Result::ok);
    assert(info.paused==(step>2 || (step==2 && after)));
    assert(first.pause(0,true)==Result::ok && first.ingest(key,frame)==Result::paused);
    assert(first.pause(0,false)==Result::ok && first.ingest(key,frame)==Result::ok);
  }
}
inline void stationRoles() {
  Disk disk(Tiny::bytes);
  Tiny s(disk);
  const Byte a[32]={1}, b[32]={1,2}, c[32]={1,3}, unknown[32]={1,4};
  assert(s.create() && s.enrol(a,"a",Role(0))==Result::invalid);
  assert(s.enrol(a,"a",Role::trap)==Result::ok);
  assert(s.enrol(b,"b",Role::acoustic)==Result::ok);
  assert(s.enrol(c,"c",Role::tank)==Result::ok && s.mount());
  Station info={};
  assert(s.lookup(c,info)==Result::ok && info.index==2 && info.role==Role::tank);
  assert(s.describe(1,info)==Result::ok && info.index==1 && !strcmp(info.id,"b"));
  assert(!memcmp(info.key,b,32) && info.role==Role::acoustic && !info.paused);
  assert(s.describe(3,info)==Result::unknown && s.lookup(unknown,info)==Result::unknown);
  const char *bat="BA1,1,1798700100,3500";
  const char *sprung="TN1,1,1798700100,X,X,3500,0";
  assert(s.ingest(c,bat)==Result::invalid && s.ingest(c,sprung)==Result::invalid);
  assert(s.ingest(c,"TN1,1,1798700100,H,U,3500,0")==Result::invalid);
  assert(s.ingest(b,sprung)==Result::invalid && s.ingest(a,bat)==Result::invalid);
  assert(s.ingest(a,sprung)==Result::ok && s.ingest(b,bat)==Result::ok);
  assert(s.pause(1,true)==Result::ok && s.mount() && s.queued()==2);
  assert(s.ingest(b,bat)==Result::paused);
  assert(s.enrol(unknown,"b",Role::acoustic)==Result::conflict);
  Delivery d={};
  assert(s.poll(d,[](unsigned){ return false; })==Result::empty && s.queued()==2);
  assert(s.poll(d,[](unsigned i){ return i!=0; })==Result::ok && d.station==1);
  assert(s.confirm(d,201,"STORED b 1",10)==Result::ok);
  assert(s.pause(1,false)==Result::ok && s.mount() && s.ingest(b,bat)==Result::duplicate);
  assert(s.ingest(b,"BA1,1,1798700100,3501")==Result::conflict);
  assert(s.ingest(b,"TN1,1,1798700100,H,U,3500,0")==Result::conflict);
  assert(s.ingest(b,"TN1,2,1798700100,H,U,3500,0")==Result::ok);
}
inline void backfill() {
  using Backlog=Store<Disk,2,160,140,1>;
  const Byte key[32]={4};
  Disk disk(Backlog::bytes);
  Backlog store(disk);
  assert(store.create() && store.enrol(key,"bat",Role::acoustic)==Result::ok);
  assert(store.ingest(key,"BA1,66,1798700100,3800")==Result::ok && store.mount());
  assert(store.ingest(key,"BA1,1,1798700000,3800")==Result::ok);
  assert(store.ingest(key,"BA1,2,1798700001,3800")==Result::ok);
  assert(store.ingest(key,"BA1,67,1798700099,3800")==Result::ok);
  assert(store.ingest(key,"BA1,2,1798700002,3800")==Result::conflict);
  assert(store.ingest(key,"BA1,2,1798700001,3800")==Result::duplicate);
  Station info={};
  assert(store.mount() && store.lookup(key,info)==Result::ok && info.high==67 && info.through==2);
  assert(info.count==4 && info.lastUtc==1798700100 && store.queued()==4);
  Delivery d={};
  for (unsigned seq:{66u,1u,2u,67u}) {
    assert(store.poll(d)==Result::ok && d.event.seq==seq && d.late==(seq!=66));
    char reply[72];
    int n=snprintf(reply,sizeof reply,"STORED bat %u",seq);
    Delivery stale=d; ++stale.event.utc;
    assert(store.confirm(stale,201,reply,size_t(n))==Result::receipt);
    assert(store.confirm(d,201,reply,size_t(n))==Result::ok);
  }
  assert(store.mount() && !store.queued());
  assert(store.ingest(key,"BA1,67,1798700099,3800")==Result::duplicate);
  assert(store.ingest(key,"BA1,2,1798700001,3800")==Result::old);
  // Reject the 513th outstanding offset without evicting any unfilled gap.
  assert(store.ingest(key,"BA1,515,1798700200,3800")==Result::gap);
  assert(store.ingest(key,"BA1,514,1798700200,3800")==Result::ok);
  assert(store.ingest(key,"BA1,3,1798700002,3800")==Result::ok && store.mount());
  assert(store.ingest(key,"BA1,515,1798700200,3800")==Result::ok);
  assert(store.ingest(key,"BA1,514,1798700200,3800")==Result::duplicate);
  assert(store.lookup(key,info)==Result::ok && info.through==3 && info.high==515);
}
inline void windowWrap() {
  const Byte key[32]={8};
  Disk disk(Tiny::bytes);
  Tiny s(disk);
  assert(s.create() && s.enrol(key,"a",Role::trap)==Result::ok);
  char frame[80], reply[72];
  for (unsigned base=0;base<2048;base+=512) {
    for (unsigned k=0;k<512;++k) {
      unsigned seq=base+(k==0 ? 512 : k);
      snprintf(frame,sizeof frame,"TN1,%u,1798700100,%s,3300,0",seq,k?"S,S":"X,X");
      assert(s.ingest(key,frame)==Result::ok);
      Delivery d={};
      assert(s.poll(d)==Result::ok && d.late==(k!=0));
      int n=snprintf(reply,sizeof reply,"STORED a %u",seq);
      assert(s.confirm(d,201,reply,size_t(n))==Result::ok);
      if (!(k%127)) assert(s.mount());
    }
    Station info={};
    assert(s.mount() && s.describe(0,info)==Result::ok && info.lastState==2);
    assert(info.through==base+512 && info.high==info.through);
  }
  assert(s.ingest(key,"TN1,2049,1798700099,S,S,3300,0")==Result::ok);
  Station info={};
  assert(s.describe(0,info)==Result::ok && info.high==2049 && info.lastState==2);
}
inline void legacySeed() {
  Disk disk(Tiny::bytes);
  Tiny s(disk);
  trapbridge::Peer peer={{2},"bench-a"};
  trapbridge::Journal j;
  trapbridge::initialise(j,peer,false);
  trapbridge::Event e={};
  assert(s.create());
  assert(site::parseField("BA1,66,1798700100,3800",e));
  assert(trapbridge::append(j,e)==trapbridge::ACCEPTED);
  assert(s.enrol(peer.key,"bench-a",Role::acoustic,j)==Result::invalid); // not drained
  assert(site::acceptReceipt(j,66,201,"STORED bench-a 66",17));
  assert(s.enrol(peer.key,"bench-b",Role::acoustic,j)==Result::invalid);
  const Byte wrong[32]={2,3};
  assert(s.enrol(wrong,"bench-a",Role::acoustic,j)==Result::invalid);
  assert(s.enrol(peer.key,"bench-a",Role::acoustic,j)==Result::ok && s.mount());
  Station info={};
  assert(s.lookup(peer.key,info)==Result::ok && info.through==2 && info.high==66);
  assert(s.ingest(peer.key,"BA1,2,1798700001,3800")==Result::old);
  assert(s.ingest(peer.key,"BA1,3,1798700002,3800")==Result::ok);
  assert(s.ingest(peer.key,"BA1,66,1798700100,3800")==Result::old);
  j.high=2; j.seen=7;
  memcpy(j.owner,wrong,32); strcpy(j.sensor,"other");
  assert(s.enrol(wrong,"other",Role::acoustic,j)==Result::invalid);
  j.seen=3;
  assert(s.enrol(wrong,"other",Role::acoustic,j)==Result::ok && s.mount());
  assert(s.lookup(wrong,info)==Result::ok && info.through==2 && info.high==2);
  assert(s.ingest(wrong,"BA1,3,1798700002,3800")==Result::ok);
  j.high=UINT32_MAX-1; j.seen=UINT64_MAX; ++j.owner[0]; strcpy(j.sensor,"last");
  assert(s.enrol(j.owner,"last",Role::acoustic,j)==Result::ok);
  assert(s.ingest(j.owner,"BA1,4294967295,1798700200,3800")==Result::ok && s.mount());
  assert(s.lookup(j.owner,info)==Result::ok && info.high==UINT32_MAX && info.through==UINT32_MAX);
  assert(s.ingest(j.owner,"BA1,1,1798700200,3800")==Result::old);
}
inline void busyNight() {
  // Synthetic events stress storage only. The source keeps every refused ID
  // and retries unchanged when space returns. This is not a radio traffic plan.
  using Bench=Store<Disk,256,8192,2048,512>;
  Disk disk(Bench::bytes);
  Bench store(disk);
  const Byte bat[32]={1}, trap[32]={1,2};
  assert(store.create() && store.enrol(bat,"bat",Role::acoustic)==Result::ok);
  assert(store.enrol(trap,"trap",Role::trap)==Result::ok);
  char frame[80], reply[72];
  unsigned delivered=0, deferred=0;
  auto drain=[&](unsigned n) {
    for (unsigned k=0;k<n;++k) {
      Delivery d={};
      assert(store.poll(d)==Result::ok && d.station==0 && d.event.seq==delivered+1);
      int len=snprintf(reply,sizeof reply,"STORED bat %u",delivered+1);
      assert(store.confirm(d,201,reply,size_t(len))==Result::ok);
      ++delivered;
    }
  };
  for (unsigned seq=1;seq<=6283;++seq) {
    snprintf(frame,sizeof frame,"BA1,%u,%u,3500",seq,1798700100u+seq);
    Result result=store.ingest(bat,frame);
    if (result==Result::quota) {
      ++deferred;
      assert(store.queued()==2048 && store.mount());
      snprintf(frame,sizeof frame,"TN1,%u,%u,X,X,3600,0",deferred,1798700100u+seq);
      assert(store.ingest(trap,frame)==Result::ok && store.queued()==2049);
      Delivery d={};
      assert(store.poll(d,[](unsigned i){ return i!=0; })==Result::ok && d.station==1);
      int len=snprintf(reply,sizeof reply,"STORED trap %u",deferred);
      assert(store.confirm(d,201,reply,size_t(len))==Result::ok);
      drain(2048);
      snprintf(frame,sizeof frame,"BA1,%u,%u,3500",seq,1798700100u+seq);
      result=store.ingest(bat,frame);
    }
    assert(result==Result::ok);
  }
  drain(store.queued());
  assert(store.mount() && store.queued()==0 && delivered==6283 && deferred==3);
  printf("Busy night: %u acoustic, %u quota retries, %u trap, %u bytes passed\n",
         delivered,deferred,deferred,Bench::bytes);
}
inline void fairness() {
  Disk disk(Tiny::bytes);
  Tiny s(disk);
  Byte a[32]={1}, b[32]={1,2}, c[32]={1,3}, unknown[32]={1,4};
  assert(s.create());
  assert(s.enrol(nullptr,"a",Role::trap)==Result::invalid && s.enrol(a,nullptr,Role::trap)==Result::invalid);
  assert(s.ingest(a,nullptr)==Result::invalid && s.ingest(nullptr,"BA1,1,1798700000,3800")==Result::invalid);
  assert(s.enrol(a,"a",Role::acoustic)==Result::ok && s.enrol(b,"b",Role::trap)==Result::ok);
  assert(s.enrol(a,"other",Role::trap)==Result::conflict && s.enrol(c,"a",Role::trap)==Result::conflict);
  assert(s.enrol(c,"c",Role::trap)==Result::ok && s.enrol(unknown,"d",Role::trap)==Result::full);
  const char *first="TN1,1,1798700000,H,U,3500,0";
  const char *second="BA1,2,1798700001,3500";
  const char *third="TN1,3,1798700002,X,X,3300,0";
  assert(s.ingest(unknown,first)==Result::unknown);
  assert(s.ingest(a,"TN1,1,1798700000,B,U,3500,15")==Result::invalid);
  assert(s.ingest(a,first)==Result::ok && s.ingest(a,third)==Result::invalid);
  assert(s.ingest(a,"BA1,3,1798700002,3300")==Result::ok);
  assert(s.ingest(b,second)==Result::invalid);
  assert(s.ingest(a,"TN1,2,1798700003,H,S,3500,0")==Result::invalid);
  assert(s.ingest(a,second)==Result::ok && s.ingest(a,second)==Result::duplicate);
  const char *fourth="BA1,4,1798700004,3500";
  assert(s.ingest(a,fourth)==Result::quota);
  assert(s.ingest(b,first)==Result::ok && s.ingest(c,first)==Result::reserved);
  assert(s.ingest(c,third)==Result::ok && s.ingest(b,third)==Result::full);
  Delivery d={}, blocked={};
  assert(s.mount() && s.poll(blocked)==Result::ok && blocked.station==0);
  assert(s.poll(d)==Result::ok && d.station==1);
  assert(s.confirm(d,200,"STORED a 1",10)==Result::receipt);
  assert(s.confirm(d,200,"STORED b 1\n",11)==Result::receipt);
  assert(s.confirm(d,500,"STORED b 1",10)==Result::receipt && s.queued()==5);
  assert(s.confirm(d,201,"STORED b 1",10)==Result::ok);
  assert(s.ingest(b,third)==Result::ok && s.mount());
  assert(s.confirm(d,201,"STORED b 1",10)==Result::receipt && s.queued()==5);
  assert(s.confirm(blocked,200,"STORED a 1",10)==Result::ok);
  assert(s.poll(d)==Result::ok && d.event.seq==3 && !d.late);
  assert(s.confirm(d,201,"STORED a 3",10)==Result::ok);
  assert(s.ingest(a,fourth)==Result::ok && s.mount());
  assert(s.poll(d)==Result::ok && d.event.seq==2 && d.late);
  assert(s.ingest(a,"TN1,68,1798700068,H,U,3600,0")==Result::reserved);
  Disk other=disk;
  Store<Disk,3,5,3,1,false> trapsOnly(other);
  assert(trapsOnly.mount() && trapsOnly.ingest(a,"BA1,68,1798700068,3600")==Result::reserved);
  assert(s.ingest(a,"BA1,68,1798700068,3600")==Result::ok && s.mount());
  assert(s.ingest(a,fourth)==Result::duplicate);
}
template<unsigned Stations,unsigned Days>
void outage() {
  static constexpr unsigned OutageEvents=Days*4+1;
  using Fleet=Store<Disk,Stations,Stations*OutageEvents,OutageEvents,Stations>;
  Disk disk(Fleet::bytes);
  Fleet store(disk);
  assert(store.create());
  Byte key[32]={0x27};
  char id[24], text[80];
  for (unsigned i=0;i<Stations;++i) {
    put(key+30,i);
    snprintf(id,sizeof id,"station-%u",i);
    assert(store.enrol(key,id,Role::trap)==Result::ok);
  }
  for (unsigned seq=1;seq<=OutageEvents;++seq) {
    const unsigned captured=1798700000u+21600u*(seq-1);
    snprintf(text,sizeof text,"TN1,%u,%u,%s,3800,0",seq,captured,
             seq==OutageEvents ? "X,X":"H,S");
    for (unsigned i=0;i<Stations;++i) {
      put(key+30,i);
      assert(store.ingest(key,text)==Result::ok);
    }
  }
  assert(store.mount() && store.registered()==Stations && store.queued()==Stations*OutageEvents);
  for (unsigned seq=1;seq<=OutageEvents;++seq) for (unsigned i=0;i<Stations;++i) {
    Delivery d={};
    assert(store.poll(d)==Result::ok && d.station==i && d.event.seq==seq);
    assert(d.event.utc==1798700000u+21600u*(seq-1) && !d.late && d.event.mv==3800);
    assert(d.event.kind==(seq==OutageEvents ? trapbridge::SPRUNG:trapbridge::HEARTBEAT));
    int n=snprintf(text,sizeof text,"STORED station-%u %u",i,seq);
    assert(store.confirm(d,201,text,size_t(n))==Result::ok);
  }
  assert(store.mount() && store.queued()==0);
  for (unsigned i=0;i<Stations;++i) {
    put(key+30,i);
    assert(store.ingest(key,"TN1,1,1798700000,H,S,3800,0")==Result::old);
  }
  printf("Outage %u stations, %u days, %u events, %u media bytes, %lu host object bytes passed\n",
         Stations,Days,Stations*OutageEvents,Fleet::bytes,static_cast<unsigned long>(sizeof(Fleet)));
}
} // namespace line_tests
static inline void testLineStore() {
  line_tests::registrationCuts();
  line_tests::powerCuts();
  line_tests::recoveryCuts();
  line_tests::stationRoles();
  line_tests::backfill();
  line_tests::windowWrap();
  line_tests::legacySeed();
  line_tests::busyNight();
  line_tests::fairness();
  static_assert(linestore::Store<line_tests::Disk,500,14500,29,500>::bytes==424730,
                "v2 storage size");
  line_tests::outage<4,1>();
  line_tests::outage<32,7>();
  line_tests::outage<100,7>();
  line_tests::outage<250,7>();
  line_tests::outage<500,7>();
  line_tests::outage<1000,7>();
  line_tests::outage<500,30>();
}
