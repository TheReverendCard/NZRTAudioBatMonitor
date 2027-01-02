#pragma once
#include <stdint.h>
// Fixed two-second chunks with sample-overlap retained for receiver-side joining.
// A separate pass group rolls over after nine chunks, with no capture gap.
namespace RtPass {
constexpr uint32_t strideMs=1620, latestMs=1740, evidenceMs=1000;
constexpr unsigned freeReserve=2, maxChunks=9;
struct Policy {
 uint32_t last=0; bool known=false;
 void gap(){known=false;}
 void evidence(uint32_t now,bool credible){if(credible){last=now;known=true;}}
 bool fresh(uint32_t now)const{return known && uint32_t(now-last)<=evidenceMs;}
 bool eligible(uint32_t now,uint32_t age,unsigned free,unsigned ordinal)const{
   return age>=strideMs && age<=latestMs && fresh(now) && free>=freeReserve && ordinal>0 && ordinal<=maxChunks;
 }
 unsigned next(unsigned ordinal)const{return ordinal>=maxChunks?1:ordinal+1;}
};
}
