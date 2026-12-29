#pragma once
// Only final field/test segment names qualify. Older boot folders retain their clock anchors.
static File passDirectory;
static String passPending;
static bool passScanDone=false, passBulk=false, passRetryNeeded=false;
static int64_t passRetryAt=0;
static unsigned passSeen=0;
static bool passName(const String& name){
    char boot[9], kind[8], extra;
    long long up; unsigned pre;
    if(sscanf(name.c_str(),"%8[0-9A-F]_%lld_pre%u_%7[a-z].wav%c",boot,&up,&pre,kind,&extra)!=4 ||
       strlen(boot)!=8 || up<0 || pre>HISTORY*FRAME || pre%FRAME ||
       (strcmp(kind,"pass") && strcmp(kind,"test")))return false;
    char canonical[80];
    snprintf(canonical,sizeof canonical,"%s_%lld_pre%u_%s.wav",boot,up,pre,kind);
    return name==canonical;
}
class PassStream : public Stream {
    File& file;
    size_t left;
public:
    PassStream(File& f,size_t n):file(f),left(n){}
    int available() override {return left?int(left):-1;}
    int peek() override {return -1;}
    int read() override {uint8_t b;return readBytes(&b,1)==1?b:-1;}
    size_t write(uint8_t) override {return 0;}
    size_t readBytes(uint8_t* dst,size_t requested) override {
        size_t n=std::min(left,requested);
        xSemaphoreTake(bus,portMAX_DELAY);
        size_t got=file.read(dst,n);
        xSemaphoreGive(bus);
        left=got==n?left-got:0;
        return got;
    }
};
static bool sendPass(const String& path){
    String name=path.substring(path.lastIndexOf('/')+1);
    long long up=strtoll(name.c_str()+9,nullptr,10);
    xSemaphoreTake(bus,portMAX_DELAY);
    File f=SD.open(path);
    size_t bytes=f?f.size():0;
    auto clock=sessionClock(String("/STREAM03/")+name.substring(0,8),up);
    xSemaphoreGive(bus);
    bool ok=bytes>44 && bytes<=44+5625*FRAME*2 && (bytes-44)%(FRAME*2)==0;
    static uint8_t buffer[4096];
    uint32_t crc=0;
    PassStream input(f,bytes);
    for(size_t left=bytes;ok && left;){
        size_t n=std::min(left,sizeof buffer);
        ok=input.readBytes(buffer,n)==n;
        if(ok)crc=crc32buf(buffer,n,crc);
        left-=n;
        if((left/4096)%32==0)delay(1);
    }
    xSemaphoreTake(bus,portMAX_DELAY);
    ok=ok && f.seek(0);
    xSemaphoreGive(bus);
    char hex[9];snprintf(hex,sizeof hex,"%08lx",(unsigned long)crc);
    if(ok){
        NetworkClient client;
        HTTPClient http;
        http.setConnectTimeout(1500);http.setTimeout(15000);http.setReuse(false);
        ok=http.begin(client,"http://"+destination.toString()+":8769/stream-pass");
        if(ok){
            http.addHeader("Authorization","Bearer "+token);
            http.addHeader("X-Device",device);
            http.addHeader("X-Segment",name);
            http.addHeader("X-WAV-CRC32",hex);
            http.addHeader("X-Segment-UTC-Ms",String((long long)clock.at(up)));
            http.addHeader("X-Clock",streamclock::name(clock.source));
            PassStream body(f,bytes);
            String ack="OK "+device+" "+name+" "+String((unsigned)bytes)+" "+hex;
            ok=http.sendRequest("POST",&body,bytes)==200 && http.getSize()==int(ack.length()) && http.getString()==ack;
            http.end();
        }
    }
    xSemaphoreTake(bus,portMAX_DELAY);
    if(f)f.close();
    if(ok)ok=mark(path+".sent");
    xSemaphoreGive(bus);
    Serial.printf("PASSUPLOAD ok=%u bytes=%u crc=%s file=%s\n",ok,unsigned(bytes),hex,name.c_str());
    return ok;
}
static void servicePassDelivery(bool bulk){
    unsigned count=pass15::savedPasses.load();
    if(passBulk!=bulk || count!=passSeen){
        passBulk=bulk;passSeen=count;passScanDone=false;
        xSemaphoreTake(bus,portMAX_DELAY);if(passDirectory)passDirectory.close();xSemaphoreGive(bus);
    }
    if(!bulk || !sdReady || storageLatched || !reportsConfigured || !token.length() || urgentCount)return;
    int64_t now=uptimeMs();
    if(passScanDone && passRetryNeeded && now>=passRetryAt){passRetryNeeded=false;passScanDone=false;}
    if(passScanDone)return;
    if(!passPending.length()){
        xSemaphoreTake(bus,portMAX_DELAY);
        if(pass15::latestTest.length()){
            if(!marked(pass15::latestTest+".sent"))passPending=pass15::latestTest;
            pass15::latestTest="";
        }
        if(passPending.length()){xSemaphoreGive(bus);return;}
        if(!passDirectory && SD.exists("/PASS15"))passDirectory=SD.open("/PASS15");
        File entry=passDirectory?passDirectory.openNextFile():File();
        if(!entry){
            if(passDirectory)passDirectory.close();
            passScanDone=true;
        }else{
            String path=entry.path();entry.close();
            if(passName(path.substring(path.lastIndexOf('/')+1)) && !marked(path+".sent"))passPending=path;
        }
        xSemaphoreGive(bus);
    }
    if(!passPending.length())return;
    if(!online()){if(now>=wifiWindow.retryAt)requestWifi(now);return;}
    requestWifi(now);
    if(!sendPass(passPending)){passRetryNeeded=true;passRetryAt=uptimeMs()+300000;}
    passPending="";
}
