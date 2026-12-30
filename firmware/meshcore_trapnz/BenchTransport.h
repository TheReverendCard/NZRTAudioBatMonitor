// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Gateway.h"
#include <stddef.h>
#include <string.h>

namespace trapbridge {
// Called only for authenticated read-only plain-text DMs. MeshCore supplies
// four timestamp bytes, one flags byte, text and optional trailing NULs.
inline void receivePlain(const uint8_t *peer, const uint8_t *data, size_t len) {
  if (!data || len<=5) return;
  while (len>5 && !data[len-1]) --len;
  const size_t size=len-5;
  char text[80];
  if (size<4 || size>=sizeof text || memcmp(data+5,"TN1,",4) ||
      memchr(data+5,0,size)) return;
  memcpy(text,data+5,size);
  text[size]=0;
  trapGatewayReceive(peer,text);
}
} // namespace trapbridge
