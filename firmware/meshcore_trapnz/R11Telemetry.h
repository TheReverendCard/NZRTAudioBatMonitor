// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stdio.h>

namespace r11 {
// Last raw LoRa reception on this gateway, including unrelated traffic.
// No payload, identity, path or location is included in a health report.
struct Sample {
  uint32_t heardAt=0;
  int noise=0, rssi=0, snrQ4=0;
  bool valid=false;
  void heard(uint32_t at, float dbm, float db) {
    // Positive checks also exclude NaNs before conversion. Zero SNR is valid.
    valid=dbm>=-160 && dbm<0 && db>=-32 && db<=31.75f;
    if (!valid) return;
    heardAt=at;
    rssi=int(dbm-0.5f);
    snrQ4=int(db*4+(db<0 ? -0.5f : 0.5f));
  }
  bool append(char *body, size_t size, size_t used, uint32_t up) const {
    if (!used || used>=size || body[used-1]!='}') return false;
    --used;
    int k=snprintf(body+used,size-used,",\"uptime_s\":%lu",(unsigned long)up);
    if (k<0 || size_t(k)>=size-used) return false;
    used+=k;
    if (noise>=-160 && noise<0) {
      k=snprintf(body+used,size-used,",\"noise_dbm\":%d",noise);
      if (k<0 || size_t(k)>=size-used) return false;
      used+=k;
    }
    if (valid && up>=heardAt) {
      k=snprintf(body+used,size-used,",\"rssi_dbm\":%d,\"snr_q4\":%d,\"rx_age_s\":%lu",
                 rssi,snrQ4,(unsigned long)(up-heardAt));
      if (k<0 || size_t(k)>=size-used) return false;
      used+=k;
    }
    if (size-used<2) return false;
    body[used]='}';
    body[used+1]=0;
    return true;
  }
};
} // namespace r11

uint32_t siteUptimeSeconds();
r11::Sample siteRadioSample();
