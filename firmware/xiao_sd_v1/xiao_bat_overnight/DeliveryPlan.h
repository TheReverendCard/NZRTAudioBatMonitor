#pragma once
// Fast daytime scheduling only. Names are hints and never proof of delivery.
// The separate slow pass still reads acknowledgement contents and metadata.
#include <cstdint>
#include <cstdlib>
#include <cstring>
namespace DeliveryPlan {
// A productive but incomplete pass or the first pass without a receipt
// gets another chance in two minutes. Bound futile wakeups to twice hourly.
constexpr uint32_t RETRY_SECONDS[] = {120,120,300,600,900,1800};
inline uint32_t retrySeconds(unsigned stalled) {
  constexpr unsigned last=sizeof(RETRY_SECONDS)/sizeof(RETRY_SECONDS[0])-1;
  return RETRY_SECONDS[stalled<last?stalled:last];
}
inline int64_t nextAttempt(int64_t now, int64_t cutoff, bool complete,
                           unsigned stalled) {
  if(complete) return now+86400;
  const int64_t next=now+retrySeconds(stalled);
  return next<cutoff ? next : now+86400; // sunrise resets pending work
}
// An isolated bad file (409, malformed ACK, etc.) must not prevent the
// next good file from being sent. A receiver outage is different.
inline bool canRejoin(unsigned attempt,const char *stop,int64_t leftMs) {
  return !attempt && leftMs>25000 &&
    (!strcmp(stop,"wifi_connect_failed") || !strcmp(stop,"wifi_disconnected") ||
     !strcmp(stop,"receiver_unavailable"));
}
struct Outage {
  unsigned consecutive=0;
  bool observe(int code) {
    if(code<=0 || code==429 || code==500 || code==502 || code==503 || code==504)
      ++consecutive;
    else consecutive=0;
    return consecutive>=3;
  }
};
constexpr unsigned NIGHT_FOLDER_CLIPS = 128;
inline bool rotate(const char *folder,unsigned sequence) {
  return sequence!=0 && sequence%NIGHT_FOLDER_CLIPS==0 && !strncmp(folder,"/night_",7);
}
struct Name { char value[56]; };
inline int lexical(const void *a, const void *b) {
  return strcmp(static_cast<const Name *>(a)->value, static_cast<const Name *>(b)->value);
}
inline const char *stamp(const char *name) {
  const char *p = strchr(name, '_');
  return p ? p + 1 : name;
}
inline int newest(const void *a, const void *b) {
  const char *x = static_cast<const Name *>(a)->value;
  const char *y = static_cast<const Name *>(b)->value;
  int order = strcmp(stamp(y), stamp(x));
  return order ? order : strcmp(y, x);
}
// Reads a closed folder to a bounded, transient array. No directory handle
// is open when a new marker is written. Caller falls back on any failure.
struct Names {
  Name *items = nullptr;
  size_t count = 0, capacity = 0;
  Names() = default;
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  ~Names() { free(items); }
  bool add(const char *s) {
    if (strlen(s) >= sizeof(Name::value)) return false;
    if (count == capacity) {
      const size_t next = capacity ? capacity * 2 : 32;
      if (next > 16384) return false;
      Name *more = static_cast<Name *>(heap_caps_realloc(items, sizeof(Name)*next,
                                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (!more) return false;
      capacity = next;
      items = more;
    }
    strcpy(items[count++].value, s);
    return true;
  }
  void sort(bool folders) {
    if (count > 1) qsort(items, count, sizeof(Name), folders ? newest : lexical);
  }
  bool receiptHint(const char *wav) const {
    Name key{};
    if (strlen(wav) + sizeof(".acked") > sizeof(key.value)) return false;
    strcpy(key.value, wav);
    strcat(key.value, ".acked");
    return count && bsearch(&key, items, count, sizeof(Name), lexical) != nullptr;
  }
};
}
