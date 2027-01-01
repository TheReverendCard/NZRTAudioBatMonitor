// SPDX-License-Identifier: GPL-3.0-only
// Included inside line::, after describe(). Called only via the existing
// authenticated non-shared administrator or local serial path, under Guard.
r12::Timing timing={0,0,30};
r12::Link links[MaxStations]={};
r12::Span spans[MaxStations];
bool timingInvalid=false;
bool bootCounted=false;
void loadTiming() {
  r12::Timing disk={};
  const ReadResult result=loadItem("r12time",disk);
  if (result==GOOD && disk.valid()) timing=disk;
  else if (result!=MISSING) timingInvalid=true;
}
void countBoot() {
  if (bootCounted) return;
  bootCounted=true;
  uint32_t value=0, check=0;
  if (loadItem("r12boots",value)==BAD || value==UINT32_MAX) return;
  ++value;
  if (saveItem("r12boots",value) && loadItem("r12boots",check)==GOOD && check==value)
    diag.boots=value;
}
char *splitArg(char *s) {
  if (!s) return nullptr;
  char *next=strchr(s,' ');
  if (next) *next++=0;
  return next;
}
bool options(char *s,char *out,size_t n,const char *pre) {
  if (!strcmp(s,"line priority") || !strncmp(s,"line priority ",14)) {
    if (s[13]) {
      char *a=s+14, *b=splitArg(a), *c=splitArg(b);
      r12::Timing d={}, check={};
      if (!c || !number(a,d.bat) || !number(b,d.sprung) ||
          !number(c,d.routine) || !d.valid()) return true;
      if (timingInvalid || memcmp(&d,&timing,sizeof d)) {
        if (!saveItem("r12time",d) || loadItem("r12time",check)!=GOOD ||
            memcmp(&d,&check,sizeof d)) { timingInvalid=true; return true; }
        timing=d;
        timingInvalid=false;
      }
    }
    snprintf(out,n,"%s priority bat=%lu sprung=%lu routine=%lu seconds%s",pre,
             (unsigned long)timing.bat,(unsigned long)timing.sprung,
             (unsigned long)timing.routine,timingInvalid?" config-error":"");
    return true;
  }
  const bool link=!strncmp(s,"line link ",10);
  const bool span=!strncmp(s,"line span ",10);
  const bool replace=!strncmp(s,"line replace ",13);
  if (!span && !link && !replace) return false;
  char *idx=s+(replace?13:10), *id=splitArg(idx);
  uint32_t i=0;
  Station st={};
  if (!number(idx,i) || i>=pool.registered() || !good(pool.describe(i,st))) return true;
  if (link) {
    if (id) return true;
    const auto &v=links[i];
    if (!v.dbm) snprintf(out,n,"%s %u %s last-hop=unknown",pre,unsigned(i),st.id);
    else snprintf(out,n,"%s %u %s last-hop=%d dBm snr=%.2f dB age=%lu s route=%s",pre,
        unsigned(i),st.id,int(v.dbm),double(v.q4)/4,(unsigned long)(siteUptimeSeconds()-v.heard),
        v.direct?"direct-format":"other");
    return true;
  }
  char *arg=splitArg(id), *last=splitArg(arg);
  if (replace) {
    // A replacement never destroys or reassigns the earlier binding. Pause
    // first, drain, provision the receiver, then enrol the new hardware.
    if (!id || !arg || !last || strcmp(id,st.id) || !st.paused || st.count || held[i] ||
        strlen(last)!=64 || !sensorId(arg) || !strcmp(arg,policy.name)) return true;
    Binding b={last,arg}; Peer peer={};
    if (!configure(&peer,&b,1) || !siteSensorAllowed(peer.key)) return true;
    Station found={};
    const Result got=pool.lookup(peer.key,found);
    if (got==Result::ok) {
      if (!strcmp(found.id,arg) && found.role==st.role && found.index!=i && !found.paused)
        describe(found.index,out,n,pre);
      return true;
    }
    if (got==Result::io) { stopLine(true); return true; }
    if (got==Result::unknown && good(pool.enrol(peer.key,arg,st.role)) &&
        refresh(pool.registered()-1)) describe(pool.registered()-1,out,n,pre);
    return true;
  }
  if (st.role==Role::tank) return true;
  auto &v=spans[i];
  if (id) {
    uint32_t period=0, floor=0;
    if (!last || strcmp(id,st.id) || !number(arg,period) ||
        !number(last,floor) || !v.configure(period,floor)) return true;
  }
  v.expire(millis());
  snprintf(out,n,"%s %u span=%lu floor=%u count=%lu from=%lu to=%lu mv=%u sealed=%u originals=kept",
      pre,unsigned(i),(unsigned long)v.seconds,unsigned(v.floor),(unsigned long)v.run.count,
      (unsigned long)v.run.firstUtc,(unsigned long)v.run.lastUtc,unsigned(v.run.firstMv),
      unsigned(v.run.sealed));
  return true;
}
