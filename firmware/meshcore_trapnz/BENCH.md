# First hardware checks

**30 December 2026 • Proposed tests • No RF or battery results recorded yet**

Keep the existing D5 firmware through the first two checks.  Use a spare radio for testing.  Leave working recorders and any separate private LoRa service in place.  Save a private backup of settings and identity before any firmware change.  Keep keys, locations, passwords and actual sensor IDs out of shared logs.

## 1. Listen with the supplied firmware

1. Confirm the fitted Heltec revision, the 915 MHz antenna and the complete antenna connection before applying power.  Record the firmware, battery reading, start time and original settings.
2. Pair by Bluetooth.  With Meshtastic installed, try **ANZ / Long Fast / frequency slot 20** and the standard primary channel.  Keep MQTT and phone position sharing off.  For a listening-only interval switch off LoRa **Transmit Enabled**.  The CLIENT_MUTE role alone does not ensure radio silence.
3. If the Android app offers [Settings → Advanced → Local Mesh Discovery](https://meshtastic.org/docs/software/android/user/discovery/), try a 30-minute dwell on Long Fast, then Short Fast if needed.  It temporarily selects the default public channel and slot for each preset.  Check that the original settings return afterwards.  Record direct and relayed counts separately.  Otherwise use the **Nodes** screen in Complete layout.  Listen outside with the antenna upright for 30–60 minutes.  Count a different node only when its Last heard time updates during the test.  Record Direct or hop count, signal strength (RSSI) and signal-to-noise ratio (SNR).
4. A fresh direct LoRa packet tests reception from that node.  A fresh relayed RF packet confirms some local reception.  MQTT-only or historic entries prove neither.  Silence is inconclusive.  Proceed to the controlled test even if no neighbour appears.

References for [NZ settings](https://meshtastic.nz/settings/), [antenna connection](https://meshtastic.org/docs/getting-started/), [LoRa controls](https://meshtastic.org/docs/configuration/radio/lora/) and [Android node indicators](https://meshtastic.org/docs/software/android/user/nodes/).

## 2. Prove both directions with a known peer

Use the matching [XIAO nRF52840 and Wio-SX1262 kit](https://meshtastic.org/docs/hardware/devices/seeed-studio/wio-series/wio-sx1262s/).  The ESP32-S3 kit can use a different Wio pinout.  Keep the radios several metres apart, preferably 10–20 m outside with a clear path.  If the spare already runs Meshtastic, match the settings on both, enable transmit for the trial and use direct messages addressed only to the other test device.  Otherwise do this check on MeshCore after the D5 baseline.  The protocols cannot exchange messages with each other.

Send three short, distinct, numbered messages each way, spaced apart.  Verify the actual text and sender at the receiving end for each message.  Record retries and whether a relay was used.  A useful bench pass is three direct receptions each way.  A missing direction calls for checking the receive settings on that end, transmit enable on the other end, channel settings and both antennas before increasing distance.  Do not use a public chat as a range test.

## 3. Establish a MeshCore baseline

Before installing the experimental overlay, use known upstream firmware on both test radios and set **New Zealand (Narrow)**.  Verify 917.375 MHz, 62.5 kHz, SF7, CR 4/5 and two-byte path hashes.  Start with two companions if the two-way check is still outstanding.  Use zero-hop adverts and direct paths for the local test.  Keep precise position out of adverts.  Use the upstream [preset](https://docs.meshcore.io/radio_presets/) and [CLI reference](https://docs.meshcore.io/cli_commands/).

For a Heltec running the upstream repeater, use a unique admin password, set the region-specific radio parameters and disable repeating during the bench check.  Verify what is saved.  At the serial console, send `advert.zerohop` once and check the XIAO receives it.  For the reverse leg send a zero-hop advert from the XIAO and correlate with the Heltec packet counters or logs.  The pinned repeater's `neighbors` list covers other repeaters only.  A higher counter by itself is weak evidence on a busy network.  Use the paired event below to identify the sender conclusively.

## 4. Test the translator offline

Use the [build instructions](README.md) on a dedicated Heltec with a known good, compatible SPIFFS partition.  The bench overlay stops on mount failure without formatting.  Do not overwrite existing data to get past this check.  Provenance of all firmware, bindings, credentials and stored records matters.

- Select the Heltec repeater target with `TN_LIVE=0`, `TN_ALLOW_BAIT_PERCENT=0` and one private test binding per sender.  Without bindings `tn status` reports a binding error.  The pinned overlay forces NZ Narrow, +2 dBm, no automatic adverts, no forwarding and no power saving on each boot.  Administration is serial only.  This setting is for bench work.  The firmware can answer some radio requests and is not a receive-only scanner.
- Use the serial terminal at 115200 with carriage return.  Run `setperm <full-sensor-public-key-hex> 1` for each paired test identity.  Wait ten seconds, verify `get acl`, reboot and check again.  Permission 1 is read-only and allows some upstream queries.  Do not grant administrative permission.  Check `tn status` for `ready live=0` and empty slots.
- Send ordinary plain-text MeshCore DMs addressed to the Heltec.  A repeater administration console may send a different message type.  The [upstream Python client](https://github.com/meshcore-dev/meshcore_py) is an option for sending plain messages over a USB companion.  Use one program per serial port.  Allow the worker to finish and read `tn status` after each step.  Do not infer persistent storage from a tick in an app.
- The following fixed UTC examples are synthetic.  Start with an empty offline queue.  Never submit them to a provider.

| Action | Expected result |
| --- | --- |
| Send `TN1,10,1796169600,S,S,3700,0` from A | Slot 0 pending 1, high 10, state 1 |
| Send `TN1,12,1796169602,S,S,3700,0` from A | Pending 2, high 12 |
| Send `TN1,11,1796169601,X,X,3690,0` from A | Pending 3, high 12, state 1, late mask 00000004 |
| Repeat A's sequence 12 in a new message | Pending remains 3.  The duplicate counter rises if the retry reaches the translator. |
| Send `TN1,10,1796169600,V,U,3700,0` from B | Slot 1 pending 1, state 0.  Slot 0 unchanged.  A second sender identity is required for this step. |
| Send a valid message from an unbound identity and an invalid message from A | No new stored event |
| Send A six new heartbeats using sequences 13–18 and increasing UTC, e.g. `TN1,13,1796169603,H,S,3690,0` | Slot 0 pending 9, high 18.  This crosses the old limit. |
| Remove power after the save, restore it and read status | Same identity, permissions, counts, high sequences and late mask.  RAM counters start again at zero. |
| Continue A through sequence 41 then try 42 | A stops at 32 pending and high 41.  Full counter rises.  B can still accept a new event. |

State 0 means unknown, 1 set and 2 sprung.  Phase 0 is ready, 1 in flight and 2 needs review.  Investigate any nonzero storage errors or mailbox overflow.  Repeat power interruption during a write on disposable test data and check all previously committed events.  The simple status display verifies counts and sequence history only.  Verify individual contents separately before claiming recovery.

## 5. Test coverage and recovery before mounting

Repeat the direct check from the house and representative sensor positions with the lid closed and the antenna at a safe temporary position.  Keep the location and power setting in a private test log.  Check Wi-Fi access separately.  Use a third independent endpoint and compare forwarding off versus on to demonstrate an actual relay path.  Two radios can prove a link but cannot isolate a third-party relay.

Later gates include power use on battery, charging and unattended restart, forwarding through an internet outage, missed check-in alerts and verified server storage without duplicates.  A successful LoRa message does not validate those functions.

| Time and firmware | Endpoints and direction | Position and power | Sent / direct / relayed | RSSI and SNR | Stored before / after restart | Notes |
| --- | --- | --- | --- | --- | --- | --- |
| | | | | | | |
