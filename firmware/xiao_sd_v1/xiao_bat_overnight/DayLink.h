#pragma once
// Single radio owner. Only daytime posts update stats. Recording and its emergency
// RAM fallback never enter this path. Adapted from GUARD6 RTBoundedClient.
#include <WiFi.h>
#include <WiFiClient.h>
#include <lwip/sockets.h>
#include <errno.h>
#include <esp_timer.h>
#include <time.h>
#include <atomic>
#include "DayTransport.h"

namespace DayLink {
// Fast scan can stop at the first matching node, even on multi-AP networks.
// Prefer the strongest eligible AP for each new delivery connection.
static std::atomic<int> disconnectReason{0};
inline void listen(){
  WiFi.onEvent([](arduino_event_id_t,arduino_event_info_t info){
    disconnectReason.store(int(info.wifi_sta_disconnected.reason));
  },ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}
inline void prepareStation(){
  disconnectReason.store(0);
  WiFi.setAutoReconnect(false);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
}
inline int reason(){return disconnectReason.load();}
inline unsigned apTag(){
  uint8_t address[6];
  if(WiFi.status()!=WL_CONNECTED || !WiFi.BSSID(address))return 0;
  // Short, stable local diagnostic tag. Never transmit the SSID or full BSSID.
  uint32_t h=2166136261u;
  for(auto c:address)h=(h^c)*16777619u;
  return unsigned(h&0xFFFFFFu);
}
inline uint64_t ms(){return uint64_t(esp_timer_get_time())/1000;}
struct Report {
  bool (*interrupted)()=nullptr;
  uint64_t end=0, start=0, lastReport=0;
  uint64_t bytes=0;
  unsigned wav=0, lastCount=0, errors=0, ackMs=0;
  int error=0;
  unsigned failedBytes=0;
  bool active=false;
};
static Report stats;
inline void begin(time_t deadline){
  stats=Report{};
  stats.start=stats.lastReport=ms();
  // Use the current wall-clock fraction too. The caller already reserved
  // the drain margin and the pre-night wake window.
  struct timeval tv;gettimeofday(&tv,nullptr);
  int64_t left=(int64_t(deadline)-tv.tv_sec)*1000-(tv.tv_usec+999)/1000;
  stats.end=stats.start+uint64_t(left>0?left:0);
  stats.active=true;
}
inline bool interrupted(){return stats.active && stats.interrupted && stats.interrupted();}
inline bool due(){
  return stats.active && (stats.wav-stats.lastCount>=64 || ms()-stats.lastReport>=300000);
}
inline void checkpoint(){
  stats.lastCount=stats.wav;
  stats.lastReport=ms();
}
inline unsigned rate(){
  uint64_t elapsed=ms()-stats.start;
  return unsigned(stats.bytes*1000/(elapsed?elapsed:1));
}
inline bool retryable(){return errno==EINTR || errno==EAGAIN || errno==EWOULDBLOCK;}
struct StreamIO {
  WiFiClient client;
  IPAddress ip;
  uint16_t port=80;
  uint64_t yielded=0;
  const std::atomic<bool> *cancel=nullptr;
  uint64_t nowMs(){return ((cancel && cancel->load()) || interrupted())?UINT64_MAX:ms();}
  bool connect(uint32_t timeout){
    if(!client.connect(ip,port,int32_t(timeout)))return false;
    timeval tv={0,200000}; // bound lwIP close wait on early cancellation
    int sock=client.fd();
    if(sock<0)return false;
    ::setsockopt(sock,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    yielded=ms();
    return true;
  }
  int sendSome(const uint8_t *p,size_t n){
    int sock=client.fd();
    if(sock<0)return -1;
    int k=::send(sock,p,n,MSG_DONTWAIT);
    if(k<0)return retryable()?0:-1;
    if(ms()-yielded>=2){delay(1);yielded=ms();}
    return k?k:-1;
  }
  int recvSome(uint8_t *p,size_t n){
    int sock=client.fd();
    if(sock<0)return -1;
    int k=::recv(sock,p,n,MSG_DONTWAIT);
    if(k<0)return retryable()?0:-1;
    return k?k:-1;
  }
  void pause(){delay(1);}
};

// Resolve only the configured LAN IPv4 literal. No late DNS lookup, proxy
// or redirect is permitted in a timed POST. Preserve the existing wire format.
inline DayTransport::Result request(const char *url,const char *token,const char *name,
  const uint8_t *data,size_t n,uint32_t hash,bool valid,int64_t utc,uint32_t rateHz,
  bool clip,uint64_t until,const std::atomic<bool> *cancel=nullptr,bool live=false){
  DayTransport::Result bad;
  if(ms()>=until)return bad;
  if(WiFi.status()!=WL_CONNECTED){bad.code=DayTransport::LINK;return bad;}
  bad.code=DayTransport::URL;
  if(strncmp(url,"http://",7))return bad;
  const char *host=url+7,*path=strchr(host,'/');
  if(!path || path==host || path-host>=24 || strcmp(path,clip?"/clip":"/journal"))return bad;
  char server[24]={};
  memcpy(server,host,size_t(path-host));
  StreamIO io;io.cancel=cancel;
  char *port=strchr(server,':');
  if(port){
    *port++=0;
    char *end=nullptr;
    long v=strtol(port,&end,10);
    if(*end || v<=0 || v>65535)return bad;
    io.port=uint16_t(v);
  }
  if(!io.ip.fromString(server) || strchr(server,':'))return bad;
  // Static storage avoids nesting large buffers on the Arduino loop stack.
  static char headers[1024];
  char ack[28];
  snprintf(ack,sizeof(ack),"OK %08lx%s",(unsigned long)hash,
           clip && rateHz==192000?" 192000":"");
  int h=snprintf(headers,sizeof(headers),
    "POST %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n"
    "Authorization: Bearer %s\r\nContent-Length: %u\r\n"
    "X-Name: %s\r\nX-FNV1a: %08lx\r\nX-Capture-Valid: %d\r\n"
    "X-Start-UTC-Us: %lld\r\nX-Firmware: XiaoSD-1.0.19\r\n"
    "X-Sample-Rate: %u\r\nX-Live: %d\r\n\r\n",path,server,unsigned(io.port),token,unsigned(n),
    name,(unsigned long)hash,int(valid),(long long)utc,unsigned(rateHz),int(live && clip && valid));
  if(h<0 || h>=int(sizeof(headers)))return bad;
  DayTransport::Result r=DayTransport::exchange(io,headers,data,n,ack,until);
  io.client.stop();
  return r;
}
inline bool post(const char *url,const char *token,const char *name,const uint8_t *data,
    size_t n,uint32_t hash,bool valid,int64_t utc,uint32_t rateHz,int *code){
  const bool clip=strstr(url,"/clip")!=nullptr;
  const uint64_t start=ms();
  const uint64_t limit=start+DayTransport::budgetMs(n,clip);
  const auto r=request(url,token,name,data,n,hash,valid,utc,rateHz,clip,
                       limit<stats.end?limit:stats.end);
  if(code)*code=r.code;
  if(r.ok && clip){
    stats.bytes+=n;
    stats.wav++;
    stats.ackMs=unsigned(ms()-start);
  }
  if(!r.ok && !interrupted()){
    stats.error=r.code;
    stats.failedBytes=unsigned(r.sent);
    stats.errors++;
  }
  return r.ok;
}
} // namespace DayLink
