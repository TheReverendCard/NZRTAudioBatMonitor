// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace trapbridge {
enum Kind : uint8_t { SET, SPRUNG, HEARTBEAT, BAIT };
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
  if (strncmp(s,"TN1,",4)) return false;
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
  else return false;
  if (e.kind!=BAIT && bait) return false;
  e.mv=uint16_t(mv); e.bait=uint16_t(bait); out=e;
  return true;
}
inline bool sensorId(const char *s) {
  const size_t n=strlen(s);
  if (!n || n>48) return false;
  for (;*s;++s) if (!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||
                      (*s>='0'&&*s<='9')||*s=='-'||*s=='_'||*s=='.')) return false;
  return true;
}
inline bool payload(const Event &e, const char *id, char *out, size_t n) {
  if (!sensorId(id) || e.kind>BAIT || e.state>2) return false;
  time_t t=e.utc;
  struct tm tm={};
  char date[24], status[28]="", volts[38]="", bait[28]="";
  if (!gmtime_r(&t,&tm) || !strftime(date,sizeof date,"%Y-%m-%dT%H:%M:%SZ",&tm)) return false;
  if (e.state) snprintf(status,sizeof status,",\"status\":\"%s\"",e.state==1?"Set":"Sprung");
  if (e.mv) snprintf(volts,sizeof volts,",\"battery_voltage\":%u.%03u",unsigned(e.mv/1000),unsigned(e.mv%1000));
  if (e.kind==BAIT) snprintf(bait,sizeof bait,",\"bait_level\":%u",unsigned(e.bait));
  const char* kind[]={"Set","Sprung","Heartbeat","Baitlevel"};
  int wrote=snprintf(out,n,"{\"sensor_id\":\"%s\",\"date\":\"%s\",\"event\":\"%s\","
    "\"network\":\"MeshCore\",\"sequence\":%lu%s%s%s}",id,date,kind[e.kind],
    static_cast<unsigned long>(e.seq),status,volts,bait);
  return wrote>=0 && size_t(wrote)<n;
}

constexpr uint32_t Magic=0x544e0101;
enum Phase : uint8_t { READY, IN_FLIGHT, NEEDS_REVIEW };
enum Intake : uint8_t { ACCEPTED, DUPLICATE_OR_OLDER, FULL, OUT_OF_ORDER_TIME };
struct Journal {
  uint32_t magic, high, lastUtc;
  uint8_t count, phase;
  Event events[8];
  uint8_t owner[32];
  char sensor[49];
};
inline Intake append(Journal &j, const Event &e) {
  if (e.seq<=j.high) return DUPLICATE_OR_OLDER;
  if (e.utc<j.lastUtc) return OUT_OF_ORDER_TIME;
  if (j.count>=8) return FULL;
  j.events[j.count++]=e; j.high=e.seq; j.lastUtc=e.utc; return ACCEPTED;
}
inline void finish(Journal &j, int http) {
  if (http==201 && j.count) {
    --j.count;
    memmove(j.events,j.events+1,j.count*sizeof(Event));
    j.phase=READY;
  } else { j.phase=NEEDS_REVIEW; }
}
} // namespace trapbridge
