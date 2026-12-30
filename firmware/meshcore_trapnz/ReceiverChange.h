// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SiteCore.h"

namespace site {
// RAM only. The active configuration and every journal stay intact until an
// authenticated, verified change is committed. Caller serialises transitions.
struct ReceiverChange {
  enum Phase { IDLE, EDIT, PROBE, FAILED, VERIFIED };
  Phase phase;
  uint8_t owner[32];
  char host[16], ca[1801], digest[65], code[9];
  uint16_t port;
  unsigned lines;
  uint32_t started;
  bool terminal, checkOnly;
  int result;

  void clear() { memset(this,0,sizeof *this); }
  bool owned(const uint8_t *key) const {
    return phase!=IDLE && key && !memcmp(key,owner,sizeof owner);
  }
  bool expired(uint32_t now) const {
    return phase!=IDLE && uint32_t(now-started)>=600000u;
  }
  bool begin(const uint8_t *key, const char *ip, uint32_t p, uint32_t now, bool check=false) {
    if (!key || phase!=IDLE || !privateIP(ip) || !p || p>65535) return false;
    clear();
    memcpy(owner,key,sizeof owner);
    strcpy(host,ip);
    port=uint16_t(p);
    started=now;
    checkOnly=check;
    phase=EDIT;
    return true;
  }
  bool addLine(unsigned index, const char *s) {
    const char header[]="-----BEGIN CERTIFICATE-----\n";
    const char footer[]="-----END CERTIFICATE-----\n";
    size_t len=strlen(s);
    if (phase!=EDIT || checkOnly || !len || len>64 || len%4 || index>lines) return false;
    size_t pad=0;
    for (size_t i=0;i<len;++i) {
      char c=s[i];
      if (c=='=') { if (++pad>2) return false; }
      else if (pad || !((c>='A' && c<='Z') || (c>='a' && c<='z') ||
                        (c>='0' && c<='9') || c=='+' || c=='/')) return false;
    }
    // Replaying an identical numbered line after a lost reply is harmless.
    size_t offset=(sizeof header-1)+size_t(index)*65;
    if (offset+len+1+sizeof footer>sizeof ca) return false;
    if (index<lines) return !memcmp(ca+offset,s,len) && ca[offset+len]=='\n';
    if (terminal) return false;
    if (!lines) memcpy(ca,header,sizeof header-1);
    memcpy(ca+offset,s,len);
    ca[offset+len]='\n';
    memcpy(ca+offset+len+1,footer,sizeof footer);
    ++lines;
    terminal=pad || len!=64;
    return true;
  }
  bool probe(const Config &current) {
    if (phase!=EDIT && phase!=FAILED) return false;
    if (!lines) strcpy(ca,current.ca); // port change or a check of the live profile
    if (strlen(ca)<64) return false;
    phase=PROBE;
    result=0;
    code[0]=digest[0]=0;
    return true;
  }
  void finishProbe(int status, const char *hash, const char *confirmation, uint32_t now) {
    if (phase!=PROBE) return;
    if (expired(now)) { clear(); return; }
    result=status;
    if (status!=200 || strlen(hash)!=64 || strlen(confirmation)!=8) {
      phase=FAILED;
      return;
    }
    strcpy(digest,hash);
    strcpy(code,confirmation);
    phase=VERIFIED;
  }
  bool permits(const uint8_t *key, const char *confirmation, bool move,
               unsigned queued, uint32_t now) const {
    return owned(key) && phase==VERIFIED && !checkOnly && !expired(now) &&
           (queued!=0)==move && !strcmp(code,confirmation);
  }
  void copyEndpoint(Config &out) const {
    memcpy(out.host,host,sizeof host);
    out.port=port;
    memcpy(out.ca,ca,sizeof ca);
  }
};
} // namespace site
