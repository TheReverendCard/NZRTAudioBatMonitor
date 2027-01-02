#include "V3Scorer.h"
#include <cstdio>
#include <cstdint>
#include <climits>
static Scorer scorer;
static int16_t pcm[384000];
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    FILE* f=nullptr;
#ifdef _MSC_VER
    if(fopen_s(&f,argv[1],"rb"))return 3;
#else
    f=fopen(argv[1],"rb"); if(!f)return 3;
#endif
    auto n=fread(pcm,sizeof(int16_t),384000,f);int extra=fgetc(f);fclose(f);
    if(n!=384000 || extra!=EOF)return 4;
    scorer.init();int32_t peak=INT32_MIN;
    for(int i=0;i<750;++i){int32_t v=0;if(scorer.evaluate(pcm+i*512,v) && v>peak)peak=v;}
    std::printf("%ld\n",long(peak));
}
