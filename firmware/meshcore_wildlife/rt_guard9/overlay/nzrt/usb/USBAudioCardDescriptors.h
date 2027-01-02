// Copyright 2015-2026 Espressif Systems (Shanghai) PTE LTD
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// V2 adaptation of V3 TUD_AUDIO10_MICROPHONE_DESCRIPTOR.  Expand only the
// mono UAC1 descriptors because TinyUSB 0.16 in Arduino 2 only defines UAC2.
#pragma once
#include <stdint.h>
#include <string.h>

namespace V2UsbMic {
namespace descriptor {
constexpr unsigned bytes = 99;
constexpr unsigned iadBytes = 8;
constexpr unsigned epOffset = bytes - 16;
constexpr unsigned nominal = 192;
constexpr unsigned maxPacket = 2 * (nominal + 1);
constexpr unsigned frequency = nominal * 1000;

inline void make(uint8_t *dst, uint8_t control, uint8_t name, uint8_t input) {
    const uint8_t stream = control + 1;
    const uint8_t d[] = {
        8, 11, control, 2, 1, 0, 0, name,             // audio IAD
        9, 4, control, 0, 0, 1, 1, 0, name,           // AudioControl
        9, 0x24, 1, 0x00, 0x01, 30, 0, 1, stream,    // UAC 1.00
        12, 0x24, 2, 0x11, 1, 2, 0, 1, 0, 0, 0, 0,   // microphone
        9, 0x24, 3, 0x13, 1, 1, 0, 0x11, 0,          // USB streaming terminal
        9, 4, stream, 0, 0, 1, 2, 0, name,            // idle
        9, 4, stream, 1, 1, 1, 2, 0, name,            // capture
        7, 0x24, 1, 0x13, 1, 1, 0,                   // PCM
        11, 0x24, 2, 1, 1, 2, 16, 1,                  // Type I, mono S16 LE
        uint8_t(frequency&255), uint8_t((frequency>>8)&255), uint8_t(frequency>>16),
        9, 5, input, 5, uint8_t(maxPacket&255), uint8_t(maxPacket>>8), 1, 0, 0,
        7, 0x25, 1, 1, 2, 1, 0                        // frequency control, 1 ms lock
    };
    static_assert(sizeof d == bytes, "UAC1 configuration length mismatch");
    memcpy(dst, d, sizeof d);
}
}
}
