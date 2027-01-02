// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "BridgeCore.h"

namespace site {
// One observation, no audio or trap state. A sender needs this header and
// BridgeCore.h. Send the encoded text as a private plain MeshCore DM, reusing
// the same sequence on retry. BA1 and TN1 share the sender's sequence counter.
constexpr size_t BatFrameSize=sizeof("BA1,4294967295,2145916799,6000");
inline bool validBatActivity(uint32_t seq, uint32_t utc, uint32_t mv) {
  return seq && utc>=1704067200u && utc<2145916800u &&
         (!mv || (mv>=1000 && mv<=6000));
}
inline bool encodeBatActivity(uint32_t seq, uint32_t utc, uint32_t mv, char *out, size_t n) {
  if (!out || !n) return false;
  out[0]=0;
  if (!validBatActivity(seq,utc,mv)) return false;
  const int len=snprintf(out,n,"BA1,%lu,%lu,%u",static_cast<unsigned long>(seq),
                         static_cast<unsigned long>(utc),unsigned(mv));
  if (len>0 && size_t(len)<n) return true;
  out[0]=0;
  return false;
}

// D5 field receiver only. Keep the r5 Event and Journal layouts intact and
// reserve a kind outside the range accepted by the Trap.NZ formatter.
constexpr uint8_t BatActivity=0x80;
static_assert(BatActivity>trapbridge::VIBRATION,"BatActivity must stay local");

inline bool parseField(const char *s, trapbridge::Event &out) {
  if (!s || strncmp(s,"BA1,",4)) return trapbridge::parse(s,out);
  if (strlen(s)>=BatFrameSize) return false;
  char fields[BatFrameSize-4];
  strcpy(fields,s+4);
  char *utc=strchr(fields,',');
  if (!utc) return false;
  *utc++=0;
  char *mv=strchr(utc,',');
  if (!mv) return false;
  *mv++=0;
  trapbridge::Event e={};
  uint32_t voltage;
  if (!trapbridge::number(fields,e.seq) || !trapbridge::number(utc,e.utc) ||
      !trapbridge::number(mv,voltage) || !validBatActivity(e.seq,e.utc,voltage)) return false;
  e.kind=BatActivity;
  e.mv=uint16_t(voltage);
  out=e;
  return true;
}

inline bool fieldPayload(const trapbridge::Event &e, const char *id, char *out, size_t n) {
  if (!out || !n) return false;
  if (e.kind!=BatActivity) return trapbridge::payload(e,id,out,n);
  if (!trapbridge::sensorId(id) || e.state || e.bait ||
      !validBatActivity(e.seq,e.utc,e.mv)) return false;
  time_t t=e.utc;
  struct tm tm={};
#ifdef _WIN32
  if (gmtime_s(&tm,&t)) return false;
#else
  if (!gmtime_r(&t,&tm)) return false;
#endif
  char date[24], volts[38]="";
  if (!strftime(date,sizeof date,"%Y-%m-%dT%H:%M:%SZ",&tm)) return false;
  if (e.mv) snprintf(volts,sizeof volts,",\"battery_voltage\":%u.%03u",unsigned(e.mv/1000),unsigned(e.mv%1000));
  const int written=snprintf(out,n,"{\"sensor_id\":\"%s\",\"date\":\"%s\",\"event\":\"BatActivity\","
    "\"network\":\"MeshCore\",\"sequence\":%lu%s}",id,date,static_cast<unsigned long>(e.seq),volts);
  return written>0 && size_t(written)<n;
}

// Called only from the verified, non-shared, read-only DM branch in MyMesh.
void receiveFieldPlain(const uint8_t *peer, const uint8_t *data, size_t len);
} // namespace site
