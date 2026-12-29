#pragma once
// Loop-owned. Missing/invalid control leaves last known mode unchanged.
static bool timingNear=true;
static int64_t timingPollAt=0, timingRetryAt=0;
static void timingLoad(){
    if(prefsReady) timingNear=storagePrefs.getBool("upload_near",true);
    Serial.printf("UPLOAD TIMING applied=%s source=boot\n",timingNear?"near-event":"morning");
}
static void serviceTiming(){
    const int64_t now=uptimeMs();
    if(!online() || !token.length() || now<timingPollAt) return;
    timingPollAt=now+60000+bootId%5000;
    NetworkClient client; HTTPClient http;
    http.setConnectTimeout(750); http.setTimeout(1200); http.setReuse(false);
    if(!http.begin(client,"http://"+destination.toString()+":8769/stream-upload-timing")) return;
    http.addHeader("Authorization","Bearer "+token);
    http.addHeader("X-Device",device);
    http.addHeader("X-Upload-Applied",timingNear?"near-event":"morning");
    const int code=http.GET();
    if(code==200 && (http.getSize()==7 || http.getSize()==10)){
        const String mode=http.getString();
        if(mode=="morning" || mode=="near-event"){
            const bool near=mode=="near-event";
            if(near!=timingNear && prefsReady && storagePrefs.putBool("upload_near",near)){
                timingNear=near;
                // Report the newly applied value promptly, even in a short Wi-Fi window.
                timingPollAt=now+2000; requestWifi(now);
                Serial.printf("UPLOAD TIMING applied=%s source=receiver\n",mode.c_str());
            }
        }
    }
    http.end();
}
static void serviceNearPass(){
    if(!uploadWavs || !reportsConfigured || !sdReady || storageLatched || !token.length() || urgentCount)
        return;
    const int64_t now=uptimeMs();
    // Avoid starting an SD read while a new pass or test is being written.
    if(pass15::busy || now<timingRetryAt) return;
    String path;
    xSemaphoreTake(bus,portMAX_DELAY);
    if(!timingNear){
        for(auto& p:pass15::nearPaths)p="";
        pass15::nearCount=pass15::nearHead=0;
    }else if(pass15::nearCount) path=pass15::nearPaths[pass15::nearHead];
    xSemaphoreGive(bus);
    if(!path.length()) return;
    if(!online()){
        if(now>=wifiWindow.retryAt) requestWifi(now);
        return;
    }
    requestWifi(now);
    xSemaphoreTake(bus,portMAX_DELAY);
    const bool sent=marked(path+".sent");
    pass15::nearPaths[pass15::nearHead]="";
    pass15::nearHead=(pass15::nearHead+1)%8;
    --pass15::nearCount;
    xSemaphoreGive(bus);
    if(!sent && !sendPass(path)){
        // Leave the verified SD file for normal morning retry, no tight retries.
        timingRetryAt=uptimeMs()+120000+bootId%30001;
    }
}
