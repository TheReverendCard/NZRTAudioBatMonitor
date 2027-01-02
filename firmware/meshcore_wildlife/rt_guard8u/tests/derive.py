"""Build temporary desktop-only scorer variants for decision equivalence."""
import sys
from pathlib import Path

work = Path(sys.argv[1])
n = Path(__file__).resolve().parent.parent / 'overlay/nzrt'
txt=(n/'V3Scorer.h').read_text("utf8")
assert txt.count('class Scorer {')==1
txt=txt.replace('class Scorer {','class V3TestScorer {')
# Packed 256-complex FFT only. Preserve original stage order/per-butterfly arithmetic.
i=txt.index('    void referenceBands(')
txt=txt[:i]+'''
    template<int width> inline void fixedStage() {
        constexpr int size=256, half=width/2, step=N/width;
        for(int base=0;base<size;base+=width) {
            int a=base,b=a+half;
            const float x=re[b]*cs[0]-im[b]*sn[0],y=re[b]*sn[0]+im[b]*cs[0];
            re[b]=re[a]-x; im[b]=im[a]-y; re[a]+=x; im[a]+=y;
            for(int k=1;k<half;++k) {
                const int p=base+k, q=p+half, t=k*step;
                float x=re[q]*cs[t]-im[q]*sn[t],y=re[q]*sn[t]+im[q]*cs[t];
                re[q]=re[p]-x; im[q]=im[p]-y; re[p]+=x; im[p]+=y;
            }
        }
    }
''' +txt[i:]
txt=txt.replace('        fft(half);','        fixedStage<2>();fixedStage<4>();fixedStage<8>();fixedStage<16>();\n        fixedStage<32>();fixedStage<64>();fixedStage<128>();fixedStage<256>();')
i=txt.index('        for(int i=0;i<64;++i)')
j=txt.index('        score=model::bias;',i)
txt=txt[:i]+'''
        for (unsigned tap=0;tap<4;++tap){
            const float *h=history[(newest+8-model::taps[tap])%8];
            for(unsigned band=0;band<16;++band) {
                const unsigned i=tap*16+band;
                const float z=(h[band]-model::mean[i])/model::std[i];
                const int q=lrintf(fminf(127,fmaxf(-127,z/float(model::sx))));
                const int8_t* w=&model::qw[i*12];
                for(int j=0;j<12;++j)hidden[j]+=q*w[j];
            }
        }
''' +txt[j:]
(work/'V3Test.h').write_text(txt,'utf8')
txt=(n/'PulseMixFull.h').read_text('utf8').replace('namespace pm {','namespace pmtest {')
i=txt.index('    // Four 500 ms')
txt=txt[:i]+'''
    // Experimental decision test. Do NOT log a lower bound as final PulseMix.
    unsigned decisionOnly(const int16_t* pcm,float threshold,float& out){
        best=-1000;hitCount=0;
        unsigned used=0;
        for (int t=0;t<4;++t) {
            if(!block(pcm+96000*t,500*t,nullptr,nullptr)) {hitCount=-1;return 0;}
            ++used;
            if(best>=threshold)break;
        }
        out=best;hitCount=-1;
        return used;
    }
''' +txt[i:]
(work/'PmTest.h').write_text(txt,'utf8')
