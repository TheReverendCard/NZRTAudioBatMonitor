// Host regression tests. No serial or hardware implementation is linked.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "WildlifeJournal.h"
FS SPIFFS;
Store store;
SerialT Serial;
uint64_t fakeUs=1;
using namespace WildlifeJournal;
std::string record(size_t n, char c='x'){
    assert(n>1);
    return std::string(n-1,c) + "\n";
}
void reset_case(){
    store=Store{};stats()=Stats{};spool().clear();
    RtWatch::sig().flashIdle.store(true);
    RtWatch::sig().audioPressure.store(false);
}
void enqueue(const std::string &s){
    Writer w;
    assert(w);
    assert(w.write((const uint8_t*)s.data(),s.size())==s.size());
    assert(w.close());
}
void expect_latched(const char* why,const std::string& expected){
    assert(stats().latched && stats().repairPending);
    assert(!strcmp(stats().lastReason,why));
    assert(!spool().empty() && hasPendingUpload());
    // No self-retry after a cooldown.
    auto writes=store.writes,ops=store.ops;
    fakeUs+=60000000;service();
    assert(store.ops==ops && store.writes==writes);
    uint8_t* p=nullptr;uint64_t token=0;
    assert(prepareUpload(p,token)==expected.size() && !memcmp(p,expected.data(),expected.size()));
    finishUpload(false,token);
    assert(hasPendingUpload());
    assert(prepareUpload(p,token)==expected.size() && !memcmp(p,expected.data(),expected.size()));
    finishUpload(true,token);
    assert(!hasPendingUpload() && !spool().empty() && stats().latched);
}
int main(){
    assert(beginRam());
    std::string batch=record(65536);
    reset_case();
    enqueue(batch);
    assert(store.ops==0);
    RtWatch::sig().flashIdle.store(false);service();assert(store.ops==0);
    RtWatch::sig().flashIdle.store(true);RtWatch::sig().audioPressure.store(true);
    service();assert(store.ops==0 && stats().pressureDeferred==1);
    RtWatch::sig().audioPressure.store(false);service();
    assert(spool().empty() && !hasPendingUpload() && stats().verified==1);
    assert(store.writes==9 && store.largest==8192 && !store.appendSizeCalls);
    auto &log=store.files[path(2)];
    assert(log.substr(0,12)=="NZRT JOURNAL");
    assert(log.substr(log.size()-batch.size())==batch);
    auto n=log.size();
    enqueue(record(8193));service();
    assert(log.size()==n+8193 && stats().verified==2 && store.writes==11);
    reset_case();store.shortAt=4;
    enqueue(batch);service();
    assert(store.writes==4 && stats().verified==0);
    expect_latched("short_write",batch);
    reset_case();store.flipAt=2;
    enqueue(batch);service();
    assert(store.writes==9 && stats().verified==0 && stats().verifyOffset<1024);
    expect_latched("readback",batch);
    reset_case();store.flipAt=1;
    enqueue(batch);service();
    assert(stats().verifyOffset==0);
    expect_latched("readback",batch);
    reset_case();store.files[path(2)]="unfinished";
    enqueue(batch);service();
    assert(store.writes==0 && store.files[path(2)]=="unfinished");
    expect_latched("partial_tail",batch);
    reset_case();store.files[path(2)]=record(12);store.failOpen=true;
    enqueue(batch);service();assert(store.writes==0);
    expect_latched("size_open",batch);
    reset_case();store.files[path(2)]=record(SEGMENT);store.files[QUARANTINED]="broken";
    store.files[path(1)]=record(2000,'a');store.files[path(0)]=record(500,'b');
    auto before=store.files;
    store.other=SPIFFS.totalBytes()-SPIFFS.usedBytes()-RESERVE-65536;
    enqueue(batch);service();
    assert(store.files==before && store.writes==0 && store.renames==0);
    expect_latched("low_space",batch);
    reset_case();store.files=before;
    store.files[pendingPath()]=record(100);
    auto conflicting=store.files;
    enqueue(batch);service();assert(store.files==conflicting && store.writes==0);
    expect_latched("rotation_pending_conflict",batch);
    reset_case();store.files=before;
    enqueue(batch);service();
    assert(store.files[path(0)]==before[path(1)] && store.files[path(1)]==before[path(2)]);
    assert(!store.files.count(pendingPath()) && store.files[QUARANTINED]=="broken");
    assert(stats().verified==1 && stats().rotations==1 && stats().discarded==1);
    reset_case();store.files=before;store.failRemove=true;
    enqueue(batch);service();assert(store.files.count(pendingPath()) && !store.files.count(path(2)));
    assert(store.files[path(0)]==before[path(0)] && store.writes==0);
    expect_latched("remove_oldest",batch);
    store.failRemove=false;stats()=Stats{};service();
    assert(spool().empty() && stats().verified==1 && stats().rotations==1);
    assert(store.files[path(0)]==before[path(1)] && store.files[path(1)]==before[path(2)]);
    reset_case();store.files=before;store.failRename=true;
    enqueue(batch);service();
    assert(store.files==before && store.writes==0);expect_latched("rotate_stage",batch);
    reset_case();store.files[pendingPath()]=record(SEGMENT);store.files[path(0)]=record(100,'a');
    enqueue(batch);service();
    assert(store.files[path(1)]==record(SEGMENT) && store.files[path(0)]==record(100,'a'));
    assert(stats().verified==1 && !stats().discarded && stats().rotations==1);
    reset_case();
    for(unsigned i=0;i<48;i++){
        const auto r=record((i%2)?32768:65536,'a'+i%26);
        enqueue(r);service();assert(spool().empty() && stats().verified==i+1);
        for(auto& kv:store.files)assert(kv.second.size()<=SEGMENT && kv.second.back()=='\n');
    }
    assert(stats().rotations>8 && store.files.size()==3 && store.largest==8192 && !stats().latched);
    puts("PASS  Firmware header, 8 KiB writes, full verification, failure latch, reserve, "
         "rotation recovery, audio guards and RAM acknowledgement.");
}
