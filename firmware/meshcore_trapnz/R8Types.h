// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "TankFrame.h"
#include "LineStore.h"

namespace r8 {
constexpr unsigned MaxStations=256, Events=8192, PerStation=2048, Reserve=512;
constexpr uint32_t FreshMs=120000;
inline bool due(uint32_t now,uint32_t when) { return int32_t(now-when)>=0; }
struct Retry {
  uint32_t last=0, wait=0;
  bool open(uint32_t now) const { return !wait || now-last>=wait; }
  void fail(uint32_t now) {
    last=now;
    wait=wait>=450000u?900000u:wait?wait*2:30000u;
  }
  void reset() { wait=0; }
};
// A separate sequence space and freshness budget per tank. Never put gauges
// into the durable alarm pool. Replacing a measurement supersedes its retry.
struct Tank {
  tankgw::Sequence seen;
  tankgw::Report value={};
  uint32_t arrived=0, utc=0;
  bool pending=false;
  bool accept(const char *text,bool direct,uint32_t now,uint32_t seconds) {
    tankgw::Report r={};
    if (!direct || !tankgw::parse(text,r) || !seen.accept(r)) return false;
    value=r; arrived=now; utc=seconds; pending=true;
    return true;
  }
  bool fresh(uint32_t now) {
    if (now-arrived>=FreshMs) pending=false;
    return pending;
  }
  bool prepare(const char *id,uint32_t now,uint32_t clock,char *body,size_t n) {
    if (!fresh(now) || !trapbridge::sensorId(id)) return false;
    // A cold boot can lack UTC until the first secure delivery session.
    if (!utc && clock>=1796083200u) utc=clock-(now-arrived)/1000;
    if (utc<1796083200u || utc>=2145916800u) return false;
    time_t t=utc;
    struct tm parts={};
#ifdef _WIN32
    if (gmtime_s(&parts,&t)) return false;
#else
    if (!gmtime_r(&t,&parts)) return false;
#endif
    char date[24];
    if (!strftime(date,sizeof date,"%Y-%m-%dT%H:%M:%SZ",&parts)) return false;
    const int k=snprintf(body,n,"{\"event\":\"TankReading\",\"network\":\"MeshCore\","
        "\"sensor_id\":\"%s\",\"boot\":\"%s\",\"sequence\":%lu,\"date\":\"%s\","
        "\"mv\":%d,\"depth_mm\":%d,\"status\":\"%s\"}", id,value.boot,
        static_cast<unsigned long>(value.seq),date,value.mv,value.depth,value.status);
    return k>0 && size_t(k)<n;
  }
  bool matches(const tankgw::Report &r) const {
    return value.seq==r.seq && !strcmp(value.boot,r.boot);
  }
};
inline bool receipt(const char *id,const char *boot,uint32_t seq,int http,const char *p,size_t n) {
  if (!p || (http!=200 && http!=201)) return false;
  char expected[88];
  int k=snprintf(expected,sizeof expected,"STORED %s %s%s%lu",id,boot?boot:"",boot?" ":"",
                 static_cast<unsigned long>(seq));
  return k>0 && size_t(k)<sizeof expected && size_t(k)==n && !memcmp(expected,p,n);
}

struct Policy {
  uint32_t interval;
  uint16_t low,critical;
  char name[25], ntp[16];
  bool valid() const {
    if (name[24] || ntp[15] || (*ntp && !site::privateIP(ntp))) return false;
    if (*name && (!trapbridge::sensorId(name) || strchr(name,'.'))) return false;
    if (interval<300 || interval>86400) return false;
    return (!low && !critical) || (critical>=2000 && low>critical && low<=6000);
  }
};
enum Power : uint8_t { P_UNKNOWN, P_NORMAL, P_LOW, P_CRITICAL };
inline const char *label(Power v) {
  return v==P_CRITICAL?"critical":v==P_LOW?"low":v==P_NORMAL?"normal":"unknown";
}
struct Battery {
  Power state=P_UNKNOWN, candidate=P_UNKNOWN;
  uint8_t count=0;
  bool sample(const Policy &p,unsigned mv) {
    if (!p.low || !mv || mv>6000) { state=candidate=P_UNKNOWN; count=0; return false; }
    Power next=mv<=p.critical || (state==P_CRITICAL && mv<p.critical+100u) ? P_CRITICAL :
               mv<=p.low || (state>=P_LOW && mv<p.low+100u) ? P_LOW : P_NORMAL;
    if (candidate!=next) { count=0; candidate=next; }
    if (count<3) ++count;
    if (count!=3 || next==state) return false;
    state=next;
    return true;
  }
};
// Keep routine work from extending a low-power deadline indefinitely.
inline uint32_t batchDelay(Power state,bool urgent) {
  if (state==P_CRITICAL) return 900000u;
  if (state==P_LOW) return 300000u;
  return urgent?0:30000u;
}
} // namespace r8
