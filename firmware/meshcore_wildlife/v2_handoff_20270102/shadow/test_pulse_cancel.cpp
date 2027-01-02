#include "PulseMixFull.h"
#include <cassert>
#include <cmath>
static pm::Scorer scorer;
static int16_t pcm[pm::kSamples]{};
static bool cancel(void* p) { return ++*static_cast<int*>(p) < 12; }
int main() {
    scorer.init(); pm::Result r{123,456}; int checks=0;
    assert(!scorer.run(pcm,r,cancel,&checks));
    assert(r.first==123 && r.finalScore==456);
    assert(scorer.run(pcm,r));
    assert(std::isfinite(r.first) && std::isfinite(r.finalScore));
}
