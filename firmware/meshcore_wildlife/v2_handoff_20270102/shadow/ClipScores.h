#pragma once
#include <cstdint>
#include "DualDetectorPolicy.h"

// Caller serializes access. A generation identifies one use of one slot.
// This module only records shadow scores: it never owns or discards audio.
namespace shadow {
struct Key { uint32_t slot; uint64_t generation; };
class ClipScores {
    Key key_{};
    bool active_ = false;
    bool initialized_ = false;
    dual::Input input_{};
    bool matches(Key k) const { return active_ && k.slot == key_.slot && k.generation == key_.generation; }
public:
    // One instance belongs to one physical slot. Never reuse a generation.
    bool begin(Key k) {
        if (active_ || (initialized_ && (k.slot != key_.slot || k.generation <= key_.generation))) return false;
        key_ = k; initialized_ = true; active_ = true; input_ = {}; return true;
    }
    bool finish(Key k) { if (!matches(k)) return false; active_ = false; return true; }
    bool pulse(Key k, float value, bool valid) {
        if (!matches(k)) return false;
        input_.pulseValid = valid; input_.pulseScore = value; return true;
    }
    bool neural(Key k, int32_t peak, bool onsets, bool valid) {
        if (!matches(k)) return false;
        input_.neuralValid = valid; input_.neuralPeak = peak;
        input_.neuralThreeOnsets = onsets; return true;
    }
    bool fullClip(Key k) { if (!matches(k)) return false; input_.fullClip = true; return true; }
    bool decision(Key k, dual::Decision& out) const {
        if (!matches(k)) return false; out = dual::decide(input_); return true;
    }
};
}
