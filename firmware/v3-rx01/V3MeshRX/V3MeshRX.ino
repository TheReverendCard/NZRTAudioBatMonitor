// V3 MeshCore RX01. On the original USB serial port send mesh on, mesh, mesh off.
// The second CDC port speaks a read-only subset of MeshCore companion protocol.
// V3 USB microphone | Full spectrum 192 kHz mono, 16-bit PCM
// Open this sketch in Arduino IDE. Keep the other files beside it.
// ESP32 Arduino 4.0.0, RadioLib 8.0.0, XIAO_ESP32S3, OPI PSRAM.
// USB Mode: USB-OTG (TinyUSB). CDC On Boot Enabled = original mic profile.
// CDC On Boot Disabled = opt-in bench profile: mic by default, sd export for read-only USB recovery.
// V3 WAV delivery defaults near-event. The companion receiver can select morning mode.
// 8 MB, default 8 MB partitions, leave Erase All Flash disabled.
// BOOT + tap RESET, release BOOT. Choose the V3 bootloader COM port.
// Upload Mode in bootloader = UART0 / Hardware CDC.
// setup() and loop() are in main.cpp. Send mic at 115200 with newline.
#include "profile.h"
#if BAT_USB_RATE != 192000
#error "This sketch requires the 192 kHz profile."
#endif
#if ARDUINO_USB_MODE
#error "Choose USB-OTG (TinyUSB)."
#endif
#ifndef BOARD_HAS_PSRAM
#error "Select OPI PSRAM for V3."
#endif
