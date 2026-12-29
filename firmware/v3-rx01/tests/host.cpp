#define V3_MOCK
#include <atomic>
#include <cassert>
#include <cstdio>
#include <vector>
#include <deque>
#include "../V3MeshRX/src/ed25519/ed_25519.h"
using esp_event_base_t=int;
enum {ARDUINO_USB_STOPPED_EVENT,ARDUINO_USB_SUSPEND_EVENT};
struct {operator bool(){return true;} template<typename T>void onEvent(T){}}USB;
struct USBCDC {
    USBCDC(int){}
    bool live=false;
    operator bool(){return live;}
    std::deque<int> input;
    std::vector<unsigned char> bytes;
    void enableReboot(bool){} void setTxTimeoutMs(int){} void begin(int){}
    int available(){return int(input.size());}
    int read(){int b=input.front();input.pop_front();return b;}
    int availableForWrite(){return 11;}
    size_t write(unsigned char*p,size_t n){bytes.insert(bytes.end(),p,p+n);return n;}
};
struct {template<class... T>void printf(T...){}}Serial;
void esp_fill_random(void*p,size_t n){memset(p,42,n);}
int64_t t=1,awakeUntil=0,radioRetry=0,rxChecked=0;
int64_t uptimeMs(){return t;}
struct {int64_t at(int64_t){return 0;}}anchor;
enum class Rx {cold,absent,listening,mesh};
Rx rx=Rx::listening;
bool haveIrq=false,busy=false,locked=false;
int irqLock,bus;
void radioIrq(){}
void portENTER_CRITICAL(int*){} void portEXIT_CRITICAL(int*){}
enum {pdTRUE=1,RADIOLIB_ERR_NONE=0,RADIOLIB_ERR_PACKET_TOO_LONG=-1,RETRY_MS=100};
bool xSemaphoreTake(int,int){return locked=!busy;}
void xSemaphoreGive(int){assert(locked);locked=false;}
struct {
    bool nz=false,fail=false;
    int standby(){assert(locked);return 0;}
    int beginClock(bool m=false){assert(locked);nz=m;return fail?-2:0;}
    void setDio1Action(void(*)()){}
    int startReceive(){assert(locked);return 0;}
    int getPacketLength(){return 102;}
    int readData(unsigned char*p,size_t n){assert(locked);memset(p,0,n);p[0]=17;return 0;}
    int getRSSI(){return -90;}
    float getSNR(){return -1.5f;}
}clockRadio;
#include "../V3MeshRX/mesh_rx.h"
int main(){
    using namespace meshbench;
    begin();assert(!service(t));
    companion.live=true;assert(!service(t));
    companion.input={'<',2,0,22,10};busy=true;
    assert(service(t)&&!acquired);busy=false;
    for(int i=0;i<10;i++)service(++t);
    auto& b=companion.bytes;
    assert(b.size()==85&&b[0]=='>'&&b[3]==13&&clockRadio.nz&&rx==Rx::mesh);
    b.clear();companion.input={'<',8,0,1,0,0,0,0,0,0,0};
    for(int i=0;i<10;i++)service(++t);
    assert(b[3]==5&&haveId&&b[59]==7);
    b.clear();haveIrq=true;
    for(int i=0;i<12;i++)service(++t);
    assert(stats.adverts==1&&b.size()==108&&b[3]==136&&b[4]==250&&b[5]==166);
    b.clear();companion.input={'<',1,0,2};service(++t);assert(b[3]==1);
    companion.live=false;service(++t);assert(!clockRadio.nz&&restores==1);
    command("mesh on");service(t);assert(acquired);
    t+=300000;service(t);assert(!acquired&&restores==2);
    command("mesh on");service(t);disconnect(nullptr,0,ARDUINO_USB_SUSPEND_EVENT,nullptr);
    service(t);assert(restores==3);
    command("mesh on");service(t);command("mesh off");service(t);assert(restores==4);
    clockRadio.fail=true;command("mesh on");service(t);service(t);
    assert(rx==Rx::absent&&!acquired&&radioRetry>t);
    unsigned char bad[]={17,255,0};
    assert(!View{}.parse(bad,3));
    Reader parser;
    for(int c:{60,255,255,60,1,0,1})assert(!parser.put(c,0));
    for(int c:{60,1,0})assert(!parser.put(c,2000));
    assert(parser.put(1,2000));
    puts("PASS RX01");
}
