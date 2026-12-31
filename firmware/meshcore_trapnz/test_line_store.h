// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LineStore.h"
#include <cassert>
#include <vector>

namespace line_tests {
using namespace linestore;
struct Disk {
  std::vector<Byte> data;
  int fail=0;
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
    memcpy(data.data()+off,p,lost && !after ? n/2 : n);
    return !lost;
  }
};
using Tiny=Store<Disk,3,5,3,1>;
inline void registrationCuts() {
  const Byte key[32]={7}, nextKey[32]={8};
  Disk blank(Tiny::bytes);
  Tiny original(blank);
  assert(original.create() && original.enrol(key,"bat")==Result::ok);
  assert(original.ingest(key,"BA1,1,1798700000,3800")==Result::ok);
  for (int step=1;step<=4;++step) for (bool after:{false,true}) {
    Disk disk=blank;
    Tiny first(disk);
    assert(first.mount());
    disk.fail=step; disk.after=after;
    assert(first.enrol(nextKey,"new")==Result::io && !first.mounted());
    Tiny second(disk);
    const bool published=step>2 || (step==2 && after);
    assert(second.mount() && second.registered()==1u+unsigned(published));
    assert(second.enrol(nextKey,"new")== (published ? Result::conflict : Result::ok));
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
  assert(original.enrol(key,"bat")==Result::ok);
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
  blank.data[154]^=1;
  assert(!reboot.mount()); // damaged key
}
inline void fairness() {
  Disk disk(Tiny::bytes);
  Tiny s(disk);
  Byte a[32]={1}, b[32]={1,2}, c[32]={1,3}, unknown[32]={1,4};
  assert(s.create());
  assert(s.enrol(nullptr,"a")==Result::invalid && s.enrol(a,nullptr)==Result::invalid);
  assert(s.ingest(a,nullptr)==Result::invalid && s.ingest(nullptr,"BA1,1,1798700000,3800")==Result::invalid);
  assert(s.enrol(a,"a")==Result::ok && s.enrol(b,"b")==Result::ok);
  assert(s.enrol(a,"other")==Result::conflict && s.enrol(c,"a")==Result::conflict);
  assert(s.enrol(c,"c")==Result::ok && s.enrol(unknown,"d")==Result::full);
  const char *first="TN1,1,1798700000,H,U,3500,0";
  const char *second="BA1,2,1798700001,3500";
  const char *third="TN1,3,1798700002,X,X,3300,0";
  assert(s.ingest(unknown,first)==Result::unknown);
  assert(s.ingest(a,"TN1,1,1798700000,B,U,3500,15")==Result::invalid);
  assert(s.ingest(a,first)==Result::ok && s.ingest(a,third)==Result::ok);
  assert(s.ingest(a,"BA1,2,1798700003,3500")==Result::timeOrder);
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
  assert(s.ingest(a,fourth)==Result::old);
}
template<unsigned Stations,unsigned Days>
void outage() {
  static constexpr unsigned Events=Days*4+1;
  using Fleet=Store<Disk,Stations,Stations*Events,Events,Stations>;
  Disk disk(Fleet::bytes);
  Fleet store(disk);
  assert(store.create());
  Byte key[32]={0x27};
  char id[24], text[80];
  for (unsigned i=0;i<Stations;++i) {
    put(key+30,i);
    snprintf(id,sizeof id,"station-%u",i);
    assert(store.enrol(key,id)==Result::ok);
  }
  for (unsigned seq=1;seq<=Events;++seq) {
    const unsigned utc=1798700000u+21600u*(seq-1);
    snprintf(text,sizeof text,"TN1,%u,%u,%s,3800,0",seq,utc,
             seq==Events ? "X,X":"H,S");
    for (unsigned i=0;i<Stations;++i) {
      put(key+30,i);
      assert(store.ingest(key,text)==Result::ok);
    }
  }
  assert(store.mount() && store.registered()==Stations && store.queued()==Stations*Events);
  for (unsigned seq=1;seq<=Events;++seq) for (unsigned i=0;i<Stations;++i) {
    Delivery d={};
    assert(store.poll(d)==Result::ok && d.station==i && d.event.seq==seq);
    assert(d.event.utc==1798700000u+21600u*(seq-1) && !d.late && d.event.mv==3800);
    assert(d.event.kind==(seq==Events ? trapbridge::SPRUNG:trapbridge::HEARTBEAT));
    int n=snprintf(text,sizeof text,"STORED station-%u %u",i,seq);
    assert(store.confirm(d,201,text,size_t(n))==Result::ok);
  }
  assert(store.mount() && store.queued()==0);
  for (unsigned i=0;i<Stations;++i) {
    put(key+30,i);
    assert(store.ingest(key,"TN1,1,1798700000,H,S,3800,0")==
           (Events>64 ? Result::old : Result::duplicate));
  }
  printf("Outage %u stations, %u days, %u events, %u media bytes, %lu host object bytes passed\n",
         Stations,Days,Stations*Events,Fleet::bytes,static_cast<unsigned long>(sizeof(Fleet)));
}
} // namespace line_tests
static void testLineStore() {
  line_tests::registrationCuts();
  line_tests::powerCuts();
  line_tests::fairness();
  static_assert(linestore::Store<line_tests::Disk,500,14500,29,500>::bytes==386654,
                "v1 storage size");
  line_tests::outage<4,1>();
  line_tests::outage<32,7>();
  line_tests::outage<100,7>();
  line_tests::outage<250,7>();
  line_tests::outage<500,7>();
  line_tests::outage<1000,7>();
  line_tests::outage<500,30>();
}
