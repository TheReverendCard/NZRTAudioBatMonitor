// Host-only integration checks. Arduino, time, HTTP and radio are test doubles.
#include "WildlifeML.cpp"
#include <cassert>
#include <cstdio>
#include <fstream>
SerialT Serial;Store store;FS SPIFFS;uint64_t fakeUs=1000000;
namespace WildlifeDetector {
unsigned passCurrent(){return 17;}bool requestPass(unsigned){return true;}
bool preparePass(unsigned){return true;}bool passApplied(unsigned){return true;}
const char* passName(unsigned){return "evolved";}void passStatus(char*b,size_t n){snprintf(b,n,"NZRT FIRST_PASS version=PASS-2");}
}
using namespace WildlifeML;
static uint32_t seq=0;
void samples(size_t n) { for(size_t j=0;j<n;++j)pcm(0.f); }
Clip& clip(uint32_t at=12000) {
 if(!ringN) samples(PRE);
 trigger(7,++seq,at);
 assert(!strcmp(clipRequest(),"armed"));
 samples(TOTAL-PRE);flushPcm();tick();
 for(auto& c:clips) if(c.state==OWNED && c.seq==seq)return c;
 assert(false);return clips[0];
}
void result(Clip& c,float pulse,int peak,bool good=true,bool onset=false) {
 assert(c.lease.claimShadow());
 c.shadowValid=good;c.shadowPulse=pulse;c.shadowPeak=peak;c.shadowOnsets=onset;
 c.shadowReason=good?"complete":"invalid";
 c.lease.shadow=RTClipLease::Done;
 tick();
}
void advance(uint32_t ms){fakeUs+=uint64_t(ms)*1000;}
void deliver() {connected();tick();advance(255);}
void newSpan(){gap();samples(PRE);}
int main(int argc,char**argv){
 assert(begin(123));assert(shadowReady && policy==tiers::Selective);
 wavEnabled=true;inferenceEnabled=true;nextControl=millis()+600000;
 // Full classifier boundary, fallback, and strict nesting of notification.
 for(int p=-1000;p<4000;++p) {
   auto d=tiers::decide(true,1.f,p);
   assert(d.upload==(p>=600) && d.alert==(p>=1404) && (!d.alert || d.upload));
 }
 assert(tiers::decide(true,tiers::pulseUpload,599).upload);
 assert(tiers::decide(true,35,-900).upload);
 assert(!tiers::decide(true,35,-901).upload);
 assert(!tiers::decide(true,34.99f,-100).upload);
 assert(tiers::decide(true,39.54f,-757).upload);
 assert(tiers::decide(true,34,-901,tiers::Broad).upload);
 assert(!tiers::decide(true,34,-901,tiers::Selective).upload);
 assert(tiers::decide(true,1.f,600).upload);
 assert(!tiers::decide(true,std::nextafter(tiers::pulseUpload,0.f),599).upload);
 assert(!tiers::decide(true,NAN,2000).alert && tiers::decide(true,NAN,-2).upload);
 assert(tiers::decide(false,0.f,599).upload && !tiers::decide(false,80.f,2000).alert);
 assert(!tiers::decide(true,45.f,INT32_MIN).known);
 tiers::Sequence chain;
 auto a=chain.accept(1,0,TOTAL,0),b=chain.accept(1,TOTAL-1,TOTAL,2000);
 assert(a.group==b.group);
 auto adj=chain.accept(1,2*TOTAL-1,TOTAL,4000);
 assert(adj.group!=a.group);
 auto other=chain.accept(2,2*TOTAL,TOTAL,5000);
 assert(other.group!=adj.group);chain.gap();
 assert(chain.accept(2,2*TOTAL+1,TOTAL,5001).group!=other.group);
 assert(tiers::nextId(UINT32_MAX)==1);
 // Real capture path, weak scores wait for both workers. Polling cannot leak a POST.
 auto& low=clip();assert(low.hold && low.lease.delivery && !wantsNetwork());
 connected();assert(low.attempts==0);
 assert(command("nzrt tiers legacy") && policy==tiers::Selective);
 result(low,12.f,599,true,true);
 assert(idle() && counts.filtered==1 && BA1::observed().n==0);
 auto& weak=clip(13750);result(weak,64.38758f,735);
 assert(wantsNetwork() && weak.lease.delivery && !weak.hold && !BA1::observed().n);
 httpWrongHash()=true;deliver();assert(weak.attempts==1 && weak.lease.delivery);
 httpWrongHash()=false;
 // A weak leading clip followed by two hits, with scores arriving out of order.
 auto& one=clip(15500);auto& two=clip(17250);
 result(two,54,1730);assert(two.hold && !BA1::observed().n);
 result(one,9,1404);
 assert(BA1::observed().n==1 && BA1::observed().last==WildlifeTime::epochForUptime(11750));
 assert(counts.hits==2 && counts.groups==1 && !one.hold && !two.hold);
 deliver();deliver();assert(weak.lease.delivery);
 advance(5000);deliver();assert(idle() && weak.attempts==2 && BA1::observed().n==1);
 newSpan();auto& after=clip(22000);result(after,64,1500);deliver();
 assert(BA1::observed().n==2 && !BA1::observed().quiet);
 advance(7600);RtWatch::sig().dspBacklog=2;tick();assert(!BA1::observed().quiet);
 RtWatch::sig().dspBacklog=0;tick();assert(BA1::observed().quiet);
 // Audio pressure, bad scores and unavailable scorers fail open for valid audio.
 auto& pressure=clip();RtWatch::sig().audioPressure=true;
 assert(shadowOne(pressure) && !pressure.shadowValid);tick();
 assert(pressure.lease.delivery && !pressure.hold);RtWatch::sig().audioPressure=false;deliver();
 auto& bad=clip();result(bad,NAN,4000);assert(bad.lease.delivery && !bad.hold);
 deliver();assert(BA1::observed().n==2);
 // Even a late negative cannot retract audio in flight, or an acknowledged WAV.
 auto& slow=clip();assert(slow.lease.claimShadow());
 advance(2000);tick();assert(slow.fallback && !slow.hold && wantsNetwork());
 deliver();assert(!slow.lease.delivery && slow.state==OWNED);
 slow.shadowValid=true;slow.shadowPeak=10;slow.shadowPulse=0;
 slow.lease.shadow=RTClipLease::Done;tick();assert(idle() && counts.filtered==1);
 // Incomplete recordings and test traffic never trigger a storage message.
 newSpan();trigger(7,++seq,30000);samples(1024);gap();tick();assert(idle());
 benchRaw=true;auto& benchClip=clip();assert(!benchClip.span.order && !benchClip.hold);
 deliver();benchRaw=false;assert(idle() && BA1::observed().n==2);
 assert(command("nzrt tiers shadow") && policy==tiers::Shadow);
 auto& sh=clip();assert(!sh.hold);deliver();assert(sh.state==OWNED);
 result(sh,60,2000);assert(BA1::observed().n==2 && idle());
 const auto previous=counts.wouldFilter;
 auto& negative=clip();deliver();assert(negative.state==OWNED);
 result(negative,0,-1000);
 assert(counts.wouldFilter==previous+1 && counts.filtered==1 && idle());
 assert(command("nzrt tiers legacy") && policy==tiers::Legacy);
 auto& leg=clip();assert(!leg.hold && leg.lease.score==RTClipLease::Waiting);
 deliver();assert(leg.state==OWNED);assert(scoreOne(leg));tick();assert(idle());
 assert(command("nzrt tiers broad") && policy==tiers::Broad);
 auto& br=clip();assert(br.hold);result(br,34,-901);assert(br.lease.delivery);deliver();
 assert(command("nzrt tiers selective") && policy==tiers::Selective);
 // Missing model resources preserve legacy upload and prevent alerts.
 shadowReady=false;inferenceEnabled=false;
 auto& none=clip();assert(!none.hold && none.lease.delivery);deliver();assert(idle());
 shadowReady=true;
 // Actual two-second inference must execute. Silence has a low neural peak.
 newSpan();auto& silence=clip();assert(shadowOne(silence) && silence.shadowValid);
 tick();assert(idle() && counts.filtered==2 && BA1::observed().n==2);
 assert(command("nzrt tiers status"));
 std::puts("PASS  capture, score boundaries, grouping, retry, gate, pressure, leases, timeout, tests and mode controls");
 if(argc>1){
   std::ifstream in(argv[1],std::ios::binary);
   assert(in.good());
   // Fixtures contain independently verified complete 192 kHz PCM16 originals.
   unsigned tested=0;
   while(in.peek()!=EOF){
     newSpan();auto& real=clip();int32_t expected[3];
     in.read((char*)expected,sizeof expected);in.read((char*)real.pcm,TOTAL*2);assert(in.good());
     auto before=BA1::observed().n;
     assert(shadowOne(real) && real.shadowValid);tick();
     assert(real.shadowPeak==expected[0]);
     assert(int(real.lease.delivery)==expected[1] && int(BA1::observed().n-before)==expected[2]);
     if(real.lease.delivery)deliver();
     assert(idle()); ++tested;
   }
   std::printf("PASS  %u recorded PCM classification and upload/notification decisions\n",tested);
 }
}
