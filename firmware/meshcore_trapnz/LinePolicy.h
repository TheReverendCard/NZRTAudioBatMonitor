// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "BridgeCore.h"

// Portable bench policies only. No flash format, RF sends or live r6 hooks.
namespace linepolicy {
using trapbridge::Event;

// One authenticated sensor and deployment generation per lane. Supply only
// accepted, replay-checked events in arrival order. A false result means the
// caller STILL OWNS the event and must retain it or begin a new span.
struct Cadence {
  uint32_t periodSec;
  uint16_t jitterSec, spreadMv;  // both zero for exact replay
  bool healthOnly;              // explicit opt-in to H,U on stateless devices
};
struct Observation {
  uint32_t binding;             // non-reused reference to a full-key binding
  Event event;
  bool healthy;                 // caller checked state, voltage, faults and policy
  bool late;
};
struct HeartbeatSpan {
  Cadence cadence;
  uint32_t binding, firstSeq, firstUtc, lastUtc, count;
  uint16_t firstMv, lastMv, minMv, maxMv;
  uint8_t state;
  bool reversible, sealed;

  bool eligible(const Observation &o) const {
    const Event &e=o.event;
    return o.binding && o.healthy && !o.late && e.kind==trapbridge::HEARTBEAT &&
           e.seq && e.utc>=1704067200u && e.utc<2145916800u && !e.bait &&
           e.state==(cadence.healthOnly ? 0 : 1) && e.mv>=1000 && e.mv<=6000;
  }

  // Start with a zero-initialised object. Never overwrite an outstanding span.
  bool start(const Observation &o, Cadence c) {
    if (count || sealed || !c.periodSec || 2u*c.jitterSec>=c.periodSec) return false;
    cadence=c;
    if (!eligible(o)) return false;
    binding=o.binding;
    firstSeq=o.event.seq;
    firstUtc=lastUtc=o.event.utc;
    firstMv=lastMv=minMv=maxMv=o.event.mv;
    state=o.event.state;
    count=1;
    reversible=true;
    return true;
  }

  // Never append across a boundary, even if the next sample looks normal.
  // Seal explicitly before upload, on a missed deadline, restart, schedule
  // change, clock discontinuity, alert, fault or retirement of the binding.
  bool extend(const Observation &o) {
    if (!count || sealed) return false;
    sealed=true;
    const Event &e=o.event;
    if (o.binding!=binding || !eligible(o) || e.state!=state ||
        uint64_t(firstSeq)+count!=e.seq || e.utc<=lastUtc) return false;
    const uint64_t expected=uint64_t(firstUtc)+uint64_t(count)*cadence.periodSec;
    const uint64_t step=e.utc-lastUtc;
    const uint16_t low=e.mv<minMv ? e.mv : minMv;
    const uint16_t high=e.mv>maxMv ? e.mv : maxMv;
    if (expected>uint64_t(e.utc)+cadence.jitterSec ||
        e.utc>expected+cadence.jitterSec ||
        step+cadence.jitterSec<cadence.periodSec ||
        step>uint64_t(cadence.periodSec)+cadence.jitterSec ||
        high-low>cadence.spreadMv) return false;
    reversible=reversible && expected==e.utc && firstMv==e.mv;
    lastUtc=e.utc;
    lastMv=e.mv;
    minMv=low;
    maxMv=high;
    ++count;
    sealed=false;
    return true;
  }

  // Only exact runs can recreate TN1 records for the existing receiver.
  // For variable samples use a separately negotiated summary and receipt.
  bool original(uint32_t index, Event &out) const {
    if (!sealed || !reversible || index>=count) return false;
    out=Event{firstSeq+index,firstUtc+index*cadence.periodSec,
              firstMv,0,trapbridge::HEARTBEAT,state};
    return true;
  }
};

// All bounds are UTC seconds on a common timeline, end exclusive. Include
// gateway and every required forward/return relay. Expand recurring windows
// to one actual occurrence before intersecting, including across midnight.
struct Window { uint64_t begin, end; };
inline bool commonWindow(const Window *path, size_t n, uint32_t guardSec,
                         uint32_t reserveSec, Window &out) {
  if (!path || !n) return false;
  Window w=path[0];
  for (size_t i=1;i<n;++i) {
    if (path[i].begin>w.begin) w.begin=path[i].begin;
    if (path[i].end<w.end) w.end=path[i].end;
  }
  if (w.begin>=w.end || w.end-w.begin<=2ull*guardSec+reserveSec) return false;
  out=Window{w.begin+guardSec,w.end-guardSec-reserveSec};
  return true;
}

// The line planner assigns a stable unique ordinal within this common window.
// No wrapping or hashing into occupied slots. A local power constraint vetoes
// an impossible assignment. Reassign in planning or defer with the same ID.
inline bool assign(const Window &common, const Window &local, uint32_t ordinal,
                   uint32_t slotSec, uint32_t maxAwakeSec, Window &out) {
  if (!slotSec || slotSec>maxAwakeSec || common.begin>=common.end ||
      ordinal>=(common.end-common.begin)/slotSec) return false;
  const uint64_t begin=common.begin+uint64_t(ordinal)*slotSec;
  if (begin<local.begin || begin+slotSec>local.end) return false;
  out=Window{begin,begin+slotSec};
  return true;
}

// Includes radio startup, route time, backoff and any expected return receipt.
inline bool canAttempt(const Window &slot, uint64_t now, uint32_t neededSec,
                       bool clockTrusted, bool routeReady) {
  return clockTrusted && routeReady && neededSec && now>=slot.begin &&
         now<slot.end && neededSec<=slot.end-now;
}
} // namespace linepolicy
