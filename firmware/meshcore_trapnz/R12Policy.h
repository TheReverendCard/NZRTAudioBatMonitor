// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LinePolicy.h"

namespace r12 {
// Delays until a new batch is requested, never a promise to bypass a backlog,
// an earlier deadline, a station hold, network backoff or power protection.
struct Timing {
  uint32_t bat, sprung, routine;
  bool valid() const {
    return routine<=300 && bat<=30 && sprung<=30 && bat<=routine && sprung<=routine;
  }
  uint32_t seconds(uint8_t kind) const {
    return kind==site::BatActivity?bat:kind==trapbridge::SPRUNG?sprung:routine;
  }
};
struct Link {
  uint32_t heard=0;
  int16_t dbm=0, q4=0;
  bool direct=false;
  void note(uint32_t at,float rssi,float snr,bool consumed) {
    if (!(rssi>=-160 && rssi<0 && snr>=-32 && snr<=31.75f)) return;
    heard=at;
    dbm=int16_t(rssi-0.5f);
    q4=int16_t(snr*4+(snr<0 ? -0.5f : 0.5f));
    direct=consumed;
  }
};
// Opt-in RAM view only. Original events and their individual receipts remain
// authoritative. Never save a summary instead of an unacknowledged observation.
struct Span {
  linepolicy::HeartbeatSpan run={};
  uint32_t seconds=0, deadline=0;
  uint16_t floor=0;
  bool configured() const { return seconds!=0; }
  bool configure(uint32_t interval,uint32_t minimum) {
    if ((interval || minimum) && (interval<60 || interval>86400 ||
        minimum<1000 || minimum>6000)) return false;
    seconds=interval;
    floor=uint16_t(minimum);
    run={};
    return true;
  }
  void expire(uint32_t now) {
    if (run.count && int32_t(now-deadline)>0) run.sealed=true;
  }
  void observe(const linestore::Station &before, const trapbridge::Event &e,uint32_t now) {
    if (!configured()) return;
    expire(now);
    const bool bat=before.role==linestore::Role::acoustic;
    if (e.kind!=trapbridge::HEARTBEAT || e.mv<floor || e.mv>6000 ||
        e.state!=(bat?0:1) || e.seq!=before.through+1 || before.high!=before.through ||
        (before.lastUtc && e.utc<=before.lastUtc) || (!bat && before.lastState==2)) {
      run={};
      return;
    }
    const linepolicy::Observation item={uint32_t(before.index)+1,e,true,false};
    if (!run.extend(item)) {
      run={};
      run.start(item,{seconds,0,0,bat});
    }
    deadline=now+seconds*1000u;
  }
};
} // namespace r12
