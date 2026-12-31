// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SiteCore.h"
#include "BatActivity.h"

// R8 bench storage, independent of the deployed Config, Journal and NVS slots.
// Serialize calls. The adapter must provide an exclusive byte range, durable
// ordered writes on success and atomic one-byte marker replacement (old or
// new even on error). Larger failed writes may tear within their range.
// After any I/O error, remount before retrying the SAME event. A published
// redo can commit during recovery. Never acknowledge an uncertain result.
namespace linestore {
using Byte=uint8_t;
enum class Result { ok, invalid, conflict, unknown, duplicate, old, gap,
                    full, quota, reserved, empty, receipt, io, paused };
enum class Role : Byte { trap=1, acoustic=2, tank=3 };
struct Station {
  Byte key[32];
  char id[49];
  Role role;
  uint32_t high, through, lastUtc;
  uint16_t index, count;
  Byte lastState;
  bool paused;
};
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
// Station: key[32], id[49], state, high, utc, count, tail, role, paused,
//          contiguous replay floor, seen bits, last confirmed event, CRC.
// Slot: owner+1, previous slot, seq, utc, mV, bait, kind, state, late, CRC.
// A tail links backwards exactly count times. The oldest record's predecessor
// can already have been recycled. The forward index is rebuilt on mount.
template<class Media, unsigned Stations, unsigned Slots, unsigned Quota, unsigned Reserve,
         bool ReserveAcoustic=true>
class Store {
  static_assert(Stations && Stations<65535 && Slots && Slots<65535,"index range");
  static_assert(Reserve<Slots && Quota && Quota<=Slots,"queue limits");
  static constexpr unsigned Window=512, Last=100+Window/8;
  static constexpr unsigned S=Last+14+4, Q=23, Redo=4+S+Q+4, Base=17+Redo;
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
    memcpy(b,"LNS2",4);
    put(b+4,Stations); put(b+6,Slots); put(b+8,Quota); put(b+10,Reserve);
    put(b+12,crc(b,12),4);
  }
  Result fault() { ready=false; return Result::io; }
  bool load(unsigned off,Byte *p,unsigned n) {
    return media.read(off,p,n) && crc(p,n-4,off)==get(p+n-4,4);
  }
  // Verify before publishing and before releasing a committed redo. Reading
  // through a cache is not a substitute for the adapter's durability contract.
  bool checked(unsigned off,const Byte *p,unsigned n) {
    Byte verify[Redo];
    return n<=sizeof verify && media.write(off,p,n) &&
           media.read(off,verify,n) && !memcmp(verify,p,n);
  }
  bool save(unsigned off,Byte *p,unsigned n) {
    put(p+n-4,crc(p,n-4,off),4);
    return checked(off,p,n);
  }
  bool replay() {
    Byte b[Redo], marker=0;
    if (!load(17,b,Redo)) return false;
    const unsigned i=get(b), j=get(b+2);
    if (i>=Stations || (j!=Nil && j>=Slots)) return false;
    return save(station(i),b+4,S) &&
           (j==Nil || save(slot(j),b+4+S,Q)) && checked(16,&marker,1);
  }
  bool commit(unsigned i,const Byte *s,unsigned j=Nil,const Byte *q=nullptr) {
    Byte b[Redo]={}, marker=1;
    put(b,i); put(b+2,j); memcpy(b+4,s,S-4);
    if (q) memcpy(b+4+S,q,Q-4);
    return save(17,b,Redo) && checked(16,&marker,1) && replay();
  }
  static char *name(Byte *s) { return reinterpret_cast<char *>(s+32); }
  static bool keyOk(const Byte *k) {
    if (k) for (unsigned i=0;i<32;++i) if (k[i]) return true;
    return false;
  }
  static bool validRole(Role role) {
    return role==Role::trap || role==Role::acoustic || role==Role::tank;
  }
  static bool accepts(Role role,const trapbridge::Event &e) {
    if (role==Role::acoustic)
      return e.kind==site::BatActivity || (e.kind==trapbridge::HEARTBEAT && !e.state);
    // Tank readings have their own freshness and boot-tag rules.
    return role==Role::trap && e.kind<=trapbridge::VIBRATION && e.kind!=trapbridge::BAIT;
  }
  static void encode(Byte *p,const trapbridge::Event &e) {
    put(p,e.seq,4); put(p+4,e.utc,4); put(p+8,e.mv); put(p+10,e.bait);
    p[12]=e.kind; p[13]=e.state;
  }
  static trapbridge::Event decodeEvent(const Byte *p) {
    return {get(p,4),get(p+4,4),uint16_t(get(p+8)),uint16_t(get(p+10)),p[12],p[13]};
  }
  static bool equals(const Byte *p,const trapbridge::Event &e) {
    Byte buf[14];
    encode(buf,e);
    return !memcmp(p,buf,sizeof buf);
  }
  // The window is anchored immediately beyond the contiguous prefix, never
  // behind the highest sequence. A jump cannot age out a missing observation.
  static unsigned octet(uint32_t seq) { return 100+((seq-1)%Window)/8; }
  static Byte mask(uint32_t seq) { return Byte(1u<<((seq-1)%8)); }
  static bool seen(const Byte *s,uint32_t seq) {
    const uint32_t floor=get(s+96,4);
    return seq && (seq<=floor || (seq-floor<=Window && (s[octet(seq)]&mask(seq))));
  }
  static void advance(Byte *s) {
    uint32_t floor=get(s+96,4);
    while (floor<UINT32_MAX && (s[octet(floor+1)]&mask(floor+1))) {
      ++floor;
      s[octet(floor)]&=Byte(~mask(floor));
    }
    put(s+96,floor,4);
  }
  static bool seed(Byte *s,const trapbridge::Journal &j) {
    trapbridge::Peer peer={{},name(s)};
    memcpy(peer.key,s,32);
    if (!trapbridge::matches(j,peer,false) || j.phase!=trapbridge::READY || j.count ||
        (j.high<64 && (j.seen>>j.high)) ||
        (j.high ? !site::validBatActivity(j.high,j.lastUtc,0) : (j.lastUtc || j.lastState)) ||
        Role(s[94])==Role::tank || (Role(s[94])==Role::acoustic && j.lastState)) return false;
    s[81]=j.lastState; put(s+82,j.high,4); put(s+86,j.lastUtc,4);
    // r7 has forgotten all older decisions. Keep that prefix closed.
    put(s+96,j.high>64 ? j.high-64 : 0,4);
    for (unsigned k=0;k<64 && k<j.high;++k)
      if ((j.seen>>k)&1) s[octet(j.high-k)]|=mask(j.high-k);
    advance(s);
    return true;
  }
  Result locate(const Byte *key,unsigned &i,Byte *s) {
    if (!ready) return Result::io;
    if (!keyOk(key)) return Result::invalid;
    const uint32_t hash=crc(key,32);
    for (i=0;i<bound;++i) if (lanes[i].hash==hash) {
      if (!load(station(i),s,S)) return fault();
      if (!memcmp(s,key,32)) return Result::ok;
    }
    return Result::unknown;
  }
  static void summary(unsigned i,const Byte *s,Station &out) {
    memcpy(out.key,s,32); memcpy(out.id,s+32,49);
    out.role=Role(s[94]); out.high=get(s+82,4); out.through=get(s+96,4);
    out.lastUtc=get(s+86,4); out.index=uint16_t(i); out.count=uint16_t(get(s+90));
    out.lastState=s[81]; out.paused=s[95]!=0;
  }
  // A duplicate means the COMPLETE retained payload matched. Earlier drained
  // events have only a replay bit, so they can never obtain a new positive ACK.
  Result reconcile(unsigned i,const Byte *s,const trapbridge::Event &e) {
    if (get(s+Last,4)==e.seq)
      return equals(s+Last,e) ? Result::duplicate : Result::conflict;
    Byte q[Q];
    for (unsigned j=lanes[i].head;j!=Nil;j=next[j]) {
      if (j>=Slots || !load(slot(j),q,Q) || get(q)!=i+1) return fault();
      if (get(q+4,4)==e.seq) return equals(q+4,e) ? Result::duplicate : Result::conflict;
    }
    return Result::old;
  }
  Result front(unsigned i,Byte *s,Delivery &d) {
    Byte q[Q];
    if (!load(station(i),s,S) || !load(slot(lanes[i].head),q,Q) || get(q)!=i+1)
      return fault();
    d.station=uint16_t(i); memcpy(d.id,s+32,49);
    d.event=decodeEvent(q+4);
    d.late=q[18]!=0;
    return Result::ok;
  }
public:
  static constexpr unsigned bytes=Base+Stations*S+Slots*Q;
  explicit Store(Media &m):media(m) {}
  unsigned registered() const { return bound; }
  unsigned queued() const { return used; }
  bool mounted() const { return ready; }

  // Use only while the caller holds the storage lock.  A clean remount of
  // the same medium must reproduce every station key hash and queue chain.
  bool adopt(const Store &other) {
    if (&media!=&other.media || !other.ready || bound!=other.bound || used!=other.used)
      return false;
    for (unsigned i=0;i<bound;++i)
      if (lanes[i].hash!=other.lanes[i].hash || lanes[i].head!=other.lanes[i].head ||
          lanes[i].count!=other.lanes[i].count) return false;
    if (memcmp(next,other.next,sizeof next)) return false;
    ready=true;  // identical index, preserve scan and scheduling cursor
    return true;
  }

  // Only initialise fresh, erased storage. Never auto-format on mount error.
  bool create() {
    if (ready) return false;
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
    return checked(0,buf,17) && mount();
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
      const uint32_t high=get(b+82,4), floor=get(b+96,4);
      if (i!=bound || b[80] || !trapbridge::sensorId(name(b)) ||
          !validRole(Role(b[94])) || b[95]>1 || b[81]>2 ||
          floor>high || high-floor>Window || (high && !seen(b,high)) ||
          (floor<UINT32_MAX && seen(b,floor+1))) return false;
      ++bound;
      unsigned j=get(b+92), count=get(b+90);
      if (count>Quota || (!count && j!=Nil)) return false;
      uint16_t newer=Nil;
      for (unsigned k=0;k<count;++k) {
        if (j>=Slots || next[j]!=Free || !load(slot(j),q,Q) || get(q)!=i+1 ||
            !seen(b,get(q+4,4)) || !accepts(Role(b[94]),decodeEvent(q+4)) || q[18]>1) return false;
        next[j]=newer; newer=uint16_t(j); j=get(q+2); ++used;
      }
      lanes[i]={crc(b,32),newer,uint16_t(count)};
    }
    for (unsigned j=0;j<Slots;++j)
      if (next[j]==Free && (!load(slot(j),q,Q) || get(q))) return false;
    ready=true;
    return true;
  }
  // Validate the complete import before creating media and again on readback.
  // A matching high-water mark alone does not prove that holes were preserved.
private:
  static bool trialImage(Byte *s,const trapbridge::Journal &j,bool paused) {
    if (!keyOk(j.owner) || !trapbridge::sensorId(j.sensor)) return false;
    memset(s,0,S); memcpy(s,j.owner,32); strcpy(name(s),j.sensor);
    put(s+92,Nil); s[94]=Byte(Role::acoustic); s[95]=paused;
    return seed(s,j);
  }
public:
  static bool canImport(const trapbridge::Journal &j) {
    Byte s[S];
    return trialImage(s,j,false);
  }
  bool exactImport(const trapbridge::Journal &j,bool paused) {
    Byte expected[S], actual[S];
    return ready && bound==1 && !used && trialImage(expected,j,paused) &&
           load(station(0),actual,S) && !memcmp(expected,actual,S-4);
  }
  // The trial may have progressed, filled gaps or changed pause state.
  // Never accept a different first binding or forget a migrated decision.
  bool retainsImport(const trapbridge::Journal &j) {
    Byte seedImage[S], actual[S];
    if (!ready || !bound || !trialImage(seedImage,j,false) || !load(station(0),actual,S) ||
        memcmp(seedImage,actual,81) || Role(actual[94])!=Role::acoustic ||
        get(actual+82,4)<j.high || get(actual+86,4)<j.lastUtc ||
        get(actual+96,4)<get(seedImage+96,4)) return false;
    for (unsigned k=0;k<64 && k<j.high;++k)
      if (((j.seen>>k)&1) && !seen(actual,j.high-k)) return false;
    return true;
  }
  Result describe(unsigned i,Station &out) {
    if (!ready) return Result::io;
    if (i>=bound) return Result::unknown;
    Byte s[S];
    if (!load(station(i),s,S)) return fault();
    summary(i,s,out);
    return Result::ok;
  }
  Result lookup(const Byte *key,Station &out) {
    Byte s[S];
    unsigned i=0;
    const Result r=locate(key,i,s);
    if (r==Result::ok) summary(i,s,out);
    return r;
  }
  // Pausing closes admission but does not strand previously accepted work.
  Result pause(unsigned i,bool value) {
    if (!ready) return Result::io;
    if (i>=bound) return Result::unknown;
    Byte s[S];
    if (!load(station(i),s,S)) return fault();
    if (s[95]==Byte(value)) return Result::ok;
    s[95]=Byte(value);
    return commit(i,s) ? Result::ok : fault();
  }
  Result enrol(const Byte *key,const char *id,Role role) {
    return bindStation(key,id,role,nullptr);
  }
  Result enrol(const Byte *key,const char *id,Role role,const trapbridge::Journal &drained) {
    return bindStation(key,id,role,&drained);
  }
private:
  // Bindings are immutable. A replacement needs a distinct deployment ID.
  Result bindStation(const Byte *key,const char *id,Role role,const trapbridge::Journal *legacy) {
    if (!ready) return Result::io;
    if (!keyOk(key) || !trapbridge::sensorId(id) || !validRole(role)) return Result::invalid;
    Byte s[S];
    for (unsigned i=0;i<bound;++i) {
      if (!load(station(i),s,S)) return fault();
      if (!memcmp(key,s,32) || !strcmp(name(s),id)) return Result::conflict;
    }
    if (bound==Stations) return Result::full;
    memset(s,0,S); memcpy(s,key,32); strcpy(name(s),id); put(s+92,Nil); s[94]=Byte(role);
    if (legacy && !seed(s,*legacy)) return Result::invalid;
    if (!commit(bound,s)) return fault();
    lanes[bound++]={crc(key,32),Nil,0};
    return Result::ok;
  }
public:
  // Only accept the full identity from an authenticated sensor callback.
  Result ingest(const Byte *key,const char *text) {
    if (!ready) return Result::io;
    trapbridge::Event e={};
    if (!keyOk(key) || !site::parseField(text,e) || e.kind==trapbridge::BAIT)
      return Result::invalid;
    Byte s[S], q[Q]={};
    unsigned i=0;
    const Result found=locate(key,i,s);
    if (found!=Result::ok) return found;
    if (s[95]) return Result::paused;
    if (!accepts(Role(s[94]),e)) return Result::invalid;
    auto &l=lanes[i];
    if (seen(s,e.seq)) return reconcile(i,s,e);
    if (e.seq-get(s+96,4)>Window) return Result::gap;
    if (used==Slots) return Result::full;
    if (l.count==Quota) return Result::quota;
    const bool urgent=e.kind==trapbridge::SPRUNG || (ReserveAcoustic && e.kind==site::BatActivity);
    if (used>=Slots-Reserve && !urgent) return Result::reserved;
    while (next[scan]!=Free) scan=(scan+1)%Slots;
    const unsigned tail=get(s+92);
    const uint32_t high=get(s+82,4);
    const bool late=e.seq<high || e.utc<get(s+86,4);
    put(q,i+1); put(q+2,tail); encode(q+4,e); q[18]=Byte(late);
    if (e.seq>high) put(s+82,e.seq,4);
    if (!late) {
      put(s+86,e.utc,4);
      if (e.state) s[81]=e.state;
    }
    s[octet(e.seq)]|=mask(e.seq);
    advance(s);
    put(s+90,l.count+1); put(s+92,scan);
    if (!commit(i,s,scan,q)) return fault();
    if (l.count) next[tail]=uint16_t(scan);
    else l.head=uint16_t(scan);
    next[scan]=Nil; ++l.count; ++used;
    return Result::ok;
  }
  // Advance even when this head is blocked. No dequeue until confirmation.
  Result poll(Delivery &d) {
    return poll(d,[](unsigned) { return true; });
  }
  template<class Eligible>
  Result poll(Delivery &d,Eligible eligible) {
    if (!ready) return Result::io;
    Byte s[S];
    for (unsigned k=0;k<bound;++k) {
      unsigned i=cursor;
      cursor=(cursor+1)%bound;
      if (lanes[i].count && eligible(i)) return front(i,s,d);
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
    encode(s+Last,head.event);
    if (memcmp(d.id,head.id,49) || d.late!=head.late || !equals(s+Last,d.event) ||
        !site::acceptReceipt(r,d.event.seq,http,body,len))
      return Result::receipt;
    put(s+90,l.count-1);
    if (l.count==1) put(s+92,Nil);
    if (!commit(i,s,l.head)) return fault();
    unsigned old=l.head;
    l.head=next[old]; next[old]=Free; --l.count; --used;
    return Result::ok;
  }
};
} // namespace linestore
