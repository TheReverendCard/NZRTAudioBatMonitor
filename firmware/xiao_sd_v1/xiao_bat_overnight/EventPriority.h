#pragma once
// V1. First-second upload priority only. Never drop or shorten audio based on this result.
// Adapted from PulseMix mix53 (blocks.py) and V2-PulseBench/bench/V2PulseTiming/PulseMix.h.
// The radix-2 kernel adapts GUARD6 nzrt/RTFeatures.h.
// MIT License
//
// Copyright (c) 2025 Scott Powell / rippleradios.com
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#include <new>
#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>

namespace EventPriority {
constexpr int kSamples = 192000;
constexpr double kThreshold = 38.009174833370665; // V1 cutoff, no margin.
namespace detail {
struct Result { float first, finalScore; };

// One instance belongs to one worker.  Keep off the stack.  The caller retains
// the PCM.  No allocation, serial output or queue operations in the hot path.
class Scorer {
    struct C { float re, im; };
    struct Hit { int t; float db; };
    float hann[192], band[500][15], low[500], amp[500], temp[500], base[15];
    C root[192], x[3][64];
    Hit recent[16];
    int hitCount=-1;
    float best;

    static C mul(C p, C q) {
        return {p.re*q.re - p.im*q.im, p.re*q.im + p.im*q.re};
    }
    static float db(float a) { return 20.f * log10f(a < 1e-5f ? 1e-5f : a); }
    static float cap(float a, float hi) { return a > hi ? hi : a; }
    static float floorAt(float a, float lo) { return a < lo ? lo : a; }

    // Three interleaved subsequences give exact 1 kHz bin centres without
    // padding 192 samples out to 256.  Only bins 10..30 and 32..46 are used.
    void fft64(C* z) {
        for (int i=1, j=0; i<64; ++i) {
            int bit=32;
            for (; j & bit; bit>>=1) j ^= bit;
            j ^= bit;
            if (i<j) std::swap(z[i],z[j]);
        }
        for (int n=2; n<=64; n*=2) {
            const int step=192/n;
            for (int i=0; i<64; i+=n) {
                for (int j=0; j<n/2; ++j) {
                    const C p=z[i+j], q=mul(z[i+j+n/2],root[step*j]);
                    z[i+j]     = {p.re+q.re, p.im+q.im};
                    z[i+j+n/2] = {p.re-q.re, p.im-q.im};
                }
            }
        }
    }
    void spectrum(const int16_t* pcm, int f) {
        for (int s=0; s<3; ++s) {
            for (int j=0; j<64; ++j) {
                const int k=j*3+s;
                x[s][j]={pcm[k]*hann[k],0};
            }
            fft64(x[s]);
        }
        float lowPower=0;
        for (int k=10; k<=46; ++k) {
            if (k==31) continue;
            const C b=mul(x[1][k],root[k]), c=mul(x[2][k],root[2*k]);
            const float re=x[0][k].re+b.re+c.re, im=x[0][k].im+b.im+c.im;
            const float a=re*re+im*im;
            if (k<=30) lowPower=floorAt(lowPower,a);
            else band[f][k-32]=sqrtf(a);
        }
        low[f]=sqrtf(lowPower);
    }
    void reference() {
        // Both halves use the first half's median.  The next median would
        // only be used by a third half-second, outside this experiment.
        for (int k=0; k<15; ++k) {
            for (int f=0; f<500; ++f) temp[f]=band[f][k];
            std::nth_element(temp,temp+250,temp+500);
            const float a=*std::max_element(temp,temp+250);
            base[k]=floorAt((a+temp[250])*.5f,1.f);
        }
    }
    void block(const int16_t* pcm, int offset) {
        for (int f=0; f<500; ++f) spectrum(pcm+192*f,f);
        if (!offset) reference();
        float sum=0;
        for (int f=0; f<500; ++f) {
            float a=0;
            for (int k=0; k<15; ++k) a=floorAt(a,band[f][k]/base[k]);
            sum+=a;
            amp[f]=a;
        }
        const float persistence=db(sum/500.f);
        // At equal amplitudes prefer the later local maximum.  NumPy's
        // default tie ordering can differ on repeated or quantised signals.
        int ids[8], count=0;
        for (int f=0; f<500; ++f) {
            if (amp[f]<2 || (f>0 && amp[f]<amp[f-1]) ||
                (f<499 && amp[f]<=amp[f+1])) continue;
            int j=count;
            while (j>0 && amp[ids[j-1]]<=amp[f]) {
                if (j<8) ids[j]=ids[j-1];
                --j;
            }
            if (j<8) ids[j]=f;
            if (count<8) ++count;
        }
        // Only earlier hits can form a pair.  Evaluate in time order.
        for (int i=1; i<count; ++i) {
            for (int j=i; j>0 && ids[j]<ids[j-1]; --j)
                std::swap(ids[j],ids[j-1]);
        }
        for (int i=0; i<count; ++i) {
            const int f=ids[i], time=offset+f;
            const float strength=db(amp[f]);
            float pair=0;
            for (int j=0; j<hitCount; ++j) {
                const int dt=time-recent[j].t;
                if (dt>=30 && dt<=350) pair=floorAt(pair,recent[j].db);
            }
            recent[hitCount++]={time,strength};
            float peak=0, total=0;
            int bin=0, width=0;
            for (int k=0; k<15; ++k) {
                const float b=band[f][k];
                peak=floorAt(peak,b);
                total+=b;
                if (b/base[k]>band[f][bin]/base[bin]) bin=k;
            }
            peak+=1;
            for (int k=0; k<15; ++k) width+=band[f][k]>=peak*.45f;
            const float lowTerm=cap(floorAt(db(peak/(1+low[f])),-10),10);
            const float s=cap(strength,32)+cap(cap(pair,strength),22)
                +.7f*lowTerm+db(peak/(1+total/15.f))
                -.5f*cap(floorAt(float(width-3),0),8)-persistence
                -.75f*fabsf(float(bin-6));
            best=floorAt(best,s);
        }
    }
public:
    void init() {
        constexpr double tau=6.2831853071795864769;
        for (int k=0; k<192; ++k) {
            hann[k]=float(.5-.5*cos(tau*k/191.0));
            root[k]={float(cos(tau*k/192.0)),float(-sin(tau*k/192.0))};
        }
    }
    // First then second, once each, on the same scorer.  No state survives
    // the next first() call.  Each half contains 96,000 samples.
    float first(const int16_t* half) {
        best=-1000;
        hitCount=0;
        block(half,0);
        return best;
    }
    float second(const int16_t* half) {
        if (hitCount<0 || hitCount>8) return NAN;
        block(half,500);
        hitCount=-1;
        return best;
    }
    Result run(const int16_t* pcm) {
        const float a=first(pcm);
        return {a,second(pcm+kSamples/2)};
    }
};

inline Scorer*& instance() {
    static Scorer* ptr = nullptr;
    return ptr;
}
} // namespace detail

constexpr size_t kScratchBytes = sizeof(detail::Scorer);

// Call at startup, after reserving the recorder's essential buffers and
// before starting the sole scoring worker. Lifetime equals the firmware's.
inline bool begin() {
    detail::Scorer*& worker = detail::instance();
    if (worker) return true;
#if defined(ARDUINO_ARCH_ESP32) || defined(ESP_PLATFORM)
    void* mem = heap_caps_malloc(kScratchBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) return false;
    worker = new (mem) detail::Scorer();
#else
    static detail::Scorer hostScorer;
    worker = &hostScorer;
#endif
    worker->init();
    return true;
}

// One worker only. Input stays valid and immutable throughout the call.
// The count is in mono 192 kHz PCM16 samples, not bytes. Use the recorded
// signal before any decimation for detection. Unknowns get priority.
inline bool priority(const int16_t* pcm, size_t samples, float& score) {
    score = NAN;
    detail::Scorer* worker = detail::instance();
    if (!worker || !pcm || samples < size_t(kSamples)) return true;
    score = worker->run(pcm).finalScore;
    return !std::isfinite(score) || score >= kThreshold;
}
} // namespace EventPriority
