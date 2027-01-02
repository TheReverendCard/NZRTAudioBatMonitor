// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace trapbridge {
enum Kind : uint8_t { SET, SPRUNG, HEARTBEAT, BAIT, VIBRATION };
struct Event {
  uint32_t seq, utc;
  uint16_t mv, bait;
  uint8_t kind, state; // 0 unknown, 1 set, 2 sprung
};
inline bool number(const char* s, uint32_t &out) {
  if (!*s || (s[0]=='0' && s[1])) return false;
  out=0;
  for (; *s; ++s) {
    if (*s<'0' || *s>'9' || out>(UINT32_MAX-uint32_t(*s-'0'))/10) return false;
    out=out*10+uint32_t(*s-'0');
  }
  return true;
}
inline bool parse(const char* s, Event &out) {
  if (!s || strncmp(s,"TN1,",4)) return false;
  char b[76];
  if (strlen(s+4)>=sizeof b) return false;
  strcpy(b,s+4);
  char *f[6]={b};
  for (int i=1;i<6;++i) {
    char *p=strchr(f[i-1],',');
    if (!p) return false;
    *p=0; f[i]=p+1;
  }
  if (strchr(f[5],',')) return false;
  Event e={};
  uint32_t mv=0, bait=0;
  if (!number(f[0],e.seq) || !e.seq || !number(f[1],e.utc) ||
      e.utc<1704067200u || e.utc>=2145916800u ||
      !number(f[4],mv) || (mv && (mv<1000 || mv>6000)) ||
      !number(f[5],bait) || bait>100) return false;
  if (!strcmp(f[2],"S") && !strcmp(f[3],"S")) { e.kind=SET; e.state=1; }
  else if (!strcmp(f[2],"X") && !strcmp(f[3],"X")) { e.kind=SPRUNG; e.state=2; }
  else if (!strcmp(f[2],"H")) {
    e.kind=HEARTBEAT;
    if (!strcmp(f[3],"S")) e.state=1;
    else if (!strcmp(f[3],"X")) e.state=2;
    else if (strcmp(f[3],"U")) return false;
  } else if (!strcmp(f[2],"B") && !strcmp(f[3],"U")) { e.kind=BAIT; }
  else if (!strcmp(f[2],"V") && !strcmp(f[3],"U")) { e.kind=VIBRATION; }
  else return false;
  if (e.kind!=BAIT && bait) return false;
  e.mv=uint16_t(mv); e.bait=uint16_t(bait); out=e;
  return true;
}
inline bool sensorId(const char *s) {
  if (!s) return false;
  const size_t n=strlen(s);
  if (!n || n>48) return false;
  for (;*s;++s) if (!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||
                      (*s>='0'&&*s<='9')||*s=='-'||*s=='_'||*s=='.')) return false;
  return true;
}
inline bool payload(const Event &e, const char *id, char *out, size_t n) {
  if (!sensorId(id) || e.kind>VIBRATION || e.state>2) return false;
  time_t t=e.utc;
  struct tm tm={};
  char date[24], status[28]="", volts[38]="", bait[28]="";
#ifdef _WIN32
  if (gmtime_s(&tm,&t)) return false;
#else
  if (!gmtime_r(&t,&tm)) return false;
#endif
  if (!strftime(date,sizeof date,"%Y-%m-%dT%H:%M:%SZ",&tm)) return false;
  if (e.state) snprintf(status,sizeof status,",\"status\":\"%s\"",e.state==1?"Set":"Sprung");
  if (e.mv) snprintf(volts,sizeof volts,",\"battery_voltage\":%u.%03u",unsigned(e.mv/1000),unsigned(e.mv%1000));
  if (e.kind==BAIT) snprintf(bait,sizeof bait,",\"bait_level\":%u",unsigned(e.bait));
  const char* kind[]={"Set","Sprung","Heartbeat","Baitlevel","Vibration"};
  int wrote=snprintf(out,n,"{\"sensor_id\":\"%s\",\"date\":\"%s\",\"event\":\"%s\","
    "\"network\":\"MeshCore\",\"sequence\":%lu%s%s%s}",id,date,kind[e.kind],
    static_cast<unsigned long>(e.seq),status,volts,bait);
  return wrote>=0 && size_t(wrote)<n;
}

constexpr unsigned MaxSensors=4, Capacity=32;
struct Binding { const char *hex, *id; };
struct Peer { uint8_t key[32]; const char *id; };
inline int hexDigit(char c) {
  if (c>='0' && c<='9') return c-'0';
  if (c>='a' && c<='f') return c-'a'+10;
  if (c>='A' && c<='F') return c-'A'+10;
  return -1;
}
inline int lookup(const Peer *peers, size_t count, const uint8_t *key) {
  if (key) for (size_t i=0;i<count;++i)
    if (!memcmp(peers[i].key,key,32)) return int(i);
  return -1;
}
inline bool configure(Peer *peers, const Binding *bindings, size_t count) {
  if (!count || count>MaxSensors) return false;
  for (size_t i=0;i<count;++i) {
    const char *hex=bindings[i].hex;
    if (!hex || strlen(hex)!=64 || !sensorId(bindings[i].id)) return false;
    uint8_t any=0;
    for (unsigned k=0;k<32;++k) {
      int hi=hexDigit(hex[k*2]), lo=hexDigit(hex[k*2+1]);
      if (hi<0 || lo<0) return false;
      peers[i].key[k]=uint8_t(hi*16+lo);
      any|=peers[i].key[k];
    }
    peers[i].id=bindings[i].id;
    if (!any || lookup(peers,i,peers[i].key)>=0) return false;
    for (size_t k=0;k<i;++k)
      if (!strcmp(peers[i].id,peers[k].id)) return false;
  }
  return true;
}

constexpr uint32_t Magic=0x544e0201;
enum Phase : uint8_t { READY, IN_FLIGHT, NEEDS_REVIEW };
enum Intake : uint8_t { ACCEPTED, DUPLICATE, TOO_OLD, FULL, OUT_OF_ORDER_TIME };
struct Journal {
  uint64_t seen; // Bit zero is high. A set bit records an already accepted sequence.
  uint32_t magic, high, lastUtc, late;
  uint8_t count, phase, lastState, live;
  uint8_t owner[32];
  char sensor[49];
  Event events[Capacity];
};
inline void initialise(Journal &j, const Peer &p, bool live) {
  memset(&j,0,sizeof j);
  j.magic=Magic; j.live=live;
  memcpy(j.owner,p.key,32);
  strcpy(j.sensor,p.id);
}
inline bool matches(const Journal &j, const Peer &p, bool live) {
  return j.magic==Magic && j.live==uint8_t(live) && j.count<=Capacity &&
    j.phase<=NEEDS_REVIEW && (j.phase==READY || j.count) &&
    j.lastState<=2 && (!j.high || (j.seen&1)) &&
    !memcmp(j.owner,p.key,32) && !memcmp(j.sensor,p.id,strlen(p.id)+1);
}
inline Intake append(Journal &j, const Event &e) {
  const bool late=e.seq<=j.high;
  const uint32_t delta=late ? j.high-e.seq : e.seq-j.high;
  if (late && delta>=64) return TOO_OLD;
  if (late && ((j.seen>>delta)&1)) return DUPLICATE;
  if ((!late && e.utc<j.lastUtc) || (late && e.utc>j.lastUtc)) return OUT_OF_ORDER_TIME;
  if (j.count>=Capacity) return FULL;
  if (late) {
    j.seen|=uint64_t(1)<<delta;
    j.late|=uint32_t(1)<<j.count; // Hold historical state for provider reconciliation.
  } else {
    j.seen=(delta>=64 ? 0 : j.seen<<delta) | 1;
    j.high=e.seq;
    j.lastUtc=e.utc;
    if (e.state) j.lastState=e.state;
  }
  j.events[j.count++]=e;
  return ACCEPTED;
}
inline bool startSubmission(Journal &j) {
  if (!j.live || !j.count || j.phase!=READY) return false;
  if (j.late&1) { j.phase=NEEDS_REVIEW; return false; }
  j.phase=IN_FLIGHT;
  return true;
}
inline void finish(Journal &j, int http) {
  if (j.phase!=IN_FLIGHT || !j.count) return;
  if (http==201) {
    --j.count;
    memmove(j.events,j.events+1,j.count*sizeof(Event));
    j.late>>=1;
    j.phase=READY;
  } else { j.phase=NEEDS_REVIEW; }
}
} // namespace trapbridge
