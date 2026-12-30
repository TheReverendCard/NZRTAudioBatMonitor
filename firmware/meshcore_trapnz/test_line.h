// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LinePolicy.h"
#include "BatActivity.h"
#include <cassert>

namespace linepolicy {
inline void testHeartbeatSpans() {
  const Cadence exact={21600,0,0,false};
  Observation a={1,{},true,false};
  assert(site::parseField("TN1,10,1798700000,H,S,3850,0",a.event));
  Observation b=a;
  b.event.seq++;
  b.event.utc+=exact.periodSec;
  HeartbeatSpan span={};
  assert(span.start(a,exact));
  assert(!span.start(b,exact));
  for (uint32_t i=1;i<28;++i) {
    Observation next=a;
    next.event.seq+=i;
    next.event.utc+=i*exact.periodSec;
    assert(span.extend(next));
  }
  Event original={};
  assert(!span.original(0,original));
  span.sealed=true;
  assert(span.count==28 && span.firstUtc==a.event.utc &&
         span.lastUtc==a.event.utc+27*exact.periodSec);
  for (uint32_t i=0;i<28;++i) {
    Event expected=a.event;
    expected.seq+=i;
    expected.utc+=i*exact.periodSec;
    char oldBody[320], newBody[320];
    assert(span.original(i,original));
    assert(trapbridge::payload(expected,"trap-01",oldBody,sizeof oldBody));
    assert(trapbridge::payload(original,"trap-01",newBody,sizeof newBody));
    assert(!strcmp(oldBody,newBody));
  }
  assert(!span.original(28,original) && !span.extend(b));
  const auto boundary=[&](Observation next) {
    HeartbeatSpan r={};
    assert(r.start(a,exact));
    assert(!r.extend(next) && r.sealed && r.count==1);
    assert(!r.extend(b) && r.original(0,original) && original.seq==10);
  };
  Observation bad=b;
  bad.binding++; boundary(bad);
  bad=b; bad.late=true; boundary(bad);
  bad=b; bad.healthy=false; boundary(bad);
  bad=b; bad.event.seq++; boundary(bad);
  boundary(a);
  bad=b; bad.event.utc+=exact.periodSec; boundary(bad);
  bad=b; bad.event.utc=a.event.utc; boundary(bad);
  bad=b; bad.event.state=2; boundary(bad);
  bad=b; bad.event.state=0; boundary(bad);
  bad=b; bad.event.mv=0; boundary(bad);
  bad=b; bad.event.mv=3100; boundary(bad);
  bad=b; bad.event.mv++; boundary(bad);
  for (unsigned k=0;k<=trapbridge::VIBRATION;k++) {
    if (k==trapbridge::HEARTBEAT) continue;
    bad=b; bad.event.kind=uint8_t(k); boundary(bad);
  }
  bad=b; bad.event.kind=site::BatActivity; boundary(bad);
  bad=a; bad.event.state=0;
  HeartbeatSpan health={};
  assert(!health.start(bad,exact));
  assert(health.start(bad,Cadence{21600,0,0,true}));
  assert(!health.extend(b));
  HeartbeatSpan last={};
  bad=a; bad.event.seq=UINT32_MAX;
  assert(last.start(bad,exact) && !last.extend(b));

  // Non-identical values must never leak into the exact-replay path.
  const Cadence near={21600,5,20,false};
  HeartbeatSpan summary={};
  assert(!summary.start(a,Cadence{10,5,10,false}));
  assert(summary.start(a,near));
  bad=b; bad.event.utc+=5; bad.event.mv=3840;
  assert(summary.extend(bad));
  bad.event.utc+=21600; bad.event.mv=3860; bad.event.seq++;
  assert(summary.extend(bad) && summary.minMv==3840 && summary.maxMv==3860);
  assert(summary.count==3 && summary.lastMv==3860 && !summary.reversible);
  bad.event.utc+=21600; bad.event.mv=3839; bad.event.seq++;
  assert(!summary.extend(bad) && !summary.original(0,original));
  HeartbeatSpan drift={};
  assert(drift.start(a,near));
  bad=b; bad.event.utc+=4; assert(drift.extend(bad));
  bad.event.utc+=21604; bad.event.seq++;
  assert(!drift.extend(bad)); // aggregate drift beyond guard
  HeartbeatSpan fault={};
  assert(fault.start(a,near));
  bad=b; bad.healthy=false; bad.event.mv--;
  assert(!fault.extend(bad)); // a fault wins even inside the voltage band
}

inline void testRelayWindows() {
  const Window route[]={{0,1000},{100,700},{75,805}};
  Window usable={}, slot={};
  assert(!commonWindow(nullptr,0,30,140,usable));
  assert(commonWindow(route,3,30,140,usable));
  assert(usable.begin==130 && usable.end==530);
  for (unsigned i=0;i<20;i++) {
    assert(assign(usable,route[1],i,20,20,slot));
    assert(slot.begin==130+i*20 && slot.end==150+i*20);
  }
  assert(!assign(usable,route[1],20,20,20,slot)); // no modulo wrap
  assert(!assign(usable,route[1],0,0,20,slot));
  assert(!assign(usable,route[1],0,20,19,slot));
  assert(!assign(usable,Window{131,150},0,20,20,slot));
  assert(assign(usable,Window{130,150},0,20,20,slot));
  assert(canAttempt(slot,130,20,true,true));
  assert(canAttempt(slot,140,10,true,true));
  assert(!canAttempt(slot,141,10,true,true));
  assert(!canAttempt(slot,150,1,true,true));
  assert(!canAttempt(slot,129,1,true,true));
  assert(!canAttempt(slot,130,10,false,true));
  assert(!canAttempt(slot,130,10,true,false));
  const Window gap[]={{50,100},{100,125}};
  assert(!commonWindow(gap,2,0,0,usable));
  assert(!commonWindow(route,3,30,540,usable));
  const Window midnight[]={{86340,86460},{86390,86405}};
  assert(commonWindow(midnight,2,2,1,usable));
  assert(assign(usable,midnight[0],0,10,10,slot) && slot.end==86402);
}
} // namespace linepolicy
