// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "BridgeCore.h"

namespace site {
using namespace trapbridge;
struct Device { char key[65], id[49]; };
struct Config {
  uint32_t version;
  char ssid[33], wifi[64], host[16], token[65], ca[1801];
  uint16_t port, count;
  Device devices[MaxSensors];
};
constexpr uint32_t Version=0x44350101;

// Update mode expires after ten minutes without an authenticated upload chunk.
struct Maintenance {
  bool active;
  uint32_t last;
  bool expired(uint32_t now) const {
    return active && uint32_t(now-last)>=600000u;
  }
  bool chunk(uint32_t now) {
    if (!active || expired(now)) return false;
    last=now;
    return true;
  }
};

inline bool privateIP(const char *s) {
  unsigned oct[4]={};
  for (unsigned i=0;i<4;++i) {
    if (!*s || (*s=='0' && s[1] && s[1]!='.')) return false;
    if (*s<'0' || *s>'9') return false;
    while (*s>='0' && *s<='9') {
      oct[i]=oct[i]*10+unsigned(*s++-'0');
      if (oct[i]>255) return false;
    }
    if (i<3 && *s++!='.') return false;
  }
  return !*s && (oct[0]==10 || (oct[0]==192 && oct[1]==168) ||
                    (oct[0]==172 && oct[1]>=16 && oct[1]<32));
}

inline bool valid(const Config &c, Peer *peers) {
  if (c.version!=Version || !c.count || c.count>MaxSensors || !c.port ||
      c.ssid[32] || !c.ssid[0] || c.wifi[63] || strlen(c.wifi)<8 ||
      c.host[15] || !privateIP(c.host) || c.token[64] || c.ca[1800]) return false;
  bool any=false;
  for (unsigned i=0;i<64;++i) {
    if (hexDigit(c.token[i])<0 || (c.token[i]>='A' && c.token[i]<='F')) return false;
    if (c.token[i]!='0') any=true;
  }
  const char footer[]="-----END CERTIFICATE-----\n";
  const size_t n=strlen(c.ca);
  if (!any || n<64 || strncmp(c.ca,"-----BEGIN CERTIFICATE-----\n",28) ||
      strcmp(c.ca+n-(sizeof footer-1),footer) || strstr(c.ca+1,"-----BEGIN")) return false;
  Binding bindings[MaxSensors];
  for (unsigned i=0;i<c.count;++i) {
    const Device &d=c.devices[i];
    if (d.id[48] || d.key[64]) return false;
    bindings[i]={d.key,d.id};
  }
  return configure(peers,bindings,c.count);
}

// Never retarget a queue or reset its replay window during USB provisioning.
inline bool compatible(const Config &old, const Config &next) {
  if (next.count<old.count || old.port!=next.port || strcmp(old.host,next.host) ||
      strcmp(old.ca,next.ca)) return false;
  for (unsigned i=0;i<old.count;++i) {
    if (strcmp(old.devices[i].key,next.devices[i].key) ||
        strcmp(old.devices[i].id,next.devices[i].id)) return false;
  }
  return true;
}

inline bool decode(const char *src, char *dst, size_t cap, bool pem=false) {
  const size_t n=strlen(src);
  if (!n || n%2 || n/2>=cap) return false;
  for (size_t i=0;i<n;i+=2) {
    int a=hexDigit(src[i]), b=hexDigit(src[i+1]);
    if (a<0 || b<0) return false;
    char c=char(a*16+b);
    if (!c || c=='\r' || (!pem && c=='\n')) return false;
    *dst++=c;
  }
  *dst=0;
  return true;
}

// Input is a NUL-terminated, mutable local command after the "site " prefix.
// Callers discard all staged bytes on a single failed command.
inline bool stage(Config &c, char *s) {
  if (!strncmp(s,"ssid ",5)) return !c.ssid[0] && decode(s+5,c.ssid,sizeof c.ssid);
  if (!strncmp(s,"wifi ",5)) return !c.wifi[0] && decode(s+5,c.wifi,sizeof c.wifi);
  if (!strncmp(s,"token ",6)) {
    if (c.token[0] || strlen(s+6)!=64) return false;
    strcpy(c.token,s+6);
    return true;
  }
  if (!strncmp(s,"ca ",3)) {
    const size_t n=strlen(c.ca);
    return strlen(s+3)<=120 && decode(s+3,c.ca+n,sizeof c.ca-n,true);
  }
  if (!strncmp(s,"host ",5)) {
    char *port=strchr(s+5,' ');
    if (!port || c.port) return false;
    *port++=0;
    uint32_t p;
    if (!privateIP(s+5) || !number(port,p) || !p || p>65535) return false;
    strcpy(c.host,s+5);
    c.port=uint16_t(p);
    return true;
  }
  if (!strncmp(s,"peer ",5) && c.count<MaxSensors) {
    char *id=strchr(s+5,' ');
    if (!id || id-s!=69 || !sensorId(id+1)) return false;
    *id++=0;
    Device &d=c.devices[c.count++];
    strcpy(d.key,s+5);
    strcpy(d.id,id);
    return true;
  }
  return false;
}

inline bool acceptReceipt(Journal &next, uint32_t seq, int code, const char *data, size_t len) {
  if (!next.count || next.phase!=READY || next.events[0].seq!=seq ||
      (code!=200 && code!=201) || !data) return false;
  char expected[72];
  const int n=snprintf(expected,sizeof expected,"STORED %s %lu",
                       next.sensor,static_cast<unsigned long>(seq));
  if (n<=0 || size_t(n)>=sizeof expected || len!=size_t(n) || memcmp(expected,data,len)) return false;
  // The local receiver commits before replying and compares exact bytes on retry.
  // Only remove the matching head of a copy. The caller must persist it before use.
  next.phase=IN_FLIGHT;
  finish(next,201);
  return true;
}
} // namespace site
