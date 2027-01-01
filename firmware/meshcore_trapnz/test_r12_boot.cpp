// SPDX-License-Identifier: GPL-3.0-only
// Offline tests.  No devices, flash images, network or wall clock required.
#include "R12Boot.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
using r12boot::Gate;
using r12boot::Image;

struct Fake {
  Image state = Image::trial;
  uint32_t tick = 0, watchdog = 0;
  bool prior = true, timerOK = true, writeOK = true, readbackOK = true;
  int checks = 0, arms = 0, accepts = 0, rejects = 0;
  Image image() const { return state; }
  uint32_t now() const { return tick; }
  bool canReturn() { ++checks; return prior; }
  bool arm(uint32_t timeout) {
    ++arms;
    if (timerOK) watchdog = timeout;
    return timerOK;
  }
  void disarm() { watchdog = 0; }
  bool confirm() {
    ++accepts;
    if (writeOK && readbackOK) state = Image::valid;
    return writeOK;
  }
  void invalidateAndRestart() {
    assert(state == Image::trial && prior);
    ++rejects;
  }
};
static bool same(const Gate &gate, const char *expected) {
  return strcmp(gate.status(), expected) == 0;
}
static bool exercise(Gate &gate, Fake &port) {
  assert(gate.pending() && same(gate, "trial"));
  for (int i = 0; i < 30; ++i) {
    assert(!gate.poll(port, true, true));
    assert(port.accepts == 0 && port.rejects == 0);
    port.tick += 100;
  }
  return gate.poll(port, true, true);
}

int main() {
  // Existing boots never touch the selector or start a watchdog.
  for (int i = 0; i < 2; ++i) {
    Gate gate;
    Fake p;
    p.state = i ? Image::valid : Image::unknown;
    gate.begin(p);
    assert(!gate.pending() && same(gate, i ? "valid" : "unverified"));
    assert(gate.poll(p, false, false));
    assert(!p.checks && !p.arms && !p.accepts && !p.rejects);
  }
  // With and without a previous image, including counter wrap.  No HTTP
  // probe, ready clock or Wi-Fi connection is required to prove local boot.
  for (int i = 0; i < 2; ++i) {
    Gate gate;
    Fake p;
    p.tick = 0xfffffe00u;
    p.prior = i != 0;
    gate.begin(p);
    assert(p.watchdog == (p.prior ? 90000u : 0u));
    assert(!gate.poll(p, true, false));
    p.tick += 6000;
    assert(exercise(gate, p));
    assert(!p.watchdog && !p.rejects && p.accepts == 1);
    assert(same(gate, p.prior ? "passed" : "norollback"));
    assert(!gate.pending() && gate.poll(p, true, true));
    assert(p.accepts == 1);
    Gate next;
    next.begin(p);
    assert(!next.pending() && same(next,"valid"));
  }
  // A stalled loop breaks the stability interval.  Too few passes after
  // the gap must still block confirmation even when time has elapsed.
  {
    Gate gate;
    Fake p;
    gate.begin(p);
    for (int i = 0; i < 16; ++i) {
      assert(!gate.poll(p, true, true));
      p.tick += 100;
    }
    p.tick += 9000;
    for (int i = 0; i < 4; ++i) {
      assert(!gate.poll(p, true, true));
      p.tick += 1000;
    }
    assert(p.accepts == 0);
    assert(!gate.poll(p, false, true));
    assert(same(gate,"failed") && p.rejects == 1 && !p.watchdog);
  }
  {
    Gate gate;
    Fake p;
    gate.begin(p);
    p.tick = 74999;
    assert(!gate.poll(p, true, false) && gate.pending());
    p.tick++;
    assert(!gate.poll(p, true, false) && !gate.pending());
    assert(p.rejects == 1 && !p.accepts && !p.watchdog);
  }
  // Broken timer, write failure or a failed selector readback.
  for (int i = 0; i < 3; ++i) {
    Gate gate;
    Fake p;
    p.timerOK = i != 0;
    p.writeOK = i != 1;
    p.readbackOK = i != 2;
    gate.begin(p);
    if (i != 0) assert(!exercise(gate, p));
    assert(!gate.pending() && same(gate,"failed"));
    assert(!p.watchdog && p.rejects == 1 && p.accepts == (i ? 1 : 0));
  }
  // Never invalidate the only image, a lost fallback or an image whose
  // OTA selector no longer identifies it unambiguously as pending.
  for (int i = 0; i < 4; ++i) {
    Gate gate;
    Fake p;
    if (i == 0) p.prior = false;
    gate.begin(p);
    if (i == 1) p.prior = false;
    if (i == 2) p.state = Image::unknown;
    if (i == 3) p.state = Image::valid;
    assert(!gate.poll(p, false, true));
    assert(same(gate,"failed") && !p.accepts && !p.rejects && !p.watchdog);
  }
  puts("r12 trial boot gate tests passed");
}
