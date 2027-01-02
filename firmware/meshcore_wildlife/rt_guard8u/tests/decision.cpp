#include <cstdio>
#include <cassert>
#include <chrono>
#include <array>
#include <algorithm>
#include <vector>
#include <cstdint>
#include <cmath>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "DeliveryPolicy.h"
#include "V3Scorer.h"
#include "V3Test.h"
#include "PmTest.h"
using Clock=std::chrono::steady_clock;
static int64_t ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();}
static Scorer v3;
static V3TestScorer fast;
static pm::Scorer pmfull;
static pmtest::Scorer pmshort;
static int16_t pcm[384000];
struct Score{int32_t peak;int32_t frame[750];};
template<class T> void run(T &s,Score &out){
 s.reset();
 out.peak=INT32_MIN;
 for(int i=0;i<750;++i) {
    int32_t value=INT32_MIN;
    const bool ok=s.evaluate(pcm+i*512,value);
    assert(ok==(i>=7));
    if(ok)out.peak=std::max(out.peak,value);
    out.frame[i]=value;
 }
}
int main(){
#ifdef _WIN32
 _setmode(_fileno(stdin),_O_BINARY);
#endif
 v3.init();fast.init();pmfull.init();pmshort.init();
 fprintf(stderr,"sizeof V3=%zu PM=%zu\n",sizeof(v3),sizeof(pmfull));
 int index=0;
 while(fread(pcm,sizeof(pcm),1,stdin)==1){
    Score a{},b{};
    int64_t stamp=ns(),v[2]={};
    for(int o=0;o<2;++o){
      int pass=(index+o)%2;
      if(pass)run(fast,b);else run(v3,a);
      int64_t t=ns();
      v[pass]=t-stamp;
      stamp=t;
    }
    int diff=0;
    for(int i=0;i<750;++i)if(a.frame[i]!=b.frame[i])++diff;
    pm::Result res{};
    bool flag=pmfull.run(pcm,res);
    assert(flag);
    int64_t pmTime=ns()-stamp;
    auto orig=tiers::decide(true,res.finalScore,a.peak,tiers::Selective);
    int n=0;
    const bool need=a.peak>=tiers::pulseV3Floor && a.peak<tiers::v3Upload;
    float pu=NAN;
    if(need){n=int(pmshort.decisionOnly(pcm,tiers::pulseUpload,pu));assert(n>=1 && n<=4);}
    const bool upload=a.peak>=tiers::v3Upload || (need && pu>=tiers::pulseUpload);
    const bool alert=a.peak>=tiers::v3Alert;
    printf("%d,%d,%.7g,%d,%d,%d,%d,%lld,%lld,%lld\n",diff,a.peak,res.finalScore,n,int(upload!=orig.upload),int(alert!=orig.alert),int(need),v[0],v[1],pmTime);
    fflush(stdout);
    ++index;
 }
 return 0;
}
