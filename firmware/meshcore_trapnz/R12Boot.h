// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Include once, at file scope in SiteGateway.cpp.  This replaces the weak
// Arduino-ESP32 2.0.17 hook, before setup() and before the Arduino loop task.
#include <stdint.h>
#ifdef ARDUINO_ARCH_ESP32
#include <atomic>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE || !CONFIG_APP_ROLLBACK_ENABLE
#error R12 needs the ESP32-S3 SDK with OTA rollback enabled
#endif
#endif

namespace r12boot {
enum class Image { unknown, valid, trial };

// The same checks run on the host and the target.  Only the Arduino loop
// advances the gate after setup.  A network outage never fails a local boot.
class Gate {
  enum class Phase { unknown, valid, trial, passed, norollback, failed };
  Phase phase = Phase::unknown;
  bool fallback = false;
  uint32_t started = 0, first = 0, last = 0;
  unsigned samples = 0;

  template<class Port> bool reject(Port &port) {
    phase = Phase::failed;
    // Never invalidate the only usable slot, or an already confirmed image.
    // A reset of a still pending image also triggers bootloader rollback.
    if (fallback && port.image() == Image::trial && port.canReturn()) {
      port.invalidateAndRestart();
    }
    // If rollback was impossible, leave the administration path available.
    port.disarm();
    return false;
  }

public:
  static constexpr uint32_t DeadlineMs = 75000;
  static constexpr uint32_t WatchdogMs = 90000;
  static constexpr uint32_t StableMs = 3000;

  bool pending() const { return phase == Phase::trial; }
  const char *status() const {
    switch (phase) {
      case Phase::valid: return "valid";
      case Phase::trial: return "trial";
      case Phase::passed: return "passed";
      case Phase::norollback: return "norollback";
      case Phase::failed: return "failed";
      default: return "unverified";
    }
  }
  template<class Port> void begin(Port &port) {
    const Image state = port.image();
    if (state == Image::valid) phase = Phase::valid;
    if (state != Image::trial) return;
    phase = Phase::trial;
    started = port.now();
    fallback = port.canReturn();
    if (fallback && !port.arm(WatchdogMs)) reject(port);
  }
  template<class Port> bool poll(Port &port, bool localOK, bool workerSeen) {
    if (!pending()) return true;
    const uint32_t now = port.now();
    if (!localOK || now - started >= DeadlineMs) return reject(port);
    if (!workerSeen) return false;
    // One stuck pass followed by a late return must not count as progress.
    if (!samples || now - last > 1000) {
      first = now;
      samples = 0;
    }
    last = now;
    if (samples < 8) ++samples;
    if (samples < 8 || now - first < StableMs) return false;
    if (port.image() != Image::trial || !port.confirm() ||
        port.image() != Image::valid) return reject(port);
    port.disarm();
    // With no previous image, confirm only after the same local checks so a
    // later reset cannot strand this board without a bootable application.
    phase = fallback ? Phase::passed : Phase::norollback;
    return true;
  }
};

#ifdef ARDUINO_ARCH_ESP32
class Device {
  esp_timer_handle_t timer = nullptr;
  // Runs in the ESP timer task, independently of Arduino setup()/loop().
  // A reset before confirmation lets the bootloader abandon the trial.
  static void timeout(void *) { esp_restart(); }
public:
  uint32_t now() const { return uint32_t(esp_timer_get_time() / 1000); }
  Image image() const {
    esp_ota_img_states_t state;
    const esp_partition_t *part = esp_ota_get_running_partition();
    if (!part || esp_ota_get_state_partition(part, &state) != ESP_OK) return Image::unknown;
    if (state == ESP_OTA_IMG_PENDING_VERIFY) return Image::trial;
    return state == ESP_OTA_IMG_VALID ? Image::valid : Image::unknown;
  }
  bool canReturn() const { return esp_ota_check_rollback_is_possible(); }
  bool arm(uint32_t ms) {
    esp_timer_create_args_t args = {};
    args.callback = timeout;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "r12-trial";
    return esp_timer_create(&args, &timer) == ESP_OK &&
           esp_timer_start_once(timer, uint64_t(ms) * 1000) == ESP_OK;
  }
  void disarm() {
    if (!timer) return;
    esp_timer_stop(timer);
    esp_timer_delete(timer);
    timer = nullptr;
  }
  bool confirm() const { return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK; }
  void invalidateAndRestart() const {
    // IDF validates the fallback again before writing the invalid marker.
    esp_ota_mark_app_invalid_rollback_and_reboot();
    // If that write failed, prefer normal pending-image recovery on reset.
    if (image() == Image::trial && canReturn()) esp_restart();
  }
};
static Gate gate;
static Device device;
static std::atomic<bool> workerStarted(false);
inline void workerReady() { workerStarted.store(true); }
inline bool pending() { return gate.pending(); }
inline bool poll(bool localOK) { return gate.poll(device, localOK, workerStarted.load()); }
inline const char *status() { return gate.status(); }
#else
// The existing Linux device harness emulates an already accepted image.
inline void workerReady() {}
inline bool pending() { return false; }
inline bool poll(bool) { return true; }
inline const char *status() { return "host"; }
#endif
} // namespace r12boot

#ifdef ARDUINO_ARCH_ESP32
extern "C" bool verifyRollbackLater() {
  r12boot::gate.begin(r12boot::device);
  return true;
}
#endif
