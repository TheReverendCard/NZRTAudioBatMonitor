#include "WildlifeML.cpp"
#include <cassert>
#include <cstring>
#include <cstdio>
SerialT Serial;Store store;FS SPIFFS;uint64_t fakeUs=1000000;
namespace WildlifeDetector {
unsigned passCurrent(){return 17;}bool requestPass(unsigned){return true;}
bool preparePass(unsigned){return true;}bool passApplied(unsigned){return true;}
const char* passName(unsigned){return "evolved";}void passStatus(char*b,size_t n){snprintf(b,n,"NZRT FIRST_PASS version=PASS-2");}
}
int main(){using namespace WildlifeML;
 assert(begin(123)); assert(shadowReady && !shadowEnabled); assert(command("nzrt dual on")); assert(shadowEnabled); wavEnabled=true; inferenceEnabled=false;
 Clip& c=clips[0]; c.test=false;c.rawBench=false;c.n=TOTAL;c.wav=true;c.valid=true;c.run=1;c.seq=123;c.start=0;c.active=false;
 memset(c.pcm,0,TOTAL*2);c.state=READY;tick();
 assert(c.state==OWNED && c.lease.delivery && c.lease.shadow==RTClipLease::Waiting);
 assert(command("nzrt dual off") && shadowEnabled);
 assert(upload(c));c.lease.delivery=false;tick();assert(c.state==OWNED);
 RtWatch::sig().audioPressure=true;assert(shadowOne(c));assert(!c.shadowValid);
 assert(!strcmp(c.shadowReason,"audio_pressure"));tick();assert(c.state==FREE);
 RtWatch::sig().audioPressure=false;
 c.valid=true;c.n=TOTAL;c.state=READY;tick();
 assert(shadowOne(c) && c.shadowValid && c.lease.delivery);
 tick();assert(c.state==OWNED);c.lease.delivery=false;tick();assert(c.state==FREE);
 c.valid=true;c.n=TOTAL;c.state=READY;tick();assert(c.lease.delivery);
 fakeUs+=2001000ULL;assert(shadowOne(c));assert(!c.shadowValid);
 assert(!strcmp(c.shadowReason,"deadline"));tick();assert(c.lease.delivery && c.state==OWNED);
 c.lease.delivery=false;tick();assert(c.state==FREE);
 std::puts("shadow lease, pressure and deadline checks passed");
}
