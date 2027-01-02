#pragma once
#include "DeliveryPolicy.h"
#include "V3Scorer.h"
#include "pulse_train.h"

// One complete 2 s field clip, processed only while the shadow reader holds
// its immutable PCM lease.  No output from a cancelled call may be acted on.
namespace tiers {
enum class PulseKind : uint8_t { Missing, Skipped, LowerBound, Full };
struct ClipScore {
    int32_t peak=INT32_MIN;
    bool onsets=false;
    PulseKind kind=PulseKind::Missing;
    unsigned blocks=0;
    float pulse=NAN;
    uint32_t v3Us=0, pulseUs=0;

    const char* pulseKind() const {
        switch (kind) {
            case PulseKind::Skipped: return "skipped";
            case PulseKind::LowerBound: return "lower_bound";
            case PulseKind::Full: return "full";
            default: return "missing";
        }
    }
    float fullPulse() const { return kind==PulseKind::Full ? pulse : NAN; }
    float lowerPulse() const { return kind==PulseKind::LowerBound ? pulse : NAN; }
};

inline bool needsPulse(int32_t peak) {
    return peak>=pulseV3Floor && peak<v3Upload;
}

// A skip is only legal after a complete V3 pass in selective mode.  Keep
// decide()'s normal refusal of unavailable or non-finite scores everywhere else.
inline Decision scoredDecision(bool complete, const ClipScore& s, Mode mode) {
    if (!complete || s.peak==INT32_MIN) return {false,true,false};
    if (mode==Selective && s.kind==PulseKind::Skipped && !s.blocks && !needsPulse(s.peak))
        return {true,s.peak>=v3Upload,s.peak>=v3Alert};
    const bool full=s.kind==PulseKind::Full && s.blocks==4;
    const bool proven=mode==Selective && needsPulse(s.peak) &&
        s.kind==PulseKind::LowerBound && s.blocks>0 && s.blocks<4 && s.pulse>=pulseUpload;
    return decide(full || proven,s.pulse,s.peak,mode);
}

// The optional desktop wrapper records each frame from the same V3 pass.
template<class V3> inline bool scoreClip(Mode mode, const int16_t* pcm, V3& v3,
        pm::Scorer& pulse, ClipScore& s, bool (*check)(void*), void* ctx,
        uint32_t (*microsNow)()) {
    s=ClipScore{};
    if (mode==Legacy || !check(ctx)) return false;
    // Preserve both full scores and the previous work order in shadow/broad.
    if (mode!=Selective) {
        pm::Result result{};
        const uint32_t start=microsNow();
        const bool ok=pulse.run(pcm,result,check,ctx);
        s.pulseUs=microsNow()-start;
        if (!ok || !std::isfinite(result.finalScore)) return false;
        s.pulse=result.finalScore;
        s.kind=PulseKind::Full;
        s.blocks=4;
    }
    const uint32_t start=microsNow();
    pulse_train::Detector train;
    v3.reset();
    for (unsigned frame=0;frame<750;++frame) {
        if (frame%8==0 && !check(ctx)) {
            s.v3Us=microsNow()-start;
            return false;
        }
        int32_t value;
        if (v3.evaluate(pcm+frame*512,value)) {
            s.peak=std::max(s.peak,value);
            s.onsets=train.update(value) || s.onsets;
        }
    }
    s.v3Us=microsNow()-start;
    if (s.peak==INT32_MIN || !check(ctx)) return false;
    if (mode!=Selective) return true;
    if (!needsPulse(s.peak)) {
        s.kind=PulseKind::Skipped;
        return true;
    }
    const uint32_t pulseStart=microsNow();
    const bool ok=pulse.runUntil(pcm,pulseUpload,s.pulse,s.blocks,check,ctx);
    s.pulseUs=microsNow()-pulseStart;
    if (!ok || !std::isfinite(s.pulse)) return false;
    s.kind=s.blocks==4 ? PulseKind::Full : PulseKind::LowerBound;
    return check(ctx);
}
} // namespace tiers
