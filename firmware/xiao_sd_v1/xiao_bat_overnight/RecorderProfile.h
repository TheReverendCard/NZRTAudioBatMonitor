#pragma once
// Hardware and acquisition are independent of the selected event/alert policy.
// These builds target the XIAO ESP32-S3 with the V1 PDM wiring and OPI PSRAM.
namespace Recorder {
enum class Hardware { V1, LocalSD, Network, Microphone };
struct Profile {
  const char *name;
  int clk, data, ws, cs, led, sck, miso, mosi;
  bool sd, wifi, lora, usb, bleCapable;
};
constexpr Profile board(Hardware kind){
  return {kind==Hardware::V1?"V1":kind==Hardware::LocalSD?"SD":kind==Hardware::Network?"NET":"USB",
          D2,D3,D4,43,21,7,8,9,kind==Hardware::V1||kind==Hardware::LocalSD,
          kind==Hardware::V1||kind==Hardware::Network,false,true,true};
}
#ifndef RECORDER_PROFILE
#define RECORDER_PROFILE V1
#endif
constexpr Profile device=board(Hardware::RECORDER_PROFILE);
static_assert(!device.lora,"A fitted radio needs a verified board driver");
struct Completed {
  int16_t *audio;
  uint32_t count, candidates, clippedTotal, clippedBefore;
  uint64_t start, trigger;
  float peak, threshold;
  const char *kind, *reason;
  bool valid;
};
}
