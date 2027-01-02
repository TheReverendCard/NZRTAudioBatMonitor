// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <Arduino.h>
// All entry points run on the repeater main loop. No ownership of WAV buffers.
namespace BA1 {
void begin();
void observe(uint32_t utc);
void tick(bool quiet);
void status(Print& out);
bool command(const char* line);
bool gateway(const uint8_t* hash);
void copySecret(uint8_t* dest);
void receipt(const uint8_t* data, size_t len);
}
