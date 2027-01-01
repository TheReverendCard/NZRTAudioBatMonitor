// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
constexpr int SitePeers=256;
unsigned siteBatteryMv();
bool siteSensorAllowed(const uint8_t *key);
bool siteLineActive();
int siteCandidates(uint8_t hash,int *out,int base);
bool siteKey(unsigned index,uint8_t *key);
bool siteRecord(const uint8_t *key,const uint8_t *data,size_t size,bool direct,
                char *response,size_t cap
#ifdef SITE_R12
                ,float rssi=0,float snr=0,uint32_t heardAt=0
#endif
                );
