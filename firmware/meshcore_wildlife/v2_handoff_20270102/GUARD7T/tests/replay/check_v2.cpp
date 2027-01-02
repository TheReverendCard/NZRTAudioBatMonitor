// MSVC host driver for Trial 01 and full-clip PulseMix.
#include "V3Scorer.h"
#include "PulseMixFull.h"
#include <cstdio>
#include <fcntl.h>
#include <io.h>
static Scorer neural;
static pm::Scorer pulse;
static int16_t pcm[384000];
int main() {
    _setmode(_fileno(stdin), _O_BINARY);
    neural.init();
    pulse.init();
    for (;;) {
        auto n=std::fread(pcm,1,sizeof(pcm),stdin);
        if (!n && std::feof(stdin)) return 0;
        if (n!=sizeof(pcm)) return 1;
        neural.reset();
        int32_t peak=INT32_MIN;
        for (int i=0;i<750;i++) {
            int32_t value=0;
            if (neural.evaluate(pcm+512*i,value)!=(i>=7)) return 2;
            if (i>=7) peak=std::max(peak,value);
        }
        pm::Result score{};
        if(!pulse.run(pcm,score)) return 3;
        std::printf("%d,%.10g,%.10g\n",int(peak),double(score.first),double(score.finalScore));
        std::fflush(stdout);
    }
}
