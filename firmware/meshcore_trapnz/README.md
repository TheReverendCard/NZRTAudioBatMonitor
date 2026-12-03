# Onboard MeshCore → Trap.NZ translator

**Bench prototype** for #53. The gateway is a XIAO ESP32-S3 with Wio-SX1262
running a MeshCore USB companion build. The translator runs on that same
ESP32, not on a PC or cloud relay. A normal MeshCore repeater can forward
traffic to it; this companion build is not a replacement for that repeater.
Wi-Fi is backhaul for authenticated HTTPS only. No TTN, LoRaWAN concentrator,
ChirpStack, or modifications to deployed acoustic/mesh firmware are needed.

## Payload and binding

One pre-paired private MeshCore direct-message contact per prototype gateway.
The hook accepts ordinary decoded direct messages from that contact's full
32-byte identity, not group/channel messages, advertisements, names or sender
IDs claimed in the text. A local allowlist binds the contact to one
provider-provisioned Trap.NZ sensor ID. Pair it using the normal MeshCore USB
companion workflow; don't expose a Wi-Fi companion server.

Send as plain text (no spaces): `TN1,<seq>,<utc>,<event>,<state>,<mV>,<bait>`.
The event timestamp is UNIX seconds UTC from the **sensor**, not the time a
repeater heard it. Valid bench clock range is 2024–2037. Use a monotonically
increasing, non-wrapping sequence per sensor, retained across power loss.
Order both sequence and event time; this initial receiver ignores lower
or repeated sequence numbers rather than rewinding current state.

| Event | State | Meaning |
| --- | --- | --- |
| S | S | Set |
| X | X | Sprung |
| H | S, X or U | Heartbeat; unknown omits status |
| B | U | Bait level (0–100%, disabled until provider approves units) |

Battery is in millivolts, 0 means absent; render it as volts for Trap.NZ.
Bait must be 0 for non-bait events. No chip-temperature mapping in this
version. For the first bench run, manually send e.g.
`TN1,1,1796169600,X,X,3700,0` with your own current UTC epoch and then a
second set message with a higher sequence. There is no new sensor firmware here.

## Upload and failure handling

- The radio callback validates and queues without waiting for HTTPS. A
  FreeRTOS worker journals up to eight records in NVS and sends in order when
  Wi-Fi and UTC time are valid. The saved identity and sensor binding must
  match on reboot. Offline records retain the original timestamp.
- In live mode, each record is marked in-flight durably before POST.
  Only HTTP 201 removes it. Other results, ambiguous timeouts or a reset
  during submission stop replay and retain the record for reconciliation.
  No blind duplicate POST. The prototype lacks an operator recovery UI;
  inspect the NVS journal and check Trap.NZ records before attempting any
  reset or replay. Don't erase the journal or reuse a sensor with reset
  sequence numbers.
- MeshCore delivery is **not** a durable-receipt or upload acknowledgment.
  A full mailbox/journal or flash failure can lose an incoming message, and
  this is not yet surfaced to the field sender. Add explicit persisted
  receipts, queue visibility, reconciliation and sensor retry before a field
  trial where every event matters. Not a substitute for physical checks.
- Default is offline, `TN_LIVE=0`. A blank config is intentionally inactive.
  A local dry-run config with a paired key and sensor ID accepts messages
  into NVS but will not use Wi-Fi or empty the journal.
- Live code uses the documented `POST /sensorRecords` with normal TLS
  validation and an access token. Production credential acquisition/refresh
  is **not** implemented. Confirm provider permission, sensor association,
  OAuth path and a designated test installation before enabling a short-lived
  provider access token. The token and Wi-Fi credentials are compiled into
  that bench binary; do not distribute it or commit its private config. Use a
  separate clean journal/device for the live test, not the dry-run queue.

## Build / verify

From this directory, with Python and PlatformIO:

```sh
git clone --branch repeater-v1.18.0 --depth 1 https://github.com/meshcore-dev/MeshCore.git MeshCore-bench
python prepare.py MeshCore-bench --check
python prepare.py MeshCore-bench
pio run -d MeshCore-bench -e trapnz_xiao_gateway
c++ -std=c++11 -Wall -Wextra -Werror test_core.cpp -o /tmp/trapnz-core-test
/tmp/trapnz-core-test
```

Use a separate fresh pinned checkout for each local config, optionally
passing `--config /secure/location/GatewayConfig.local.h` to prepare.py.
Keep that checkout and config private; do not commit the generated files
there. The overlay checks the exact MeshCore revision and application
anchors. Upstream code retains its MIT licence; the independent overlay is
GPL-3.0-only.

Before using a live test installation: verify paired vs unpaired sender
reception with two spare radios; check original timestamps after Wi-Fi loss,
power cycle and recovery; check repeated/out-of-order events; then verify
one explicit test record and the resulting status or notification in Trap.NZ.
Use bench hardware, not the running bat monitor or public repeater.

References: [Upstream MeshCore companion](https://github.com/meshcore-dev/MeshCore/tree/81dbae592ffad40b4212bc0b37e82b38da08f4bc/examples/companion_radio),
[Trap.NZ API](https://api2.trap.nz/docs),
[Groundtruth provider authentication reference](https://github.com/Groundtruth/sensor-trap-application).
