// SPDX-License-Identifier: GPL-3.0-only
// Included after connectSite() and request() in SiteGateway.cpp.
namespace line {
uint32_t lastPoll=0;
void schedule(bool urgent, bool first) {
  uint32_t now=millis(), wait=batchDelay(battery.state,urgent);
  // Never let new arrivals push an existing deadline back.
  if (first || int32_t((now+wait)-nextBatch)<0) nextBatch=now+wait;
}
void sense(uint32_t now) {
  if (!due(now,nextSample)) return;
  mv=siteBatteryMv();
  if (battery.sample(policy,mv)) {
    nextHealth=now;
    if (battery.state==P_NORMAL) nextBatch=now;
  }
  nextSample=now+60000u;
}
bool nextGauge(uint32_t now) {
  for (unsigned k=0;k<pool.registered();++k) {
    unsigned i=tankCursor; tankCursor=(tankCursor+1)%pool.registered();
    if (!tanks[i] || !tanks[i]->fresh(now) || held[i] || !cooldown[i].open(now)) continue;
    Station st={};
    if (!good(pool.describe(i,st))) return false;
    work.kind=JOB_GAUGE;
    work.delivery.station=uint16_t(i);
    strcpy(work.delivery.id,st.id);
    work.gauge=tanks[i]->value; work.arrival=tanks[i]->arrived;
    return true;
  }
  return false;
}
bool nextJob(uint32_t now,bool inBatch) {
  if (!online() || !network.open(now)) return false;
  work.kind=JOB_NONE;
  if (*policy.name && due(now,nextHealth)) { work.kind=JOB_HEALTH; return true; }
  if (inBatch && battery.state==P_CRITICAL) return false;
  if (!inBatch && !due(now,nextBatch)) {
    // A low battery can defer alarms by five minutes but a gauge expires in two.
    return battery.state==P_LOW && nextGauge(now);
  }
  if (gaugesFirst && nextGauge(now)) { gaugesFirst=false; return true; }
  Result result=pool.poll(work.delivery,[now](unsigned i){
    return !held[i] && cooldown[i].open(now);
  });
  if (result==Result::io) return stopLine(true);
  if (result==Result::ok) { gaugesFirst=true; work.kind=JOB_NOTICE; return true; }
  return !gaugesFirst && nextGauge(now);
}
bool prepareJob(char *body,size_t n) {
  if (!online()) return false;
  const auto &d=work.delivery;
  uint32_t now=millis(), utc=uint32_t(time(nullptr));
  if (work.kind==JOB_HEALTH) {
    if (utc<1796083200u || utc>=2145916800u || !*policy.name) return false;
    work.stamp=utc;
    int k=snprintf(body,n,"{\"event\":\"GatewayHealth\",\"network\":\"MeshCore\","
      "\"sensor_id\":\"%s\",\"sequence\":%lu,\"interval\":%lu,\"mv\":%u,"
      "\"queued\":%u,\"capacity\":%u,\"io\":%u,\"blocked\":%u,\"power\":\"%s\"}",
      policy.name,(unsigned long)utc,(unsigned long)policy.interval,mv,pool.queued(),
      Events,failures,blocked(),label(battery.state));
#ifdef SITE_R11
    const uint32_t up=siteUptimeSeconds();
    extendedReport=up>=basicUntil;
    if (extendedReport) return k>0 && radioSnapshot.append(body,n,size_t(k),up);
#endif
    return k>0 && size_t(k)<n;
  }
  if (work.kind==JOB_GAUGE) {
    Tank &t=*tanks[d.station];
    return t.matches(work.gauge) && t.prepare(d.id,now,utc,body,n);
  }
  return work.kind==JOB_NOTICE && fieldPayload(d.event,d.id,body,n);
}
void finishJob(int code,const char *reply,size_t n) {
  const unsigned i=work.delivery.station;
  const uint32_t now=millis();
  if (!online()) return; // an intake fault may have arrived during HTTPS
  bool ack=false;
  if (work.kind==JOB_HEALTH) {
    ack=receipt(policy.name,nullptr,work.stamp,code,reply,n);
#ifdef SITE_R11
    // A strict r10 receiver rejects extra fields with HTTP 400. Keep the
    // normal five-minute failed-health retry and probe extended format later.
    // Never downgrade authentication or reinterpret a failure as a receipt.
    if (extendedReport && code==400) basicUntil=siteUptimeSeconds()+21600u;
#endif
    nextHealth=now+(ack ? policy.interval*1000u : 300000u);
  } else if (work.kind==JOB_GAUGE) {
    Tank &t=*tanks[i];
    ack=receipt(work.delivery.id,work.gauge.boot,work.gauge.seq,code,reply,n);
    if (ack && t.matches(work.gauge)) t.pending=false;
  } else if (receipt(work.delivery.id,nullptr,work.delivery.event.seq,code,reply,n)) {
    // An absent or mismatched receipt must never initiate a storage read.
    // confirm still compares the complete persisted head under Guard.
    ack=good(pool.confirm(work.delivery,code,reply,n),code,work.delivery.event.seq);
    if (fault) cooldown[i].reset();  // restart normal backoff after a valid receipt
  }
  bool outage=code<0 || code==429 || code>=500;
  if (outage) network.fail(now);
  else network.reset();
  if (work.kind!=JOB_HEALTH) {
    if (ack) { ++delivered; cooldown[i].reset(); }
    else if ((code==400 || code==403 || code==409 || code==422) && work.kind==JOB_NOTICE)
      setHeld(i,true); // preserve the head for explicit review and retry
    else cooldown[i].fail(now);
  }
  lastResult=!ack && (code==200 || code==201) ? -105 : code;
}
void runBatch() {
  int code=connectSite();
  uint32_t start=millis();
  for (unsigned k=0;k<8;++k) {
    char body[384],reply[88]={};
    size_t len=0;
    if (!code) {
      {
        Guard guard;
        if (!prepareJob(body,sizeof body)) break;
      }
      code=request(false,body,reply,len,sizeof reply);
    }
    Guard guard;
    finishJob(code,reply,len);
    if (k==7 || millis()-start>=12000u || !nextJob(millis(),true)) break;
    code=0;
  }
  WiFi.mode(WIFI_OFF);
  Guard guard;
  uploading=false;
  nextBatch=millis()+(battery.state==P_CRITICAL?900000u:battery.state==P_LOW?300000u:1000u);
}
void poll() {
  uint32_t now=millis();
  if (!online() || now-lastPoll<250u) return;
  lastPoll=now;
#ifdef SITE_R11
  // Called under Guard from sitePoll. The HTTPS worker uses only this copy.
  radioSnapshot=siteRadioSample();
#endif
  sense(now);
  if (nextJob(now,false)) {
    uploading=true;
    xTaskNotifyGive(worker);
  }
}
} // namespace line
