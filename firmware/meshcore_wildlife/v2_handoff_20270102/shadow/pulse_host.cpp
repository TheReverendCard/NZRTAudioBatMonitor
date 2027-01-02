#include "PulseMixFull.h"
#include <cstdio>
#include <cstdint>
static pm::Scorer scorer;
static int16_t pcm[pm::kSamples];
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    FILE* f=nullptr;
#ifdef _MSC_VER
    if (fopen_s(&f,argv[1],"rb")) return 3;
#else
    f=fopen(argv[1],"rb"); if (!f) return 3;
#endif
    auto n=fread(pcm,sizeof(int16_t),pm::kSamples,f);
    int extra=fgetc(f); fclose(f);
    if (n!=pm::kSamples || extra!=EOF) return 4;
    scorer.init(); pm::Result r{}; if (!scorer.run(pcm,r)) return 5;
    std::printf("%.9g %.9g\n",r.first,r.finalScore);
}
