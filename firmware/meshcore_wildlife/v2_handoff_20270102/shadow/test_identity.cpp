#include "ClipScores.h"
#include <cassert>
int main() {
    shadow::ClipScores s; dual::Decision d{};
    const shadow::Key a{1, 7}, b{1, 8}, wrong{2, 8};
    assert(s.begin(a)); assert(s.fullClip(a)); assert(s.pulse(a, 60, true));
    assert(s.neural(a, 1500, false, true));
    assert(s.decision(a,d) && d.retainAcceptedWav && d.shadowAlert1404);
    assert(!s.begin(b)); assert(s.finish(a)); assert(!s.begin(a)); assert(!s.begin(wrong)); assert(s.begin(b));
    assert(!s.pulse(a,60,true) && !s.neural(a,1500,false,true));
    assert(!s.fullClip(wrong) && !s.finish(a));
    assert(s.decision(b,d) && d.retainAcceptedWav && !d.scoresComplete);
    assert(s.fullClip(b) && s.pulse(b,60,true) && s.neural(b,1500,false,false));
    assert(s.decision(b,d) && d.retainAcceptedWav && !d.scoresComplete && !d.shadowAlert600);
    assert(s.finish(b) && !s.decision(b,d) && !s.neural(b,1500,false,true));
}
