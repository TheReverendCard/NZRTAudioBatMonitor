#pragma once
#include <cstdint>
// Deterministic host stand-in for the ESP-IDF integrity check.
uint32_t esp_crc32_le(uint32_t seed,const uint8_t* p,uint32_t n) {
  for (uint32_t i=0;i<n;++i) seed=(seed*33u)^p[i];
  return seed;
}
