#pragma once
// V1's LAN receiver returns an exact, fixed-length receipt. Use the same
// nonblocking chunks as GUARD6, including an absolute budget on the ACK.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace DayTransport {
enum Error {
  LIMIT=-10, STALL=-11, CONNECT=-12, SEND=-13, RECV=-14, REPLY=-15, URL=-16, LINK=-17
};
struct Result { bool ok=false; int code=LIMIT; size_t sent=0; };

inline uint32_t budgetMs(size_t bytes, bool clip) {
  // 20 kB/s minimum sustained target with setup and ACK headroom.
  if(!clip)return 12000;
  const size_t ms=15000+bytes/20;
  return ms>210000?210000:uint32_t(ms);
}
inline bool starts(const char *p,const char *key) {
  for(;*key;++p,++key) {
    char a=*p;
    if(a>='A' && a<='Z')a=char(a+32);
    if(a!=*key)return false;
  }
  return true;
}
// A response is accepted only with unambiguous framing and an exact body.
// 0 means that the response is incomplete. Never interpret a partial 200 as an ACK.
inline int response(char *buf,size_t used,const char *ack) {
  if(memchr(buf,0,used))return REPLY;
  buf[used]=0;
  char *end=strstr(buf,"\r\n\r\n");
  if(!end)return 0;
  if(used<16 || (strncmp(buf,"HTTP/1.0 ",9) && strncmp(buf,"HTTP/1.1 ",9)))return REPLY;
  int status=0;
  for(int i=9;i<12;++i){
    if(buf[i]<'0'||buf[i]>'9')return REPLY;
    status=status*10+(buf[i]-'0');
  }
  if(buf[12]!=' ' && buf[12]!='\r')return REPLY;
  if(status!=200)return (status>=300 && status<=599)?status:REPLY;
  char *p=strstr(buf,"\r\n")+2;
  bool length=false;
  const size_t n=strlen(ack);
  while(p<end){
    char *e=strstr(p,"\r\n");
    if(!e || !memchr(p,':',size_t(e-p)) || *p==' ' || *p=='\t')return REPLY;
    if(starts(p,"transfer-encoding:"))return REPLY;
    if(starts(p,"content-length:")){
      if(length)return REPLY;
      p+=15;
      while(p<e && (*p==' ' || *p=='\t'))++p;
      if(p==e||*p<'0'||*p>'9')return REPLY;
      size_t value=0;
      while(p<e && *p>='0' && *p<='9'){
        value=value*10+unsigned(*p++-'0');
        if(value>n)return REPLY;
      }
      while(p<e && (*p==' ' || *p=='\t'))++p;
      if(p!=e || value!=n)return REPLY;
      length=true;
    }
    p=e+2;
  }
  if(!length)return REPLY;
  size_t have=used-size_t(end+4-buf);
  if(have>n||memcmp(end+4,ack,have))return REPLY;
  return have==n?200:0;
}

template<class IO>
Result exchange(IO &io,const char *headers,const uint8_t *body,size_t len,
                const char *expectedAck,uint64_t endMs) {
  Result r;
  uint64_t now=io.nowMs();
  if(now>=endMs)return r;
  uint32_t connectMs=uint32_t(endMs-now>3000?3000:endMs-now);
  if(!io.connect(connectMs)){r.code=CONNECT;return r;}
  uint64_t last=io.nowMs();
  if(last>=endMs || last-now>connectMs)return r;
  for(int phase=0;phase<2;++phase){
    const uint8_t *data=phase?body:reinterpret_cast<const uint8_t*>(headers);
    const size_t count=phase?len:strlen(headers);
    size_t pos=0;
    while(pos<count){
      now=io.nowMs();
      if(now>=endMs)return r;
      if(now-last>=12000){r.code=STALL;return r;}
      size_t chunk=count-pos;
      if(chunk>8192)chunk=8192;
      const int sent=io.sendSome(data+pos,chunk);
      if(sent<0 || size_t(sent)>chunk){r.code=SEND;return r;}
      if(!sent){io.pause();continue;}
      pos+=size_t(sent);
      if(phase)r.sent=pos;
      last=io.nowMs();
    }
  }
  // Bound ACK time even with a peer dribbling individual header bytes.
  char buf[768];
  size_t used=0;
  while(used<sizeof(buf)-1){
    now=io.nowMs();
    if(now>=endMs)return r;
    if(now-last>=10000){r.code=STALL;return r;}
    const int got=io.recvSome(reinterpret_cast<uint8_t*>(buf)+used,sizeof(buf)-1-used);
    if(got<0 || size_t(got)>sizeof(buf)-1-used){r.code=RECV;return r;}
    if(!got){io.pause();continue;}
    used+=size_t(got);
    now=io.nowMs();
    if(now>=endMs || now-last>=10000)return r;
    const int status=response(buf,used,expectedAck);
    if(status){r.code=status;r.ok=status==200;return r;}
  }
  r.code=REPLY;
  return r;
}
} // namespace DayTransport
