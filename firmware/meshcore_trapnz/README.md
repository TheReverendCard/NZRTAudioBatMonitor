# MeshCore to Trap.NZ onboard translator

**D5-01-r7 bench build, 31 December 2026.**  [Upgrade from r6](FIELD.md#r7-bench-upgrade-from-r6) to measure free storage and RAM and run a temporary sensor without making a permanent assignment.  The [relay and retention requirements](../../docs/meshcore-line-resilience.md) are design work.  No increase in the number of simultaneous senders in this build.

**Planning trap and bait lines.**  See the [capacity and outage test plan](SCALE.md) and [offline calculator](browser/Line-Capacity.html).  The planner can model large lines.  The r6 and r7 firmware remains limited to four registered sensors and excludes bait-level measurements.

**Start here.**  [Initial gateway provisioning](FIELD.md) uses trusted USB.  To change an existing r5, r6 or r7 receiver, the [browser setup page](browser/README.md) is the preferred experimental option.  Use the manual administrator commands as a fallback.  See the [V1 service visit plan](../../docs/2026-12-31-v1-recovery-and-meshcore.md) for the separate acoustic sender work.

**D5-01-r6 experimental branch, 30 December 2026.**  [Acoustic monitoring](BAT_ACTIVITY.md) adds private BA1 bat notifications, separate storage for morning collection, and optional Home Assistant MQTT events.  It leaves the audio receiver, BatDaily and Trap.NZ submissions alone.  [Field instructions](FIELD.md) describe the r6 test build.  The [r5 guide](https://github.com/TheReverendCard/NZRTAudioBatMonitor/blob/bdc973c6d4ec7f3cf7e219aa7930db265b166997/firmware/meshcore_trapnz/FIELD.md) remains available for existing installations.

**D5-01-r5 upgrade candidate, 30 December 2026.**  See [the Heltec V3 field guide](FIELD.md) for the separate MeshCore 1.19.0 target, the type 1 repeater command fix, receiver-only USB setup, authenticated receiver and certificate changes, local HTTPS storage, app checks, recovery and outstanding field tests.  The older bench profiles below intentionally change radio and administration settings.  Keep those profiles off deployed repeaters.

**Bench revision 2, 30 December 2026.**  [Workstream #53](https://github.com/TheReverendCard/NZRTAudioBatMonitor/issues/53) builds on [the original translator](https://github.com/TheReverendCard/NZRTAudioBatMonitor/tree/02cfc16d1bcf92a55b503846dbdbad0a9e17c1de/firmware/meshcore_trapnz).  Start with the [radio and recovery checklist](BENCH.md) before changing any firmware.  No device deployment, provider registration or live sync is part of this build.

## Architecture

| Target | Radio role | Reception |
| --- | --- | --- |
| `trapnz_xiao_gateway` | XIAO **ESP32-S3** with Wio-SX1262, USB companion | The existing decoded plain direct-message callback checks the full paired key.  This target retains the upstream companion radio defaults.  Configure the correct local radio settings separately. |
| `trapnz_heltec_gateway` | Heltec WiFi LoRa 32 V3, upstream simple repeater with bench restrictions | MeshCore checks the sender.  Only read-only ACL peers sending plain direct messages can enter the translator.  A second full-key check binds each sensor.  Serial `tn status` reads the stored counts. |

The separate XIAO **nRF52840** kit can run a stock MeshCore companion as a sender.  Neither gateway binary is for that board.  Gateway HTTPS uses the ESP32 Wi-Fi radio.  These are MeshCore application messages, with no TTN or LoRaWAN gateway role.

Upstream [MeshCore at the project pin](https://github.com/meshcore-dev/MeshCore/tree/81dbae592ffad40b4212bc0b37e82b38da08f4bc) owns the radio, peer authentication, routing and ACL.  The overlay changes a private build checkout only.  The local event parser, persistence and provider code remain separate from the MeshCore sources.  A general decoded-message callback for a read-only ACL peer could be proposed upstream independently.  No upstream changes have been published.

## Configuration and message contract

Keep a copy of `GatewayConfig.example.h` outside Git.  Replace the empty `TN_BINDINGS` macro with one to four rows in the order shown there.  Each row pairs a full 64-hex-digit public key with a distinct provider sensor ID.  Test only with synthetic IDs and `TN_LIVE=0`.  Empty or invalid settings disable the bridge.  A local header using the original single `TN_PEER_HEX` and `TN_SENSOR_ID` definitions also works on fresh storage.  Keep sensor ID independent of the trap or deployment being serviced.

Send `TN1,<seq>,<utc>,<event>,<state>,<mV>,<bait>` as plain text without spaces.  Use an increasing non-wrapping unsigned 32-bit sequence retained across sensor resets, starting at one or higher.  UTC means the sensor observation time in Unix seconds during 2024–2037.  Use integer millivolts from 1000 to 6000, or zero to omit voltage.  The translator converts to volts.  Bait must be zero except for B events.

| Event code | State code | [Trap.NZ sensorRecords](https://api2.trap.nz/docs) event | Handling |
| --- | --- | --- | --- |
| S | S | Set | Set status |
| X | X | Sprung | Sprung status |
| H | S, X or U | Heartbeat | U omits status |
| V | U | Vibration | No status change or inferred capture |
| B | U | Baitlevel | 0–100 candidate percentage.  Disabled pending confirmation of provider units. |

## Persistence and delivery

- A 16-item RAM mailbox hands work to a FreeRTOS task.  Each sensor has a separate 32-event NVS journal, a high sequence number and a 64-sequence duplicate window.  Four times 32 is a design limit.  Verify available NVS space, power-loss recovery and wear on the actual build.  Whole-journal writes suit this small bench trial.  High-rate recordings need a different storage and endurance test.
- Retain unseen older sequences within 63 of the maximum if their UTC does not exceed the newest UTC.  Keep their original times and preserve the last known state.  Flag older history for provider review when it reaches the head, since an old status may change the provider's current state.  Duplicate, too-old, inconsistent-time and full-queue messages do not advance the high sequence.
- Keys, IDs, slot order and dry-run/live mode are checked on reboot.  Add rows only at the end.  A legacy `journal-v1`, slot removal, reassignment or mode mismatch stops intake.  Leave the original data intact for reconciliation.  This trial has no migration or manual replay UI.
- The default offline build does no provider work and keeps its records.  For the future HTTPS trial, each POST must first have a durable in-flight marker.  Only HTTP 201 removes that head.  A different response, lost reply or reset during submission blocks automatic retry for that sensor.  Other peers can still progress.  If flash fails, investigate before resuming.
- Neither receipt over LoRa nor a queue insertion proves provider acceptance.  The Heltec sensor handler sends no text ACK.  Busy mailboxes, full journals or failed writes can still lose incoming data.  Explicit durable receipts and sender retries, credential renewal, operator recovery, scheduled low-power Wi-Fi, field administration and a large outage queue remain open.  Retain normal physical trap inspections.
- Do not enable live submission without provider approval, test sensor association, credential handling and a separate clean test device.  The compile-only HTTPS path uses the existing TLS-validated `POST /sensorRecords`.  Keep credentials and generated binaries private.  The [Groundtruth reference](https://github.com/Groundtruth/sensor-trap-application) is useful for provider onboarding.

## Verification record

The [30 December build](https://github.com/TheReverendCard/NZRTAudioBatMonitor/actions/runs/52652070624) passed at [32bc972](https://github.com/TheReverendCard/NZRTAudioBatMonitor/commit/32bc972de84809d5efb2fb2b3f613edac8ba814a).  Both gateway targets passed the C++ tests and compiled in offline and HTTPS configurations with no credentials.  The C++ tests also passed locally under MSVC.  Both installers passed their dry runs against clean pinned checkouts and refused reinstallation over the generated files.  The checkout used for each board was separate.

Hardware validation remains outstanding.  Blank bindings keep intake inactive, and a compile-only size report cannot establish usable storage, current draw or delivery.  Record results from the [bench checklist](BENCH.md) before considering a field installation.

## Reproduce the checks

Use a fresh pinned checkout for each target.  Run from this directory with Git, Python and PlatformIO.  The examples compile with empty bindings and leave the translator inactive.  For an actual offline sensor trial pass the same `--config <private-header>` to both preparation commands for the selected target.

```sh
c++ -std=c++11 -Wall -Wextra -Werror -pedantic -fsanitize=undefined test_core.cpp -o /tmp/trapnz-test
/tmp/trapnz-test

git clone --branch repeater-v1.18.0 --depth 1 https://github.com/meshcore-dev/MeshCore.git MeshCore-heltec
python prepare.py MeshCore-heltec --repeater --check
python prepare.py MeshCore-heltec --repeater
pio run -d MeshCore-heltec -e trapnz_heltec_gateway

git clone --branch repeater-v1.18.0 --depth 1 https://github.com/meshcore-dev/MeshCore.git MeshCore-xiao
python prepare.py MeshCore-xiao --check
python prepare.py MeshCore-xiao
pio run -d MeshCore-xiao -e trapnz_xiao_gateway
```

The [workflow](../../.github/workflows/meshcore-trapnz.yml) tests the portable core and builds each variant in offline and HTTPS modes with empty credentials.  These checks do not exercise flash, RF or a provider account.  The overlay is GPL-3.0-only.  Upstream MeshCore retains its MIT licence.
