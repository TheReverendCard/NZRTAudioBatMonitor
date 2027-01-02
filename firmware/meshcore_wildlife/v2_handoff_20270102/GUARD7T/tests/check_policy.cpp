// Replay through the actual decision function using saved per-component scores.
// Input rows are grade, PulseMix and V3 peak. No file names, audio or keys.
#include "DeliveryPolicy.h"
#include <cassert>
#include <cstdio>
int main() {
  int grade,peak,clips=0,selective=0,broad=0,hits=0,positive=0;
  float pulse;
  while (std::scanf("%d %f %d",&grade,&pulse,&peak)==3) {
    assert(grade>=1 && grade<=5);
    auto s=tiers::decide(true,pulse,peak);
    auto b=tiers::decide(true,pulse,peak,tiers::Broad);
    assert(s.known && b.known && s.alert==b.alert);
    assert(!s.alert || s.upload);
    assert(!s.upload || b.upload);
    if (grade>=4) {assert(s.upload);++positive;}
    ++clips;selective+=s.upload;broad+=b.upload;hits+=s.alert;
  }
  std::printf("clips=%d positive_components=%d selective=%d broad=%d alert_components=%d\n",
              clips,positive,selective,broad,hits);
  assert(clips==10637 && selective==3154 && broad==7266);
}
