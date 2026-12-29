// Live-microphone extended recorder. Each queued block owns its file identity.
#pragma once
namespace pass15 {
constexpr unsigned rateFrames=375, blockFrames=128, blockCount=32, limitFrames=5625, maxJobs=4;
struct Message {
    int slot; unsigned count, offset, crc; bool end, good;
    int64_t triggerMs; unsigned pre; bool test;
};
static QueueHandle_t available, work;
static int16_t* blocks[blockCount]{};
static std::atomic<unsigned> busy{0}, errors{0}, savedPasses{0};
static bool initialized;
static bool recording, continuing, test;
static unsigned length, filled, remaining, digest, preFrames;
static int64_t triggered;
static String latestTest;
// Protected by bus. Overflow deliberately falls back to the morning SD scan.
static String nearPaths[8];
static unsigned nearHead=0, nearCount=0;
static std::atomic<bool> longTest{false};
static int slot=-1;
static void header(uint8_t*,uint32_t);
struct Writer {
    File out;
    String part, final;
    bool ok=true;
    unsigned written=0, maxWaitMs=0, maxHoldMs=0;
    void process(const Message& m) {


        unsigned queuedAt=millis();
        xSemaphoreTake(bus,portMAX_DELAY);
        unsigned acquiredAt=millis();
        maxWaitMs=std::max(maxWaitMs,unsigned(acquiredAt-queuedAt));
        if(!m.end) {
            if(m.offset==0) {
                char name[90];
                snprintf(name,sizeof name,"/PASS15/%08lX_%lld_pre%u_%s.wav",(unsigned long)bootId,
                         (long long)m.triggerMs,m.pre*FRAME,m.test?"test":"pass");
                final=name; part=final+".part";
                ok=!storageLatched && (SD.exists("/PASS15") || SD.mkdir("/PASS15"))
                   && !SD.exists(final) && !SD.exists(part);
                if(ok) out=SD.open(part,FILE_WRITE);
                uint8_t h[44]{}; header(h,0);
                ok=ok && out && out.write(h,sizeof h)==sizeof h;
                written=0;
            }
            size_t bytes=m.count*FRAME*2;
            ok=ok && m.offset==written && !storageLatched && out.write((uint8_t*)blocks[m.slot],bytes)==bytes;
            written+=m.count;
            maxHoldMs=std::max(maxHoldMs,unsigned(millis()-acquiredAt));
            xSemaphoreGive(bus);
            xQueueSend(available,&m.slot,portMAX_DELAY);
            return;
        }
        uint8_t h[44]; header(h,written*FRAME*2);
        ok=ok && m.good && !storageLatched && written==m.count && written && out && out.seek(0)
           && out.write(h,sizeof h)==sizeof h;
        if(out){out.flush();out.close();}
        File reader;
        if(ok) reader=SD.open(part);
        uint8_t scratch[4096];
        ok=ok && reader && reader.size()==44+written*FRAME*2
           && reader.read(scratch,44)==44 && !memcmp(h,scratch,44);
        xSemaphoreGive(bus);
        uint32_t crc=0;
        unsigned lastPauseMs=millis();
        for(size_t left=written*FRAME*2;ok && left;) {
            size_t n=std::min(left,sizeof scratch);
            xSemaphoreTake(bus,portMAX_DELAY);
            ok=reader.read(scratch,n)==n;
            xSemaphoreGive(bus);
            if(ok) crc=crc32buf(scratch,n,crc);
            left-=n;
            // Let CPU 0 run its idle task during sustained SD verification.
            if(millis()-lastPauseMs>=20) {
                vTaskDelay(1);
                lastPauseMs=millis();
            }
        }
        xSemaphoreTake(bus,portMAX_DELAY);
        if(reader) reader.close();
        ok=ok && !storageLatched && crc==m.crc && !SD.exists(final) && SD.rename(part,final);
        if(ok && m.test) latestTest=final;
        else if(ok && nearCount<8) nearPaths[(nearHead+nearCount++)%8]=final;
        xSemaphoreGive(bus);

        if(ok) ++savedPasses; else ++errors;
        Serial.printf("FIELDROLL FILE ok=%u samples=%u crc=%08lx file=%s\n",ok,written*FRAME,(unsigned long)crc,final.c_str());
        written=maxWaitMs=maxHoldMs=0; ok=true; --busy;
    }
};
static void writer(void*){
    Writer writerState;
    Message m{};
    for(;;) if(xQueueReceive(work,&m,portMAX_DELAY)==pdTRUE) writerState.process(m);
}
static void init(){
    available=xQueueCreate(blockCount,sizeof(int)); work=xQueueCreate(blockCount+maxJobs,sizeof(Message));
    if(!available || !work) return;
    for(int i=0;i<blockCount;++i){
        blocks[i]=(int16_t*)ps_malloc(blockFrames*FRAME*2);
        if(!blocks[i]) { while(i>0) free(blocks[--i]); return; }
        xQueueSend(available,&i,0);
    }
    if(xTaskCreatePinnedToCore(writer,"pass_writer",8192,nullptr,1,nullptr,0)!=pdPASS) return;

    initialized=true;
}
static void flushBlock(){
    if(!filled)return;
    Message m{slot,filled,length-filled,0,false,true,triggered,preFrames,test};
    // At most blockCount data messages and maxJobs terminal messages can coexist.
    xQueueSend(work,&m,0); filled=0;slot=-1;
}
static void finish(bool good){
    if(!good)continuing=false;
    if(!recording)return;
    flushBlock();
    Message m{-1,length,0,digest,true,good,triggered,preFrames,test};
    xQueueSend(work,&m,0);recording=false;
}
static bool append(const int16_t* pcm){
    if(slot<0 && xQueueReceive(available,&slot,0)!=pdTRUE){finish(false);return false;}
    memcpy(blocks[slot]+filled*FRAME,pcm,FRAME*2);
    digest=crc32buf(pcm,FRAME*2,digest);
    ++length;
    if(++filled==blockFrames)flushBlock();
    return true;
}
static void frame(const int16_t* pcm,bool hit,bool manual){
    if(!initialized || !sdReady || storageLatched){finish(false);return;}
    if(!recording){
        if(pauseRequested || !histCount || (!continuing && !hit && !manual))return;
        if(busy.load()>=maxJobs){++errors;continuing=false;return;}
        ++busy;recording=true;triggered=uptimeMs();length=filled=digest=0;
        preFrames=continuing?0:unsigned(histCount);
        if(!continuing){remaining=(manual && longTest.exchange(false)?3:2)*rateFrames-preFrames+1;test=manual;}
        continuing=false;
        for(unsigned k=0;k+1<preFrames;++k)
            if(!append(history+((histPos+HISTORY-preFrames+k)%HISTORY)*FRAME))return;
    }
    if(!append(pcm))return;
    if(hit)remaining=std::max(remaining,rateFrames+1);
    --remaining;
    if(!remaining || length==limitFrames){continuing=remaining>0;finish(true);}
}
static void command(const char* cmd){
    if(!strcmp(cmd,"fulltest") && initialized && !busy){awakeUntil=uptimeMs()+120000;pauseRequested=false;longTest=true;manualClip=true;}
    if(!strcmp(cmd,"rollstatus"))
        Serial.printf("FIELDROLL ready=%u active=%u saved=%u errors=%u\n",initialized,busy.load(),savedPasses.load(),errors.load());
}
}