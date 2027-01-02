#pragma once
#include <stdint.h>
#include <stddef.h>
#include <cmath>
namespace Night {
constexpr uint64_t SECOND=1000000ULL;
constexpr uint64_t AGE=300*SECOND;
// Offer each new WAV immediately. A verified, unsent reference may wait
// behind likely bats for at most five minutes before joining the oldest tier.
struct Rank {
  uint64_t born=0, due=0;
  float score=NAN;
  bool high(double cutoff)const{return !std::isfinite(score) || score>=cutoff;}
  int tier(uint64_t now,double cutoff,bool strict)const{
    if(now<due || (strict && !high(cutoff)))return -1;
    if(now-born>=AGE)return 2;
    return high(cutoff)?1:0;
  }
};
template<class Entry>
inline int next(const Entry* entries,size_t count,uint64_t now,double cutoff,bool strict){
  int pick=-1,best=-1;
  for(size_t i=0;i<count;++i){
    int rank=entries[i].tier(now,cutoff,strict);
    if(rank<0)continue;
    if(pick<0 || rank>best || (rank==best && entries[i].born<entries[pick].born)){
      pick=int(i);best=rank;
    }
  }
  return pick;
}
inline uint32_t budget(size_t bytes){
  // Give large clips more time on weak links. The transport also limits stalls.
  const size_t ms=10000+bytes/100;
  return ms<20000?20000:ms>50000?50000:uint32_t(ms);
}
inline bool continueTail(bool capped,bool hadCandidate,uint64_t elapsed,uint64_t tail){
  return capped && hadCandidate && elapsed<tail;
}
inline size_t append(size_t used,size_t limit,size_t block){
  return limit-used<block?limit-used:block;
}
}
