#pragma once
#include <stdint.h>
#include <cmath>
#include "model.h"
#include "PulseMixFull.h"

// G7T1.  Only applies to a complete field clip AFTER the unchanged GUARD6
// detector has finished writing it.  Model scores are not probabilities.
namespace tiers {
enum Mode : uint8_t { Legacy = 0, Shadow = 1, Selective = 2, Broad = 3 };
inline bool live(Mode m) { return m==Selective || m==Broad; }
inline const char *name(Mode m) {
  return m == Broad ? "broad" : m == Selective ? "selective" : m == Shadow ? "shadow" : "legacy";
}
constexpr int32_t v3Upload = 600;
constexpr int32_t v3Alert = model::cutoff;
constexpr float pulseUpload = 35.0f;
constexpr int32_t pulseV3Floor = -900;
constexpr float broadPulse = static_cast<float>(pm::kThreshold);
constexpr uint32_t budgetMs = 2000, quietMs = 7500;
static_assert(v3Upload < v3Alert && v3Alert == 1404, "Review thresholds if V3 changes");
struct Decision {
  bool known, upload, alert;
};
inline Decision decide(bool complete, float pulse, int32_t peak, Mode mode=Selective) {
  if (!complete || !std::isfinite(pulse) || peak == INT32_MIN)
    return {false, true, false};
  // A strong V3 hit always passes, even with poor PulseMix. Below that,
  // require both pulse evidence and weak V3 support in the same original.
  const bool supported=mode==Broad ? pulse>=broadPulse :
                       pulse>=pulseUpload && peak>=pulseV3Floor;
  return {true, supported || peak>=v3Upload, peak>=v3Alert};
}

// One producer (DSP). Use sample positions, not rounded UTC or shared event
// timestamps. Adjacent intervals are distinct. A gap ends a chain even when
// the next capture happens to use the same run number. Zero marks diagnostics.
struct Span {
  uint32_t order=0, group=0, startMs=0;
};
inline uint32_t nextId(uint32_t id) { return id == UINT32_MAX ? 1u : id + 1u; }
struct Sequence {
  Span latest;
  uint32_t run=0;
  uint64_t end=0;
  void gap() { end=0; }
  Span accept(uint32_t r, uint64_t first, uint32_t samples, uint32_t ms) {
    latest.order=nextId(latest.order);
    if (!end || r!=run || first>=end) {
      latest.group=latest.order;
      latest.startMs=ms;
    }
    run=r;
    end=first+samples;
    return latest;
  }
};

// Main-loop owner. Consume final decisions in the original capture order,
// even if workers finish out of order. A weak first clip never masks a hit.
struct Group {
  uint32_t next=1, id=0;
  bool flagged=false;
  bool consume(const Span &span, bool alert) {
    if (span.order!=next) return false;
    next=nextId(next);
    if (span.group!=id) { id=span.group; flagged=false; }
    if (flagged || !alert) return false;
    flagged=true;
    return true;
  }
};
} // namespace tiers
