# V3 MeshCore RX01 | 27 December 2026

Bench candidate based on V3-USB-192k-IDE.  Keep the deployed recorder on its current build until the next bench session.  No installer, flash image or SD configuration is included.

## First run

1. Extract the entire archive.  Open V3MeshRX/V3MeshRX.ino in Arduino IDE.  The entry points live in main.cpp.  Keep src and all tabs together.
2. Use esp32 by Espressif 4.0.0, RadioLib 8.0.0, XIAO_ESP32S3, OPI PSRAM, USB-OTG (TinyUSB), USB CDC On Boot enabled, 8 MB flash and the default 8 MB partition scheme.  Leave Erase All Flash disabled.  Verify before uploading.
3. Use a spare formatted SD without network credentials to isolate the test from BatDaily.  The usual recording and configured Wi-Fi upload paths remain live.  Use Arduino IDE Upload with UART0 / Hardware CDC.  For bootloader mode hold BOOT, tap RESET, release BOOT and select the newly enumerated V3 port.  Port numbers may change.  If access requires removing Wio, power down before removing or refitting it.  Fit Wio and its antenna before the test and power up again.
4. Look for the 192 kHz microphone and two USB serial ports.  The port printing XIAO-STREAM-04 every five seconds is the console.  Use 115200 and Newline.  Send status, rollstatus and mic separately.  Check ready=1, sd=mounted and increasing frames.
5. Start recording from the USB microphone at 192000 Hz mono on the same computer.  Send mesh on then mesh on its own to read status.  Wait for MC01 mode=NZ_RX rc=0.  Send fulltest while streaming.  Expect FIELDROLL FILE ok=1.  Compare mic and status before and after.  Look for active=1, rising bytes and no increase in gaps, dma, queue_lost_input or unsaved.
6. Have a nearby known working NZ Narrow MeshCore node send an advert.  Send mesh again.  Look for rx and adv increasing.  A quiet channel alone proves nothing.  Counters classify packet structure only.  Signatures and sender identities are unverified.
7. Send mesh off or wait five minutes.  After restoring, check mode=clock, rc=0 and an increased restores count.  Check status for normal LoRa listening or sleep.  This confirms the software switched back.  A fresh beacon is needed to prove clock reception.  A nonzero rc or unavailable radio needs investigation.

## Second port and phone

On Windows the optional Python 3 script uses pyserial.  Run py -3 Check-MeshCore.py to list ports, then py -3 Check-MeshCore.py COMxx with the actual second V3 port.  It queries device info, app start and packet stats for about two minutes.  It never uploads firmware.  Keep the console open separately.  A handshake proves the serial path only.  Verify radio status on the console.  If a session was started manually, end it with mesh off.

On the Pixel, first check BatGizmo still reports 192.0 kHz.  If a MeshCore client lets you select the second USB interface, try opening it during audio capture.  A device query or app start requests RX automatically.  A phone app might claim the entire USB device, pick the console or require unsupported commands.  The PC probe is the reference test.  Standard app chat and contact discovery are outside RX01.

## Implementation and recovery

The Wio temporarily leaves the 915 MHz clock channel for 917.375 MHz, BW 62.5 kHz, SF7, CR 4/5.  No clock beacons can be received during that interval.  Ordinary mic use alone does not start MeshCore.  The loop serialises SPI access with SD and keeps the unit awake during RX.  Timeout, USB stop/suspend, explicit stop or closing a session started on CDC2 requests clock restoration when the bus becomes free.  Reconnect CDC2 or use mesh on for another interval.  Repeated queries do not extend the timer.

mesh_rx.h controls radio ownership and CDC2.  mesh_protocol.h implements a limited companion interface.  It uses a temporary public ID per boot, empty contacts, read-only time when known, stats and 0x88 raw packet logs up to 173 RF bytes.  Longer accepted packets are counted only.  Treat binary logs as potentially containing location data.  No LoRa transmit, forwarding, flooding, decryption, stored identity or Bluetooth.  Restore the previously tested V3-USB-192k-IDE sketch through Arduino IDE before field use if any check fails.

## Verification and sources

tests/host.cmd uses VS 18 Build Tools to exercise the C++ state machine, parser and real keypair library with mocked hardware.  python tests/probe.py simulates incoming serial data.  Desktop tests cannot verify ESP32 compilation, USB enumeration, audio continuity, SD contention or RF reception.  The local ESP32 compiler failed to start with Illegal System DLL Relocation.

Protocol references are [MeshCore](https://github.com/meshcore-dev/MeshCore) examples/companion_radio/MyMesh.cpp, src/helpers/ArduinoSerialInterface.cpp and src/Packet.cpp.  Project reference NZRTAudioBatMonitor-meshcore ec387c02edb488b94f717bd7f62543ea35d7a444, firmware/meshcore_wildlife.  The unmodified subset of Orson Peters' ed25519 library carries its licence in src/ed25519.  See Apache-2.0.txt for the existing modified Espressif USB audio driver and the bundled project and MeshCore licence texts.
