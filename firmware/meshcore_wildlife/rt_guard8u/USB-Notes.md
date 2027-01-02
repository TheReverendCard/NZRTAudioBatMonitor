# V2 USB microphone for GUARD7T-derived firmware

Compile USBAudioCard.cpp and v2_dcd_dwc2.c with the two USBAudioCard headers.  Use the Seeed XIAO ESP32-S3 and existing Arduino ESP32 2.0.17 framework.  Select USB-OTG TinyUSB and CDC on boot.  Keep MSC and DFU on boot disabled.  The tests folder contains mock USB headers and must stay outside the firmware include paths.

## Design

The V3-DaySleep-02 mono microphone descriptor is expanded for the fixed 192000 Hz 16-bit mono profile.  USBAudioCardDescriptors.h preserves the Espressif attribution.  See licenses/Apache-2.0.txt.  The pinned Arduino ESP32 2.0.17 library lacks V3's newer audio class driver, so USBAudioCard.cpp registers a local TinyUSB 0.16 application class before the framework starts the USB device.  The driver registers one microphone and retains the existing CDC console.  The two CDC data endpoints remain 0x03 and 0x84.  CDC notifications use 0x81 and UAC1 input uses 0x82 to stay within the S3 dedicated FIFO range.  The registration callback checks the exact expected CDC descriptor and configuration layout before modifying it.

The local MIT-licensed TinyUSB DWC2 device controller comes from https://github.com/hathach/tinyusb/blob/0.16.0/src/portable/synopsys/dwc2/dcd_dwc2.c at Git blob ac93632becbd6aea320cbacc402881969fa4b77c.  It uses the 0.16.0 controller headers bundled with the existing ESP32 framework.  The bundled precompiled dcd_esp32sx lacks single-endpoint close support.  Keep v2_dcd_dwc2.c in the project itself.  No global library installation or replacement is needed.  Local adaptations adjust includes, enforce a link check, set parity when enabling ISO, bound IN shutdown waits and acknowledge SOF once.

The host selects alternate setting 1 to start capture.  The consumer primes with silence for at least 1920 samples, then adjusts ISO IN packets by one sample to follow clock drift.  The 4096-sample internal ring accepts nonblocking writes.  A bus suspend, reset or 250 ms without USB progress releases the active status.  Only the monitor adapter should decide when the detector or field uploader run.

## Bench verification

Run `python tests/host.py --compiler cl` from the release directory in an MSVC Developer Command Prompt.  It verifies the USB descriptor layout, rejects the wrong CDC layout, exercises sample rate queries and changes, 100 close/reopen cycles, suspend, transfer timeout, disconnect, overflow, underrun and 45 seconds of simulated traffic with 0 and +/-1000 ppm input drift.  These desktop tests use mocks for controller and USB hardware.

Verify the actual build, then check CDC identification, a BatGizmo 192 kHz mono recording, close/reopen, unplug, standby recovery and overnight operation on the target.  An attached host can open the microphone independently of the serial console.  Recheck counters under radio and Wi-Fi traffic before assuming continuous streaming.
