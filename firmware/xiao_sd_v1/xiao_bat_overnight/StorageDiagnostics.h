#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#ifdef ARDUINO_ARCH_ESP32
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_system.h"
#else
#include <chrono>
#endif
namespace SDTrace {
enum Stage : uint32_t { IDLE=0, MOUNT, UNMOUNT, SPACE, MKDIR, OPEN, STAT, WRITE, SYNC, CLOSE, VERIFY_READ, RENAME, REMOUNT_READ, LOG_OPEN, LOG_WRITE, LOG_SYNC, LOG_CLOSE, VERIFY_TOTAL, REMOUNT_TOTAL, COUNT };
inline const char *name(Stage s) {
  static const char *names[]={"idle","mount","unmount","space","mkdir","open","stat","write","flush","close","verify_read","rename","remount_read","log_open","log_write","log_flush","log_close","verify_total","remount_verify_total"};
  return s<COUNT?names[s]:"unknown";
}
struct Totals {
  uint64_t calls=0,bytes=0,totalUs=0,maxUs=0,slow100=0,slow500=0,slow1000=0;
  uint64_t minBytesPerSecond=0, failed=0;
  void observe(uint64_t us,uint64_t count,bool fail) {
    ++calls;bytes+=count;totalUs+=us;if(us>maxUs)maxUs=us;
    slow100+=us>=100000;slow500+=us>=500000;slow1000+=us>=1000000;failed+=fail;
    if(count && us){uint64_t rate=count*1000000ULL/us;if(rate && (!minBytesPerSecond||rate<minBytesPerSecond))minBytesPerSecond=rate;}
  }
};
static Totals session[COUNT],clip[COUNT];
static bool clipActive=false;
static uint32_t contextTag=0;
struct Breadcrumb {uint32_t magic,stage,offset,tag,check;};
#ifdef ARDUINO_ARCH_ESP32
static RTC_NOINIT_ATTR volatile Breadcrumb retained;
inline uint64_t nowUs(){return esp_timer_get_time();}
#else
static volatile Breadcrumb retained{};
inline uint64_t nowUs(){return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
#endif
constexpr uint32_t MAGIC=0x53443137;
inline uint32_t seal(uint32_t stage,uint32_t offset,uint32_t tag){return MAGIC^stage^offset^tag^0x6c4b3e21;}
inline void mark(Stage stage,uint32_t offset=0) {
  retained.magic=0;retained.stage=stage;retained.offset=offset;retained.tag=contextTag;retained.check=seal(stage,offset,contextTag);retained.magic=MAGIC;
}
inline bool outstanding(Breadcrumb &b) {
  b.magic=retained.magic;b.stage=retained.stage;b.offset=retained.offset;b.tag=retained.tag;b.check=retained.check;
  return b.magic==MAGIC && b.stage>IDLE && b.stage<COUNT && b.check==seal(b.stage,b.offset,b.tag);
}
inline void context(const char *path) {uint32_t h=2166136261UL;while(*path)h=(h^uint8_t(*path++))*16777619UL;contextTag=h;}
inline void resetSession(){for(auto &s:session)s=Totals{};}
inline void startClip(const char *path){for(auto &s:clip)s=Totals{};context(path);clipActive=true;}
inline void endClip(){clipActive=false;contextTag=0;mark(IDLE);}
struct ClipScope {explicit ClipScope(const char *p){startClip(p);}~ClipScope(){endClip();}};
// Return result and original errno unchanged. Instrument only existing calls.
template <class F> inline auto op(Stage stage,uint32_t offset,F fn,bool countBytes=false,bool zeroIsFailure=false) -> decltype(fn()) {
  mark(stage,offset);uint64_t start=nowUs();auto result=fn();int err=errno;uint64_t elapsed=nowUs()-start;
  const uint64_t bytes=countBytes && result>0?uint64_t(result):0;
  const bool fail=result<0 || (zeroIsFailure && result==0);
  session[stage].observe(elapsed,bytes,fail);if(clipActive)clip[stage].observe(elapsed,bytes,fail);
  mark(IDLE);errno=err;return result;
}
template <class F> inline void action(Stage stage,F fn) {
  mark(stage);uint64_t start=nowUs();fn();int err=errno;uint64_t elapsed=nowUs()-start;
  session[stage].observe(elapsed,0,false);if(clipActive)clip[stage].observe(elapsed,0,false);mark(IDLE);errno=err;
}
// Whole verification timing includes comparisons/checksum, without obscuring the inner I/O breadcrumb.
struct TotalScope {
  Stage stage;uint64_t start;
  explicit TotalScope(Stage st):stage(st),start(nowUs()){}
  ~TotalScope(){uint64_t elapsed=nowUs()-start;session[stage].observe(elapsed,0,false);if(clipActive)clip[stage].observe(elapsed,0,false);}
};
inline void format(char *b,size_t n,const char *scope,Stage stage,const Totals &s) {
  uint64_t avg=s.totalUs?s.bytes*1000000ULL/s.totalUs:0;
  snprintf(b,n,"SD_IO scope=%s stage=%s calls=%llu bytes=%llu total_us=%llu max_us=%llu ge100ms=%llu ge500ms=%llu ge1000ms=%llu avg_Bps=%llu min_Bps=%llu failed=%llu",scope,name(stage),
    (unsigned long long)s.calls,(unsigned long long)s.bytes,(unsigned long long)s.totalUs,(unsigned long long)s.maxUs,
    (unsigned long long)s.slow100,(unsigned long long)s.slow500,(unsigned long long)s.slow1000,(unsigned long long)avg,(unsigned long long)s.minBytesPerSecond,(unsigned long long)s.failed);
}
}
