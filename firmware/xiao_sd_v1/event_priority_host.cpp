// Offline test driver for EventPriority.h.  Do not put this file in a sketch.
#include "EventPriority.h"
#include <cassert>
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using EventPriority::kSamples;
using EventPriority::priority;
static int16_t pcm[kSamples+1];

// Same synthetic cases as V2-PulseBench, including a pair across 500 ms.
static void fixture(int mode) {
    uint32_t state=0x5eed3761u;
    for (int i=0; i<kSamples; ++i) {
        state^=state<<13;
        state^=state>>17;
        state^=state<<5;
        int sample=int(state>>22)-512;
        const int ms=i/192;
        const bool pulse=ms==470 || ms==535 || ms==649 || ms==826;
        if (mode==2 && pulse) sample+=((i*38)%192)<96 ? 6500 : -6500;
        pcm[i]=mode ? int16_t(sample) : 0;
    }
}

int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
#endif
    const uint16_t endian=1;
    if (*reinterpret_cast<const unsigned char*>(&endian)!=1) return 1;
    float score=0;
    assert(priority(pcm,kSamples,score) && std::isnan(score));
    assert(EventPriority::begin());
    auto* first=EventPriority::detail::instance();
    assert(EventPriority::begin() && EventPriority::detail::instance()==first);
    assert(priority(nullptr,kSamples,score) && std::isnan(score));
    assert(priority(pcm,kSamples-1,score) && std::isnan(score));
    for (int i=0; i<6; ++i) {
        const int mode=i%3;
        const float ref[]={-1000.f,28.778662f,66.586648f};
        fixture(mode);
        const bool high=priority(pcm,kSamples,score);
        assert(high==(mode==2) && std::fabs(score-ref[mode])<.02f);
        pcm[kSamples]=-32768;
        float again;
        assert(priority(pcm,kSamples+1,again)==high && score==again);
    }
    std::fprintf(stderr,"Synthetic tests PASS, scratch bytes %zu\n",EventPriority::kScratchBytes);
    for (;;) {
        uint32_t n=0;
        const size_t got=std::fread(&n,1,sizeof n,stdin);
        if (!got && std::feof(stdin)) return 0;
        if (got!=sizeof n || n>kSamples || std::fread(pcm,sizeof(int16_t),n,stdin)!=n) return 2;
        bool high=priority(pcm,n,score);
        std::printf("%d %.9g\n",int(high),double(score));
        std::fflush(stdout);
    }
}
