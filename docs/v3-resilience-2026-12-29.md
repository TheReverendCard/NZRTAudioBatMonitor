# V3 resilience candidate (2026-12-29)

Status: **candidate only, not deployed**. Based on the combined V3 MeshCore RX01 / USB microphone / one-shot SD recovery and near-event delivery sketch. Build banner `V3-RESILIENCE-01`; existing `XIAO-STREAM-04` event/receiver schema and threshold 1404 unchanged.

## Incident
The SD recovery upload showed two final short WAVs and a third complete .part with a matching .crc.tmp. This points to an interrupted/failed finalisation, possibly followed by the old persistent write latch, not evidence that the model stopped detecting. Exact cause and deployed binary revision remain unconfirmed.

## Implemented in candidate
- Small file publication retries exact verified temporary files safely; retry WAV final renames, preserve conflicting/unverified partials. Short and newly checksum-protected extended pass recovery scan after mount. Auto-remount/backoff 10, 30, 60, 120, then 300 seconds, under SPI mutex, with write/read/rename probe.
- Two bounded existing PSRAM short clip slots: try recovered SD or existing authenticated Wi-Fi clip endpoint for up to 45 seconds per serviced slot; if neither works, release audio slots and continue detection. No claim of full extended-pass streaming during SD failure.
- Journal original event ID, uptime, score, trigger, pre-samples, and clock when SD cannot secure metadata. 64 durable NVS slots plus 64 RAM slots; RAM promotion as space becomes available, explicit overflow counters and idempotent receiver replay. Current-boot records migrate back to verified SD. Pending RAM-only records defer intentional deep sleep/export.
- Cached Wi-Fi configuration supports no-card boot after successful configuration on SD; sensitive NVS credentials are not printed. `wifi forget` clears cache. A healthy unconfigured bench card stays offline. Independent NTP retry every ~5 minutes while unknown and refresh after one hour.
- Existing SHA-verified stream-health checkpoint route reports faults/recovery without fake bat events; optional storage-mode header may be ignored by older receiver. Console diagnostic, `journal`, `journal dump`, `sd retry`, bench-only `sd fault test` (60 seconds), `sd export` allowed in degraded mode subject to safe drain and durable metadata. No new LoRa TX: RX01 is receive-only and no compatible authenticated event/ACK protocol has been validated.
- Limits: only short audio fallback; NVS capacity and RAM volatile capacity bounded; overflow and exceptional power loss can still lose data.

## Validation and deployment
Host C++ mock tests PASS for clock-window scheduling, exact interrupted CRC and rename, corrupt WAV preservation, verified extended pass, flash journal reboot/replay, unknown timestamp upgrade, RAM promotion, bounded overflow, SD remount retry. Actual recovered archive: all three 768044-byte 192 kHz two-second WAV CRCs verified, including .part. No private audio included.

ESP32 Arduino CLI build with installed core 4.0.0 failed before compilation with Windows Illegal System DLL Relocation in Xtensa toolchain. Must Verify in Arduino IDE before flashing; no hardware deployment or live receiver replacement. Use XIAO ESP32S3; USB-OTG TinyUSB, CDC On Boot Disabled (CDCOnBoot=cdc), OPI PSRAM, 8 MB/default partition, Erase All Flash Disabled, RadioLib 8.0.0. Bench acceptance: normal USB/audio/clock/mesh RX; `sd fault test` + `clip` verify direct audio ACK and metadata journal, automatic recovery and subsequent SD clip, repeat offline and inspect journal, reboot durable-only journal, recover copied original temp records, clock retry with no triggers, USB export, overnight parallel comparison. Keep last known-good firmware for rollback.

Local standalone sketch/package: V3-Resilient-Next/V3MeshRX and V3-Resilience-01.zip. Candidate source and detailed README/test harness accompany package. Do not treat the candidate as field-proven.

### Final package revision
Audio rescue, event-only replay and ordinary delivery use independent HTTP failure timers, so an audio rejection cannot impose a five-minute delay on an otherwise deliverable event-only request. Host regression re-run passed after this change. The updated ZIP SHA-256 is `a5d2f33a04dc76fc3e46b954589b76b0c274862dbfc27c739e9007097b0a497e`.

### Arduino IDE compilation fix
The user reported `mbedtls/sha256.h: No such file or directory` with the ESP32 Arduino 4.0.0 core. The candidate now uses that installed core's public `SHA2Builder.h` / `SHA256Builder` (`begin`, `add`, `calculate`, `getBytes`); output is still the same SHA-256 of the exact health snapshot body. No detector or receiver schema change. The sketch is patched in place; full Verify remains outstanding. Updated ZIP SHA-256: `836f7a5da0e4f38576af53d9d2d79c4734618a047e8eb2088750bbb09130f736`.

### Physical bench result (user serial log)
The updated candidate compiled and ran on the XIAO. An `sd fault test` held writes blocked for 60 seconds; the health snapshot was acknowledged (`SD HEALTH snapshot_ack=1`) while degraded. Automatic recovery reported `SD RECOVERY verified; normal recording restored`, `faults=1`, `remounts=1`, `sd_mount_attempts=2`, `sd_latched=0`, and a second acknowledged recovery health snapshot. Boot identity remained constant, frames continued increasing at approximately 375/s, gaps stayed zero, and NTP timestamp/clock persistence returned to saved. USB SD feature remained enabled. No candidate or manual clip occurred in this log (`events=0`), so fallback audio and event-journal capture/replay are not yet physically validated. Next test: `sd fault test`, immediately send `clip`, inspect direct WAV/event acknowledgments and then confirmed SD recording after automatic recovery.
