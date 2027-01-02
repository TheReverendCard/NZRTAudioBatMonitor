#pragma once
// Experimental full-clip port of PulseMix blocks.py (mix53).
// The radix-2 kernel adapts GUARD6 nzrt/RTFeatures.h, see GUARD6-LICENSE.txt.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>

namespace pm {
constexpr int kSamples = 384000;
constexpr double kThreshold = 32.04293004351141;
struct Result { float first, finalScore; };

// One instance belongs to one worker.  Keep off the stack.  The caller retains
// the PCM.  No allocation, serial output or queue operations in the hot path.
class Scorer {
    struct C { float re, im; };
    struct Hit { int t; float db; };
    float hann[192], band[500][15], low[500], amp[500], temp[500], base[15], nextBase[15];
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
    void reference(float* target) {
        for (int k=0; k<15; ++k) {
            for (int f=0; f<500; ++f) temp[f]=band[f][k];
            std::nth_element(temp,temp+250,temp+500);
            const float a=*std::max_element(temp,temp+250);
            target[k]=floorAt((a+temp[250])*.5f,1.f);
        }
    }
    bool block(const int16_t* pcm, int offset, bool (*check)(void*), void* ctx) {
        for (int f=0; f<500; ++f) {
            if (check && f%16==0 && !check(ctx)) return false;
            spectrum(pcm+192*f,f);
        }
        reference(nextBase);
        if (!offset) std::copy(nextBase,nextBase+15,base);
        int kept=0;
        for (int j=0;j<hitCount;++j) if (recent[j].t>=offset-350) recent[kept++]=recent[j];
        hitCount=kept;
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
        std::copy(nextBase,nextBase+15,base);
        return true;
    }
public:
    void init() {
        constexpr double tau=6.2831853071795864769;
        for (int k=0; k<192; ++k) {
            hann[k]=float(.5-.5*cos(tau*k/191.0));
            root[k]={float(cos(tau*k/192.0)),float(-sin(tau*k/192.0))};
        }
    }
    // The running best never decreases.  Stop at the first proven pass.
    // A pass in fewer than four blocks is a lower bound, never a final score.
    bool runUntil(const int16_t* pcm, float threshold, float& score, unsigned& blocks,
                  bool (*check)(void*), void* ctx) {
        best=-1000;
        hitCount=0;
        blocks=0;
        for (int i=0;i<4;++i) {
            if (!block(pcm+96000*i,500*i,check,ctx)) {
                hitCount=-1;
                return false;
            }
            ++blocks;
            if (best>=threshold) break;
        }
        score=best;
        hitCount=-1;
        return true;
    }
    // Four 500 ms blocks from one complete clip; no state survives a run.
    bool run(const int16_t* pcm, Result& result, bool (*check)(void*)=nullptr, void* ctx=nullptr) {
        best=-1000;
        hitCount=0;
        if (!block(pcm,0,check,ctx) || !block(pcm+96000,500,check,ctx)) { hitCount=-1; return false; }
        const float first=best;
        if (!block(pcm+192000,1000,check,ctx) || !block(pcm+288000,1500,check,ctx)) { hitCount=-1; return false; }
        hitCount=-1;
        result={first,best}; return true;
    }
};
} // namespace pm
