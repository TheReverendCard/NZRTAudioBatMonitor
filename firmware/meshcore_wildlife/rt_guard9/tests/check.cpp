// Desktop-only comparison against GUARD8U.  The caller provides old V3 and
// PulseMix under distinct names.  No firmware changes or network operations.
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "ClipScoring.h"
#include "Guard8.h"

using Clock=std::chrono::steady_clock;
static int64_t ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();}
static uint32_t tick(){ return uint32_t(ns()/1000); }
static int16_t pcm[384000];
static Guard8V3 original;
static pm8::Scorer oldPulse;
static pm::Scorer currentPulse;
static int32_t refFrame[750];

struct ReplayV3 : Scorer {
    unsigned frames=0, diff=0;
    void reset() { Scorer::reset(); frames=diff=0; }
    bool evaluate(const int16_t* samples, int32_t& output) {
        const bool valid=Scorer::evaluate(samples,output);
        assert(frames<750 && valid==(frames>=7));
        if ((valid?output:INT32_MIN)!=refFrame[frames]) ++diff;
        ++frames;
        return valid;
    }
};
static ReplayV3 fast;
static bool good(void*) { return true; }
struct Abort { int stop=0,calls=0; };
static bool check(void* p) {
    Abort& a=*static_cast<Abort*>(p);
    return ++a.calls < a.stop;
}
struct FixedV3 {
    int32_t peak;
    unsigned frames;
    void reset() {frames=0;}
    bool evaluate(const int16_t*,int32_t& result) {
        result=peak;
        return ++frames>=8;
    }
};

static void expectFallback(const tiers::Decision& d) {
    assert(!d.known && d.upload && !d.alert);
}
static void selfTests() {
    using namespace tiers;
    ClipScore s;
    FixedV3 test{};
    for (int32_t value : {-901,-900,599,600,1403,1404}) {
        test.peak=value;
        const bool ok=scoreClip(Selective,pcm,test,currentPulse,s,good,nullptr,tick);
        assert(ok && test.frames==750);
        const Decision d=scoredDecision(ok,s,Selective);
        assert(d.known && d.upload==(value>=600) && d.alert==(value>=1404));
        const bool needs=(value>=-900 && value<600);
        assert(s.kind==(needs?PulseKind::Full:PulseKind::Skipped));
        assert(s.blocks==(needs?4u:0u));
        expectFallback(scoredDecision(false,s,Selective));
        if (!needs) {
            expectFallback(scoredDecision(true,s,Broad));
            expectFallback(scoredDecision(true,s,Shadow));
        }
    }
    s.peak=-900;
    s.kind=PulseKind::LowerBound;
    s.blocks=1;
    s.pulse=35;
    auto hit=scoredDecision(true,s,Selective);
    assert(hit.known && hit.upload && !hit.alert);
    assert(std::isnan(s.fullPulse()) && s.lowerPulse()==35);
    s.pulse=34;
    expectFallback(scoredDecision(true,s,Selective));
    s.kind=PulseKind::Missing;
    s.peak=1404;
    expectFallback(scoredDecision(true,s,Selective));
    s.kind=PulseKind::Full;
    s.blocks=4;
    s.pulse=NAN;
    expectFallback(scoredDecision(true,s,Selective));
    test.peak=0;
    // Abort before or during V3, at the stage transition, while evaluating
    // PulseMix and just after all four blocks.  No incomplete score can reject.
    for (int point : {1,2,40,96,97,144,225}) {
        Abort a;
        a.stop=point;
        bool ok=scoreClip(Selective,pcm,test,currentPulse,s,check,&a,tick);
        assert(!ok && a.calls==point);
        expectFallback(scoredDecision(ok,s,Selective));
    }
    for (auto mode : {Shadow,Broad}) {
        test.peak=1404;
        const bool ok=scoreClip(mode,pcm,test,currentPulse,s,good,nullptr,tick);
        assert(ok && s.blocks==4 && s.kind==PulseKind::Full && test.frames==750);
        assert(scoredDecision(ok,s,mode).alert);
    }
    test.peak=INT32_MIN;
    bool ok=scoreClip(Selective,pcm,test,currentPulse,s,good,nullptr,tick);
    assert(!ok);
    expectFallback(scoredDecision(ok,s,Selective));
    Group g;
    Span span;
    span.group=1;
    span.order=1; assert(!g.consume(span,false));
    span.order=2; assert(g.consume(span,true));
    span.order=3; assert(!g.consume(span,true));
    span.order=4; span.group=2; assert(g.consume(span,true));
}

int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
#endif
    using namespace tiers;
    original.init();oldPulse.init();fast.init();currentPulse.init();
    selfTests();
    size_t index=0;
    for (;;) {
        const size_t count=fread(pcm,1,sizeof(pcm),stdin);
        if (!count && feof(stdin)) break;
        if (count!=sizeof(pcm)) return 2;
        const int64_t begin=ns();
        original.reset();
        pulse_train::Detector train;
        int32_t peak=INT32_MIN;
        bool onsets=false;
        for (int i=0;i<750;++i) {
            int32_t value=INT32_MIN;
            const bool present=original.evaluate(pcm+i*512,value);
            assert(present==(i>=7));
            refFrame[i]=value;
            if (!present) continue;
            peak=std::max(peak,value);
            onsets=train.update(value) || onsets;
        }
        const int64_t v3End=ns();
        pm8::Result ref{};
        const bool full=oldPulse.run(pcm,ref);
        const int64_t refEnd=ns();
        assert(full && std::isfinite(ref.finalScore));
        auto old=decide(full,ref.finalScore,peak,Selective);
        ClipScore s;
        const bool ok=scoreClip(Selective,pcm,fast,currentPulse,s,good,nullptr,tick);
        const int64_t newEnd=ns();
        const auto actual=scoredDecision(ok,s,Selective);
        assert(actual.known && old.known && fast.frames==750 && peak==s.peak && onsets==s.onsets);
        const bool need=needsPulse(peak);
        if (!need) assert(s.blocks==0 && s.kind==PulseKind::Skipped && std::isnan(s.fullPulse()));
        else if (s.blocks<4) assert(s.blocks && s.kind==PulseKind::LowerBound && s.lowerPulse()>=pulseUpload &&
                                     s.lowerPulse()<=ref.finalScore && std::isnan(s.fullPulse()));
        else assert(s.blocks==4 && s.fullPulse()==ref.finalScore);
        const auto diff=fast.diff;
        if (index%64==0) for (auto mode : {Shadow,Broad}) {
            ClipScore complete;
            const bool valid=scoreClip(mode,pcm,fast,currentPulse,complete,good,nullptr,tick);
            const auto check=scoredDecision(valid,complete,mode);
            const auto base=decide(true,ref.finalScore,peak,mode);
            assert(valid && complete.blocks==4 && complete.fullPulse()==ref.finalScore);
            assert(fast.frames==750 && !fast.diff && complete.peak==peak && complete.onsets==onsets);
            assert(check.known && check.alert==base.alert && check.upload==base.upload);
        }
        printf("%u,%d,%.7g,%u,%d,%d,%d,%lld,%lld,%lld\n",diff,peak,ref.finalScore,s.blocks,
            int(actual.upload!=old.upload),int(actual.alert!=old.alert),int(need),
            (long long)(v3End-begin),(long long)(newEnd-refEnd),(long long)(refEnd-v3End));
        fflush(stdout);
        ++index;
    }
    return 0;
}
