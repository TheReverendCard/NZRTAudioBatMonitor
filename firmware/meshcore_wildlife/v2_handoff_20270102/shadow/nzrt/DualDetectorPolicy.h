#pragma once
// Host-tested shadow policy only; not yet wired into the field recorder.
#include <cstdint>
#include <cmath>
namespace dual {
constexpr float pulseCutoff=32.04293004351141f;  // Frozen RT replay threshold.
constexpr int32_t existingV3Cutoff=1404;
struct Input {
    bool pulseValid=false;
    float pulseScore=0;
    bool neuralValid=false;
    int32_t neuralPeak=0;
    bool neuralThreeOnsets=false;
    bool fullClip=false;
};
struct Decision {
    bool retainAcceptedWav;  // No destructive gating in shadow mode.
    bool priorityCandidate;
    bool scoresComplete;
    bool baselineNeural;
    bool shadowAlert1404;
    bool shadowAlert820;
    bool shadowAlert600;
};
inline Decision decide(const Input& in) {
    const bool p=in.fullClip && in.pulseValid && std::isfinite(in.pulseScore);
    const bool n=in.fullClip && in.neuralValid;
    const bool pulse=p && in.pulseScore>=pulseCutoff;
    const bool baseline=n && (in.neuralPeak>=existingV3Cutoff || in.neuralThreeOnsets);
    // Invalid/skipped is unknown, not a negative: still retain every accepted WAV.
    return {true, pulse||baseline, p&&n, baseline,
            pulse&&baseline, pulse&&n&&in.neuralPeak>=820,
            pulse&&n&&in.neuralPeak>=600};
}
}
