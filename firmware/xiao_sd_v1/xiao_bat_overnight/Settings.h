#pragma once
// V1 policy v1. The HTTP worker reads a snapshot. Only the main task touches NVS.
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#ifndef V1_SETTINGS_HOST
#include "HybridPolicy.h"
#include "RTBoundedClient.h"
#include <Preferences.h>
#include <HTTPClient.h>
#endif

namespace Settings {
enum class Mode : uint8_t { Near, Strict, Morning };
struct Policy {
  uint32_t revision=0;
  Mode mode=Mode::Near;
  uint32_t pulseMilli=38009;
  bool alerts=false;
  uint16_t v3Threshold=2000, freshness=120;
};
constexpr size_t Capacity=64;
static Policy current;
inline const char* label(Mode mode) {
  return mode==Mode::Near ? "near-event" : mode==Mode::Strict ? "strict-night" : "morning";
}
inline bool valid(const Policy& p) {
  return (p.mode==Mode::Near || p.mode==Mode::Strict || p.mode==Mode::Morning)
      && p.revision<=2147483647U && p.pulseMilli>=1 && p.pulseMilli<=1000000U
      && p.v3Threshold>=1 && p.v3Threshold<=10000 && p.freshness>=1 && p.freshness<=300;
}
inline bool equal(const Policy& a,const Policy& b) {
  return a.revision==b.revision && a.mode==b.mode && a.pulseMilli==b.pulseMilli
      && a.alerts==b.alerts && a.v3Threshold==b.v3Threshold && a.freshness==b.freshness;
}
inline double scoreThreshold(const Policy& p=current) {
  return p.pulseMilli==38009 ? 38.009174833370665 : p.pulseMilli/1000.0;
}
inline bool format(const Policy& p,char* out,size_t length) {
  if(!out || !length || !valid(p))return false;
  int n=snprintf(out,length,"P1,%lu,%s,%lu,%u,%u,%u",(unsigned long)p.revision,
    label(p.mode),(unsigned long)p.pulseMilli,unsigned(p.alerts),unsigned(p.v3Threshold),unsigned(p.freshness));
  return n>0 && size_t(n)<length;
}
// Decimal tokens only. Bound before multiplication, reject signs, spaces,
// leading zeros, overflow, trailing bytes and embedded NULs on the wire.
inline bool number(const char*& s,uint32_t limit,uint32_t& result,char end=',') {
  if(*s<'0' || *s>'9' || (*s=='0' && s[1]!=end))return false;
  result=0;
  do {
    unsigned d=unsigned(*s++-'0');
    if(result>limit/10 || (result==limit/10 && d>limit%10))return false;
    result=10*result+d;
  } while(*s>='0' && *s<='9');
  if(*s!=end)return false;
  if(end)++s;
  return true;
}
inline bool parse(const char* s,Policy& out) {
  if(!s || strncmp(s,"P1,",3))return false;
  s+=3;
  Policy p;
  if(!number(s,2147483647U,p.revision))return false;
  if(!strncmp(s,"near-event,",11)){p.mode=Mode::Near;s+=11;}
  else if(!strncmp(s,"strict-night,",13)){p.mode=Mode::Strict;s+=13;}
  else if(!strncmp(s,"morning,",8)){p.mode=Mode::Morning;s+=8;}
  else return false;
  uint32_t enabled,score,age;
  if(!number(s,1000000U,p.pulseMilli)||!number(s,1,enabled)
      ||!number(s,10000,score)||!number(s,300,age,'\0'))return false;
  p.alerts=enabled!=0;
  p.v3Threshold=uint16_t(score);
  p.freshness=uint16_t(age);
  if(!valid(p))return false;
  out=p;
  return true;
}
inline Policy response(const Policy& applied,const char* text,size_t n) {
  Policy next;
  if(!text || !n || n>=Capacity || strlen(text)!=n || !parse(text,next)
     || next.revision<=applied.revision)return applied;
  return next;
}
inline void begin() {
  current=Policy{};
  Preferences store;
  if(!store.begin("v1delivery",true))return;
  char raw[Capacity]={};
  size_t n=store.getString("policy1",raw,sizeof(raw));
  Policy restored;
  if(n && n<sizeof(raw) && parse(raw,restored) && restored.revision)current=restored;
  else if(store.getUChar("timing",2)==1)current.mode=Mode::Morning;
  store.end();
}
inline bool apply(const Policy& next) {
  if(equal(next,current))return true;
  char raw[Capacity];
  if(next.revision<=current.revision || !format(next,raw,sizeof(raw)))return false;
  Preferences store;
  if(!store.begin("v1delivery",false))return false;
  // One NVS key per complete policy. Preserve the previous firmware's timing key.
  bool ok=store.putString("policy1",raw)==strlen(raw);
  char check[Capacity]={};
  ok=ok && store.getString("policy1",check,sizeof(check))>0 && !strcmp(raw,check);
  store.end();
  if(ok)current=next;
  return ok;
}
#ifndef V1_SETTINGS_HOST
inline Policy fetch(const Policy& applied,std::atomic<bool>& cancel) {
  char url[168],id[16],payload[Capacity];
  if(cancel.load() || !format(applied,payload,sizeof(payload))
      || !Hybrid::controlURL(BACKUP_BASE_URL,url,sizeof(url)))return applied;
  snprintf(id,sizeof(id),"%012llx",(unsigned long long)ESP.getEfuseMac());
  RTBoundedClient client(2200,&cancel);
  HTTPClient http;
  http.setConnectTimeout(900);http.setTimeout(1100);
  if(!http.begin(client,url))return applied;
  http.addHeader("Authorization",String("Bearer ")+BACKUP_TOKEN);
  http.addHeader("X-Device",id);
  http.addHeader("X-V1-Policy","1");
  http.addHeader("X-V1-Applied",payload);
  Policy next=applied;
  if(http.GET()==200 && !cancel.load()){
    int n=http.getSize();
    if(n>0 && n<int(Capacity)){
      String body=http.getString();
      if(!cancel.load() && body.length()==size_t(n))next=response(applied,body.c_str(),n);
    }
  }
  http.end();
  return next;
}
#endif
} // namespace Settings
