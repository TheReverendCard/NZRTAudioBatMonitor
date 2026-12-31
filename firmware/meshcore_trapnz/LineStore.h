// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SiteCore.h"
#include "BatActivity.h"

// Host prototype, independent of the deployed Config, Journal and NVS slots.
// Serialize calls. The adapter must provide an exclusive byte range, durable
// ordered writes on success and atomic one-byte marker replacement (old or
// new even on error). Larger failed writes may tear within their range.
// After any I/O error, remount before retrying the SAME event. A published
// redo can commit during recovery. Never acknowledge an uncertain result.
namespace linestore {
using Byte=uint8_t;
enum class Result { ok, invalid, conflict, unknown, duplicate, old, timeOrder,
                    full, quota, reserved, empty, receipt, io };
struct Delivery {
  uint16_t station;
  char id[49];
  trapbridge::Event event;
  bool late;
};

inline uint32_t crc(const Byte *p, size_t n, uint32_t position=0) {
  uint32_t c=~position;
  while (n--) {
    c^=*p++;
    for (unsigned k=0;k<8;++k) c=(c>>1)^((c&1)?0xedb88320u:0u);
  }
  return ~c;
}
inline void put(Byte *p,uint64_t v,unsigned n=2) {
  while (n--) { *p++=Byte(v); v>>=8; }
}
inline uint32_t get(const Byte *p,unsigned n=2) {
  uint32_t v=0;
  while (n) v=(v<<8)|p[--n];
  return v;
}

// All wire integers are little endian. CRC includes physical byte address.
// Header 16, publish marker 1, redo (two indices, both records, CRC).
// Station: key[32], id[49], state, high, utc, seen64, count, tail, CRC.
// Slot: owner+1, previous slot, seq, utc, mV, bait, kind, state, late, CRC.
// A tail links backwards exactly count times. The oldest record's predecessor
// can already have been recycled. The forward index is rebuilt on mount.
template<class Media, unsigned Stations, unsigned Slots, unsigned Quota, unsigned Reserve,
         bool ReserveAcoustic=true>
class Store {
  static_assert(Stations && Stations<65535 && Slots && Slots<65535,"index range");
  static_assert(Reserve<Slots && Quota && Quota<=Slots,"queue limits");
  static constexpr unsigned S=106, Q=23, Redo=4+S+Q+4, Base=17+Redo;
  static constexpr uint16_t Nil=65535, Free=65534;
  struct Lane { uint32_t hash; uint16_t head, count; };
  Media &media;
  Lane lanes[Stations];
  uint16_t next[Slots];
  unsigned bound=0, used=0, cursor=0, scan=0;
  bool ready=false;
  static unsigned station(unsigned i) { return Base+i*S; }
  static unsigned slot(unsigned i) { return Base+Stations*S+i*Q; }
  static void header(Byte *b) {
    memcpy(b,"LNS1",4);
    put(b+4,Stations); put(b+6,Slots); put(b+8,Quota); put(b+10,Reserve);
    put(b+12,crc(b,12),4);
  }
  Result fault() { ready=false; return Result::io; }
  bool load(unsigned off,Byte *p,unsigned n) {
    return media.read(off,p,n) && crc(p,n-4,off)==get(p+n-4,4);
  }
  bool save(unsigned off,Byte *p,unsigned n) {
    put(p+n-4,crc(p,n-4,off),4);
    return media.write(off,p,n);
  }
  bool replay() {
    Byte b[Redo], marker=0;
    if (!load(17,b,Redo)) return false;
    const unsigned i=get(b), j=get(b+2);
    if (i>=Stations || (j!=Nil && j>=Slots)) return false;
    return save(station(i),b+4,S) &&
           (j==Nil || save(slot(j),b+4+S,Q)) && media.write(16,&marker,1);
  }
  bool commit(unsigned i,const Byte *s,unsigned j=Nil,const Byte *q=nullptr) {
    Byte b[Redo]={}, marker=1;
    put(b,i); put(b+2,j); memcpy(b+4,s,S-4);
    if (q) memcpy(b+4+S,q,Q-4);
    return save(17,b,Redo) && media.write(16,&marker,1) && replay();
  }
  static char *name(Byte *s) { return reinterpret_cast<char *>(s+32); }
  static bool keyOk(const Byte *k) {
    if (k) for (unsigned i=0;i<32;++i) if (k[i]) return true;
    return false;
  }
  static void unpack(const Byte *s,trapbridge::Journal &r) {
    r.lastState=s[81]; r.high=get(s+82,4); r.lastUtc=get(s+86,4);
    r.seen=get(s+90,4)|(uint64_t(get(s+94,4))<<32);
  }
  static void pack(Byte *s,const trapbridge::Journal &r) {
    s[81]=r.lastState; put(s+82,r.high,4); put(s+86,r.lastUtc,4); put(s+90,r.seen,8);
  }
  Result front(unsigned i,Byte *s,Delivery &d) {
    Byte q[Q];
    if (!load(station(i),s,S) || !load(slot(lanes[i].head),q,Q) || get(q)!=i+1)
      return fault();
    d.station=uint16_t(i); memcpy(d.id,s+32,49);
    d.event={get(q+4,4),get(q+8,4),uint16_t(get(q+12)),uint16_t(get(q+14)),q[16],q[17]};
    d.late=q[18]!=0;
    return Result::ok;
  }
public:
  static constexpr unsigned bytes=Base+Stations*S+Slots*Q;
  explicit Store(Media &m):media(m) {}
  unsigned registered() const { return bound; }
  unsigned queued() const { return used; }
  bool mounted() const { return ready; }

  // Only initialise fresh, erased storage. Never auto-format on mount error.
  bool create() {
    Byte buf[S];
    for (unsigned off=0;off<bytes;off+=S) {
      const unsigned n=bytes-off<S ? bytes-off:S;
      if (!media.read(off,buf,n)) return false;
      for (unsigned i=0;i<n;++i) if (buf[i]!=0xff) return false;
    }
    for (unsigned i=0;i<Stations+Slots;++i) {
      memset(buf,0,S);
      if (i<Stations ? !save(station(i),buf,S) : !save(slot(i-Stations),buf,Q)) return false;
    }
    header(buf); buf[16]=0;
    return media.write(0,buf,17) && mount();
  }
  bool mount() {
    ready=false; used=bound=cursor=scan=0;
    Byte h[16], b[S], q[Q];
    header(h);
    if (!media.read(0,b,17) || memcmp(h,b,16) || b[16]>1 || (b[16] && !replay()))
      return false;
    for (auto &v:next) v=Free;
    for (unsigned i=0;i<Stations;++i) {
      if (!load(station(i),b,S)) return false;
      if (!keyOk(b)) continue;
      if (i!=bound || b[80] || !trapbridge::sensorId(name(b))) return false;
      ++bound;
      unsigned j=get(b+100), count=get(b+98);
      if (count>Quota || (!count && j!=Nil)) return false;
      uint16_t newer=Nil;
      for (unsigned k=0;k<count;++k) {
        if (j>=Slots || next[j]!=Free || !load(slot(j),q,Q) || get(q)!=i+1) return false;
        next[j]=newer; newer=uint16_t(j); j=get(q+2); ++used;
      }
      lanes[i]={crc(b,32),newer,uint16_t(count)};
    }
    for (unsigned j=0;j<Slots;++j)
      if (next[j]==Free && (!load(slot(j),q,Q) || get(q))) return false;
    ready=true;
    return true;
  }
  // Bindings are append-only and never reassigned in this format.
  Result enrol(const Byte *key,const char *id) {
    if (!ready) return Result::io;
    if (!keyOk(key) || !trapbridge::sensorId(id)) return Result::invalid;
    Byte s[S];
    for (unsigned i=0;i<bound;++i) {
      if (!load(station(i),s,S)) return fault();
      if (!memcmp(key,s,32) || !strcmp(name(s),id)) return Result::conflict;
    }
    if (bound==Stations) return Result::full;
    memset(s,0,S); memcpy(s,key,32); strcpy(name(s),id); put(s+100,Nil);
    if (!commit(bound,s)) return fault();
    lanes[bound++]={crc(key,32),Nil,0};
    return Result::ok;
  }
  // Only accept the full identity from an authenticated sensor callback.
  Result ingest(const Byte *key,const char *text) {
    if (!ready) return Result::io;
    trapbridge::Event e={};
    if (!keyOk(key) || !site::parseField(text,e) || e.kind==trapbridge::BAIT)
      return Result::invalid;
    Byte s[S], q[Q]={};
    unsigned i=0;
    const uint32_t hash=crc(key,32);
    for (;i<bound;++i) if (lanes[i].hash==hash) {
      if (!load(station(i),s,S)) return fault();
      if (!memcmp(s,key,32)) break;
    }
    if (i==bound) return Result::unknown;
    auto &l=lanes[i];
    // Use the current protocol's replay and timestamp checks on a one-event
    // scratch journal. The old four-journal array and late mask stay untouched.
    trapbridge::Journal r={};
    unpack(s,r);
    switch (trapbridge::append(r,e)) {
      case trapbridge::ACCEPTED: break;
      case trapbridge::DUPLICATE: return Result::duplicate;
      case trapbridge::TOO_OLD: return Result::old;
      case trapbridge::OUT_OF_ORDER_TIME: return Result::timeOrder;
      default: return Result::invalid;
    }
    if (used==Slots) return Result::full;
    if (l.count==Quota) return Result::quota;
    const bool urgent=e.kind==trapbridge::SPRUNG || (ReserveAcoustic && e.kind==site::BatActivity);
    if (used>=Slots-Reserve && !urgent) return Result::reserved;
    while (next[scan]!=Free) scan=(scan+1)%Slots;
    unsigned tail=get(s+100);
    put(q,i+1); put(q+2,tail); put(q+4,e.seq,4); put(q+8,e.utc,4);
    put(q+12,e.mv); put(q+14,e.bait); q[16]=e.kind; q[17]=e.state; q[18]=Byte(r.late);
    pack(s,r); put(s+98,l.count+1); put(s+100,scan);
    if (!commit(i,s,scan,q)) return fault();
    if (l.count) next[tail]=uint16_t(scan);
    else l.head=uint16_t(scan);
    next[scan]=Nil; ++l.count; ++used;
    return Result::ok;
  }
  // Advance even when this head is blocked. No dequeue until confirmation.
  Result poll(Delivery &d) {
    if (!ready) return Result::io;
    Byte s[S];
    for (unsigned k=0;k<bound;++k) {
      unsigned i=cursor;
      cursor=(cursor+1)%bound;
      if (lanes[i].count) return front(i,s,d);
    }
    return Result::empty;
  }
  Result confirm(const Delivery &d,int http,const char *body,size_t len) {
    if (!ready) return Result::io;
    const unsigned i=d.station;
    if (i>=bound || !lanes[i].count) return Result::receipt;
    auto &l=lanes[i];
    Byte s[S]; Delivery head={};
    if (front(i,s,head)!=Result::ok) return Result::io;
    trapbridge::Journal r={};
    memcpy(r.sensor,head.id,49); r.count=1; r.events[0]=head.event;
    if (memcmp(d.id,head.id,49) || !site::acceptReceipt(r,d.event.seq,http,body,len))
      return Result::receipt;
    put(s+98,l.count-1);
    if (l.count==1) put(s+100,Nil);
    if (!commit(i,s,l.head)) return fault();
    unsigned old=l.head;
    l.head=next[old]; next[old]=Free; --l.count; --used;
    return Result::ok;
  }
};
} // namespace linestore
