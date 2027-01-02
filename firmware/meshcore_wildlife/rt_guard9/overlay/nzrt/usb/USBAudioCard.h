// SPDX-License-Identifier: MIT
// V2 fixed-rate USB microphone on Arduino ESP32 2.0.17.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace V2UsbMic {
constexpr uint32_t rate = 192000;
bool begin();   // Descriptor is registered before app_main starts CDC and USB.
bool active();  // Streaming alternate setting selected and USB bus running.
bool muted();   // No UAC1 microphone mute control is advertised on V3 or V2.
// Called only by the PCM producer. Never waits for the USB task or the host.
// Returns input samples copied. Closed streams consume no resources.
size_t feed(const int16_t *pcm, size_t count);
uint32_t sent();      // Completed USB bytes, including silence while priming.
uint32_t dropped();   // Input samples rejected while streaming due to full queue.
uint32_t underruns(); // Packets short of PCM after priming.
uint32_t errors();    // Endpoint and transfer failures.
}
