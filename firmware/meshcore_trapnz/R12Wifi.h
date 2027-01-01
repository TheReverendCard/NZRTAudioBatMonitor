// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Included by SiteGateway.cpp inside its private namespace after the TLS helpers.
// Credentials never enter a mesh command.  A controlled restart ends the
// maintenance server BEFORE the candidate network can reach the station.
namespace wifi12 {
struct Pair { char ssid[33], pass[64]; };
struct Trial {
  uint32_t tag, crc;
  Pair pair;
};
// RTC retention is optional.  Loss of this data cancels the change.
#ifdef ARDUINO_ARCH_ESP32
RTC_NOINIT_ATTR static Trial retained;
#else
static Trial retained;
#endif
constexpr uint32_t signature=0x57313201u;
enum Phase { idle, staged, testing, verified, kept, uncertain };
static Phase phase=idle;
static Pair candidate={};
static uint32_t restartAt=0;
static bool otaStarted=false;
static int result=0;

inline void wipe(void *p,size_t n) {
  volatile uint8_t *v=static_cast<volatile uint8_t*>(p);
  while (n--) *v++=0;
}
inline bool printable(const char *s,size_t n) {
  for (size_t i=0;i<n;i++) if (uint8_t(s[i])<32 || uint8_t(s[i])==127) return false;
  return true;
}
inline bool acceptable(const char *s,size_t sn,const char *p,size_t pn) {
  return s && p && sn && sn<sizeof candidate.ssid && pn>=8 && pn<sizeof candidate.pass &&
         printable(s,sn) && printable(p,pn);
}
inline uint32_t checksum(const Pair &p) {
  // Bind the retained trial to the exact active profile including its receiver.
  uint32_t c=linestore::crc(reinterpret_cast<const uint8_t*>(&cfg),sizeof cfg);
  return linestore::crc(reinterpret_cast<const uint8_t*>(&p),sizeof p,c);
}
inline bool permitted() {
  return ready && worker && line::online() && !line::stage.state && !line::pending() &&
         !uploading && !saved && !provisioning && failures==line::recovered &&
         change.phase==ReceiverChange::IDLE;
}
// The AP session accepts either OTA chunks or one Wi-Fi change, never both.
inline bool otaChunk() { // under Guard
  if (phase==staged || phase==testing || !window.active || window.expired(millis())) return false;
  otaStarted=true;
  return true;
}
inline bool submit(const char *s,size_t sn,const char *p,size_t pn) {
  if (!mutex || !acceptable(s,sn,p,pn)) return false;
  Guard lock;
  if (phase==staged || phase==testing || otaStarted || !permitted() ||
      !window.chunk(millis())) return false;
  wipe(&candidate,sizeof candidate);
  memcpy(candidate.ssid,s,sn);
  memcpy(candidate.pass,p,pn);
  phase=staged;
  result=0;
  restartAt=millis()+2000u;  // give the browser time to receive the response
  return true;
}
inline bool poll() { // under Guard
  if (phase!=staged) return false;
  if (int32_t(millis()-restartAt)<0) return true;
  wipe(&retained,sizeof retained);
  if (window.active && !window.expired(millis()) && permitted()) {
    retained.pair=candidate;
    retained.crc=checksum(candidate);
    retained.tag=signature;
  }
  wipe(&candidate,sizeof candidate);
  ESP.restart();
  return true;
}
inline void begin() {
  // Consume once, before starting any network work.  A second restart, a
  // watchdog, an invalid record or an interrupted trial always selects cfg.
  bool software=true;
#ifdef ARDUINO_ARCH_ESP32
  software=esp_reset_reason()==ESP_RST_SW;
#endif
  const bool pending=software && retained.tag==signature &&
      !retained.pair.ssid[32] && !retained.pair.pass[63] &&
      acceptable(retained.pair.ssid,strlen(retained.pair.ssid),
                 retained.pair.pass,strlen(retained.pair.pass)) &&
      retained.crc==checksum(retained.pair);
  if (pending) candidate=retained.pair;
  wipe(&retained,sizeof retained);
  if (!pending) return;
  Guard lock;
  // No provisional server, token or CA. Use the existing check-only path.
  const uint8_t owner[32]={};
  const bool started=!window.active && permitted() &&
                     change.begin(owner,cfg.host,cfg.port,millis(),true);
  if (!started || !change.probe(cfg)) {
    if (started) change.clear();
    wipe(&candidate,sizeof candidate);
    phase=kept;
    return;
  }
  phase=testing;
  bootClockPending=false;
  uploading=true;
  xTaskNotifyGive(worker);
}
inline bool matchesDisk(const Config &desired) {
  return loadItem("cfg",draft)==GOOD && !memcmp(&draft,&desired,sizeof draft);
}
// Keep the 2.5 KiB config comparison off the stack during TLS negotiation.
#if defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
static Phase commitPair() {
  if (!matchesDisk(cfg)) return uncertain;
  if (!strcmp(cfg.ssid,candidate.ssid) && !strcmp(cfg.wifi,candidate.pass)) return verified;
  Config next;
  memcpy(&next,&cfg,sizeof cfg);
  memcpy(next.ssid,candidate.ssid,sizeof next.ssid);
  memcpy(next.wifi,candidate.pass,sizeof next.wifi);
  // One atomic NVS blob, byte-compatible with r11. No change to the receiver,
  // radio identity, trial7, shared queue, policy, registration or OTA passwords.
  Phase outcome=uncertain;
  if (saveItem("cfg",next) && matchesDisk(next)) {
    memcpy(cfg.ssid,next.ssid,sizeof cfg.ssid);
    memcpy(cfg.wifi,next.wifi,sizeof cfg.wifi);
    outcome=verified;
  } else if (matchesDisk(cfg) || (saveItem("cfg",cfg) && matchesDisk(cfg))) {
    outcome=kept;
  }
  wipe(&next,sizeof next);
  return outcome;
}
inline bool run() {
  {
    Guard lock;
    if (phase!=testing) return false;
  }
  char hash[65]={},confirmation[9]={};
  int code=connectSite(candidate.ssid,candidate.pass);
  if (!code) code=proveReceiver(hash,confirmation);
  WiFi.mode(WIFI_OFF);
  Guard lock;
  result=code;
  phase=kept;
  if (code==200 && line::online() && change.phase==ReceiverChange::PROBE &&
      change.checkOnly && !change.expired(millis()) && !line::stage.state &&
      failures==line::recovered) {
    phase=commitPair();
    if (phase!=verified) {
      ++failures;
      result=-108;
    } else {
      lastCheck=200;
    }
  }
  wipe(&draft,sizeof draft);
  wipe(&candidate,sizeof candidate);
  change.clear();
  uploading=false;
  return true;
}
inline void status(char *out,size_t n) { // under Guard
  const char *stateLabel=phase==idle?"idle":phase==staged?"restarting":phase==testing?"testing":
                   phase==verified?"verified":phase==kept?"unchanged":"verify-storage";
  snprintf(out,n,"RX wifi=%s result=%d",stateLabel,result);
}
} // namespace wifi12
