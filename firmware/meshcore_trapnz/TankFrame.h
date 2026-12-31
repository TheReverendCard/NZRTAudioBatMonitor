// SPDX-License-Identifier: GPL-3.0-only
// TM1 wire parser and boot tracking from our TankMeter nRF 0.2 reference.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

namespace tankgw {
struct Report {
  char boot[9];
  uint32_t seq;
  int mv, depth;
  char status[10];
};
inline bool decimal(const char*& p, uint32_t limit, uint32_t& value) {
  value = 0;
  if (*p < '0' || *p > '9' || (*p == '0' && p[1] != ',')) return false;
  while (*p >= '0' && *p <= '9') {
    uint32_t digit = uint32_t(*p++ - '0');
    if (value > (limit - digit) / 10) return false;
    value = value * 10 + digit;
  }
  if (*p != ',') return false;
  ++p;
  return true;
}
// The transport is responsible for authenticating one sender and ensuring
// that the original buffer contains only one complete, NUL-terminated line.
inline bool parse(const char* line, Report& out) {
  if (!line || strncmp(line, "TM1,", 4) || strlen(line) > 56) return false;
  Report r{};
  const char* p = line + 4;
  for (int i = 0; i < 8; ++i) {
    char c = *p++;
    if (!(('0' <= c && c <= '9') || ('A' <= c && c <= 'F'))) return false;
    r.boot[i] = c;
  }
  uint32_t mv = 0, mm = 0;
  if (*p++ != ',' || !decimal(p, UINT32_MAX, r.seq) || !r.seq || !decimal(p, 3000, mv))
    return false;
  r.mv = int(mv);
  if (!strncmp(p, "-1,", 3)) {
    p += 3;
    if (strcmp(p, "low") && strcmp(p, "high") && strcmp(p, "unstable") && strcmp(p, "config"))
      return false;
    r.depth = -1;
  } else {
    if (!decimal(p, 5000, mm) || strcmp(p, "ok") || mv < 420 || mv > 2520) return false;
    r.depth = int(mm);
  }
  memcpy(r.status, p, strlen(p)+1);
  out = r;
  return true;
}
// Keep a few retired boots so a delayed previous report cannot undo a reboot.
struct Sequence {
  char boots[4][9] = {};
  uint32_t last = 0;
  bool accept(const Report& r) {
    if (strcmp(boots[0], r.boot)) {
      for (int i = 1; i < 4; ++i) if (!strcmp(boots[i], r.boot)) return false;
      memmove(boots[1], boots[0], 3 * sizeof boots[0]);
      memcpy(boots[0], r.boot, sizeof r.boot);
      last = 0;
    }
    if (r.seq <= last) return false;
    last = r.seq;
    return true;
  }
};
} // namespace tankgw
