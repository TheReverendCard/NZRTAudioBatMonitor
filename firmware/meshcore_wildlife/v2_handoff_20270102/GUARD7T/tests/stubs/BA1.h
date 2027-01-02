#pragma once
#include <Arduino.h>
// Observer only.  The sender tests exercise the production outbox separately.
namespace BA1 {
struct Observed {
  uint32_t n=0, last=0, ticks=0, quiet=0;
};
inline Observed& observed() { static Observed state; return state; }
inline void observe(uint32_t utc) { ++observed().n; observed().last=utc; }
inline void tick(bool quiet) { ++observed().ticks; if(quiet) ++observed().quiet; }
inline void status(Print&) {}
inline bool command(const char*) { return false; }
}
