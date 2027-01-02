#include "PassContinuation.h"
#include "BA1Route.h"
#include <cassert>
#include <cstdio>
#include <cmath>
#include "WildlifeScoring.h"
#include "DeliveryPolicy.h"
int main(){
 assert(!BatRoute::fallback(0));assert(BatRoute::fallback(1));assert(BatRoute::fallback(UINT32_MAX));
 assert(BatRoute::addressed(true,false));assert(BatRoute::addressed(false,true));assert(!BatRoute::addressed(false,false));
 RtPass::ClipSequence ids;
 assert(ids.admit(100,false)==100);
 assert(ids.admit(0,true)==101);
 assert(ids.admit(101,false)==102);
 assert(ids.admit(105,false)==105);
 assert(ids.admit(0,true)==106);
 assert(ids.admit(106,false)==107);
 assert(!RtPass::keepTail(false,2,true));
 assert(!RtPass::keepTail(true,1,true));
 assert(!RtPass::keepTail(true,2,false));
 assert(RtPass::keepTail(true,2,true));
 RtPass::Policy p; assert(!p.eligible(1620,1620,5,1));
 p.evidence(1500,true); assert(p.eligible(1620,1620,2,1));
 assert(!p.eligible(1620,1620,1,1));assert(!p.eligible(1750,1750,3,1));
 assert(!p.eligible(2501,1620,3,1));
 unsigned ordinal=1; for(unsigned i=1;i<9;i++){ordinal=p.next(ordinal);assert(ordinal==i+1);}
 assert(p.next(9)==1);
 // 192kHz; 2-second chunks and exact overlapping samples at nominal stride.
 static_assert((8*RtPass::strideMs+2000)==14960,"nominal cap");
 constexpr unsigned overlap=192*(2000-RtPass::strideMs);
 static_assert(overlap==72960,"overlap");
 // Existing alert aggregation operates on overlapping PCM spans, not clip IDs.
 tiers::Sequence spans; tiers::Group alerts;
 for(unsigned i=0;i<10;i++){
   auto span=spans.accept(2,uint64_t(i)*311040,384000,i*1620);
   assert(alerts.consume(span,true)==(i==0));
 }
 spans.gap();auto separate=spans.accept(2,0,384000,0);
 assert(alerts.consume(separate,true));
 p.gap();assert(!p.fresh(2000));
 p.evidence(0xffffff00u,true);assert(p.fresh(0x100u));assert(!p.fresh(0x1000u));
 // Same inexpensive analyzer used by firmware: two short separated 40 kHz
 // pulses qualify, a continuous tone and empty background do not.
 WildlifeScoring::Analyzer a; float pcm[3840]={},band[3840]={};
 for(int w=0;w<9;++w){
  for(int i=0;i<3840;++i){bool burst=(w==0||w==4)&&i<1920;pcm[i]=band[i]=burst?0.1f*std::sin(6.283185307179586*40000.0*i/192000.0):0;}
  a.window(pcm,band,0.001f,true);
 }
 assert(a.recentTrain());
 a.reset();
 for(int w=0;w<9;++w){
  for(int i=0;i<3840;++i) pcm[i]=band[i]=0.1f*std::sin(6.283185307179586*40000.0*i/192000.0);
  a.window(pcm,band,0.001f,true);
 }
 assert(!a.recentTrain());
 a.reset();assert(!a.recentTrain());
 puts("PASS15 policy: evidence, pressure, age, rollover, reset, wrap, overlap");
}
