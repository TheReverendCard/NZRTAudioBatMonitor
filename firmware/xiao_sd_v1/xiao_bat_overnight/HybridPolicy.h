#pragma once
#include "DeliveryPlan.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace Hybrid {
enum class Mode : uint8_t { Unchanged=0, Morning=1, Near=2 };
inline const char *label(Mode m){return m==Mode::Near ? "near-event" : "morning";}
inline Mode decode(const char *s, size_t n) {
  if(n==7 && !memcmp(s,"morning",7))return Mode::Morning;
  if(n==10 && !memcmp(s,"near-event",10))return Mode::Near;
  return Mode::Unchanged;
}
// The LAN receiver uses a second port on the same host. Do not accept a
// remotely supplied URL, follow redirects or send the bearer to another host.
inline bool controlURL(const char *base, char *out, size_t capacity) {
  if(strncmp(base,"http://",7))return false;
  const char *host=base+7;
  size_t n=strcspn(host,":/");
  if(!n || n>120 || strspn(host,"0123456789.-ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")!=n)return false;
  const char *p=host+n;
  if(*p==':'){++p;size_t m=strspn(p,"0123456789");if(m<1||m>5)return false;p+=m;}
  if(*p && strcmp(p,"/"))return false;
  const char suffix[]=":8769/stream-upload-timing";
  if(7+n+sizeof(suffix)>capacity)return false;
  memcpy(out,base,7+n);memcpy(out+7+n,suffix,sizeof(suffix));
  return true;
}
enum class Route { Ignore, Morning, Busy, Cooling, Try };
struct Policy {
  Mode mode=Mode::Near;
  uint8_t consecutive=0;
  uint64_t resumeUs=0;
  bool captureHold=false;
  void finish(bool success,uint64_t now){
    if(success){consecutive=0;resumeUs=0;return;}
    if(consecutive<7)++consecutive;
    if(consecutive>=3)resumeUs=now+uint64_t(DeliveryPlan::retrySeconds(consecutive-2))*1000000ULL;
  }
  Route choose(bool event, bool valid, bool eligible, bool ready, bool busy, uint64_t now)const{
    if(!event||!valid||!eligible)return Route::Ignore;
    if(mode==Mode::Morning||!ready||captureHold)return Route::Morning;
    if(now<resumeUs)return Route::Cooling;
    return busy ? Route::Busy : Route::Try;
  }
};
}

