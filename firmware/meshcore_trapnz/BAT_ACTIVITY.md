# Acoustic activity over MeshCore

**R7 follow-up.**  Use the [temporary sender procedure](FIELD.md#optional-temporary-sender) on a spare before enrolling a permanent acoustic monitor.  Follow the [relay and retention plan](../../docs/meshcore-line-resilience.md).  BA1 stays separate from audio.  No lossy summarisation of detections.

**Experimental D5-01-r6, 30 December 2026.**  This path carries one unverified notification per trigger.  It cannot carry WAVs, identify a species, count animals or establish a verified bat pass.  It uses a separate local HTTPS service and a separate morning export.  It does not edit BatDaily, upload audio, schedule a job or write to Trap.NZ.  Keep the current audio service and its laptop available for audio uploads.  Do not point a recorder at this service.

See the [V1 recovery and separate V2 trial plan](../../docs/2026-12-31-v1-recovery-and-meshcore.md).  V1 has no LoRa radio.  V2 is a candidate pending hardware checks, a dedicated sensor identity and independent bench validation.

## Why a monitoring station

Trap.NZ uses a [Camera monitoring station](https://help.trap.nz/books/trapnz-comprehensive-user-guide/page/camera-trap-recording-and-reporting-including-ai) for image-based detections.  The [API](https://api2.trap.nz/docs) camera report has a date, AI and species tags, confidence and review fields.  The trap sensor event list has no acoustic detection.  The [acoustic monitoring discussion](https://forums.trap.nz/t/acoustic-monitoring/12467) and [project categories](https://help.trap.nz/books/trapnz-comprehensive-user-guide/page/project-categories) suggest an acoustic monitoring type and Bat as a monitoring species.

Use one monitoring station per monitored location, and map the recorder ID to its station for the deployment period.  A trigger can be noise.  Keep unreviewed alerts apart from reviewed results, trap status, catches and health messages.  For a later exporter use reviewed results and confirm the supported write route and project terms first.  A camera report query does not establish a write route for audio-free events.

## One field format, two delivery stages

1. A separate enrolled monitor sends a private plain-text MeshCore message.  Use `BA1,sequence,utc_seconds,battery_mV`.  For example `BA1,1,1800000000,3850` is a synthetic test.  Use real capture time in the field.  Sequence is 1 to 4294967295.  UTC is 2024 through 2037 inclusive.  Voltage is 1000 to 6000 mV, or 0 if unavailable.  No station ID, coordinates, audio, species or confidence appear in the message.  Identity comes from the bound peer key.
2. An r6 gateway accepts the message into its existing persistent per-peer queue.  Its HTTPS upload goes to `/mesh-event` as `BatActivity` with sensor ID, sequence, UTC date, network and optional battery voltage.  The extended receiver commits the original body and a notification row together before sending `STORED sensor_id sequence`.  Repeating identical bytes gives 200, a new record 201 and conflicting bytes for the same ID 409.  A 403, 409 or storage error requires attention.  A rejected head blocks later records from that peer.  Check the queue before leaving equipment unattended.

The reusable encoder is `site::encodeBatActivity(seq,utc,mv,buffer,sizeof buffer)` with `char buffer[site::BatFrameSize]` from BatActivity.h and BridgeCore.h.  Check the boolean return.  A recorder still needs its own MeshCore sender, persistent sequence and retry policy.  Use a dedicated non-admin identity with read-only permission and the full key binding described in [FIELD.md](FIELD.md).  Preserve one sequence across BA1 and TN1 health, including restarts.  Reuse the same bytes on retry.  New sequences must have nondecreasing event times.  A plain unknown-state TN1 heartbeat can accompany activity.  Never repurpose Sprung, Vibration or Heartbeat to signal detections.

**Bounds.**  Four registered sensors, 32 pending records each including health, and a 64-sequence replay window.  At one alert per minute, a disconnected gateway could exhaust a peer's queue in 32 minutes or less.  The receipt protects gateway-to-receiver delivery only.  Neither radio reception nor a gateway receipt guarantees that the sensor can safely delete its own records.  Keep local records until reconciled.  Missing or late notifications are possible.  Test a simulated outage with a separate sensor and compare its log with the receiver before relying on the path.  Drain BA1 before returning to r5, which cannot upload it.

## Isolated receiver trial

Use the **BatActivity-tools** workflow archive or this source folder.  Verify SOURCE.txt and SHA256SUMS against the workflow.  Keep private configuration, databases, tokens, keys and backups outside the build folder.  Choose an unused address and port on a trusted, firewalled LAN.  The values in the examples are placeholders.  There is no public listener or cloud service required.  Use a different port from the audio service and from any existing gateway listener.

Copy `bat.receiver.example.json` to a private `bat.json`.  Set the actual LAN IPv4 address and port, an unused data directory on local persistent storage, and the exact list of allowed acoustic IDs.  Leave `mqtt` empty for the first tests.  Edit the examples before use.  Paths are absolute or relative to the configuration file.  With native Python 3.12, set `data_dir` to a **new** private directory, e.g. `receiver-test`, and install `cryptography`.  On a new trial only, run

```sh
python bat_receiver.py init --config /private/bat.json
python bat_receiver.py serve --config /private/bat.json
```

**Already configured gateway.**  Never initialise a substitute identity for a commissioned receiver.  For a planned migration, first stop the old gateway receiver, verify a private backup and copy its entire data directory including the token, database and TLS history.  Keep the original offline.  Point the new configuration at the copy, run `enable` once instead of `init`, then `rotate` if the address changed.  This creates a new read token and stream while preserving existing gateway credentials and stored TN1 history.  On a subsequent move of an already enabled installation copy the entire stopped directory and skip both init and enable.  Never run two writable copies.  Reconcile any new records before reverting to a backup.  The WAV receiver is a different process and stays unchanged.

For Linux Docker or Portainer with Compose support, set `BAT_CONFIG_DIR` and `BAT_DATA_DIR` to two private absolute host paths outside the build folder.  Give UID 10001 read access to the former and read/write access to the latter.  Put `bat.json` in the former.  In the example, `/data/receiver` refers to a subdirectory under the latter.  Use the local disk on the server, not a network share for live SQLite.  On a fresh isolated trial only, run

```sh
docker compose -f compose.bat.yaml build
docker compose -f compose.bat.yaml run --rm notifications init --config /config/bat.json
docker compose -f compose.bat.yaml up -d
```

The container uses the host network.  The gateway verifies a proof bound to the actual listening IP and port.  Avoid port translation.  Restrict inbound HTTPS to the gateway and authorised collection clients.  Check storage capacity, restart behaviour, system time and private backups.  No Docker installation, broker or NAS deployment is assumed.

## Editable settings

| Change | Method without a radio firmware update |
|---|---|
| Receiver IP, port or CA | Stop the receiver, edit `bat.json`, use `rotate` for an IP or certificate change and restart.  Use the authenticated staged receiver procedure in FIELD.md, including `rx test` and fingerprint verification before applying.  Keep the gateway token.  Update the laptop IP, port and active public CA too. |
| Wi-Fi SSID or password | Use trusted local USB with the matching provisioning tool.  Preserve the active endpoint, CA, token and all existing peer bindings in order.  Do not send Wi-Fi secrets through the app. |
| Sender enrolment | Append a unique peer via USB, assign read-only permission and add its ID to `bat_sensors` on the server.  Restart the service and test with a fresh sequence. |
| MQTT broker, credentials, TLS or topics | Edit only the receiver JSON and secret files, then restart the service. |
| Laptop destination and trust | Edit the pull JSON and local CA file.  Keep the complete staging folder for continued collection. |

The new BA1 parser itself needs r6 once.  The above configuration operations work independently of future protocol changes.  For a port other than 8771 include `--port` on provisioning and admin-plan commands.  Use the active CA inside the directory identified by `receiver.active_tls`, especially after rotation.  For a failed address change cancel the staged gateway change, restore the old address and port and, if rotated, use `rollback` offline to reselect the previous TLS files.

## Morning collection

On the laptop place only the active public CA (`ca.pem`) and the new `pull-token.txt` in a private folder with a copy of `bat.pull.example.json` named `pull.json`.  Match the endpoint.  Choose an entirely separate new staging directory outside any audio, BatDaily or automatic import tree.  Use Python 3.10+ with Pacific/Auckland time zone data.  Windows may need `python -m pip install tzdata`.  Run

```sh
python bat_pull.py --config /private/pull.json
```

The downloader reads `GET /bat-activity?after=0&limit=100` and subsequent pages using the separate read credential.  It stores each page and its cursor in one local SQLite transaction.  The next run continues in arrival order even if an older detection arrives late.  Nothing is deleted on the server.  The local `bat_activity.sqlite3` is the durable copy and `bat_activity_notifications.csv` is a complete, replaceable snapshot.  It records capture and receipt times in UTC and Pacific/Auckland.  Classification is `notification_only`.  Keep the CSV unedited.  If it is open during a Windows replacement error, close it and rerun.  A changed stream, older high-water mark or conflicting identity requires investigation.  Keep both histories.

Before any automated import, compare counts and IDs against the sensor and receiver.  A second pull should add zero unless new data arrived.  Use capture time for night assignment.  Future BatDaily intake should match on stable IDs and reconcile overlapping WAVs before reporting.  An alert is neither a missing WAV nor an extra verified pass.  There is no automatic import, audio recovery or audio matching in this release.

## Optional Home Assistant events

Install `paho-mqtt>=2,<3` for native Python.  Check that the broker supports MQTT 5 and that Home Assistant's MQTT integration is connected.  Replace the empty `mqtt` object with the following example using an account allowed to publish only the necessary topics.  Credentials stay in private files.  Use verified TLS across the LAN.

```json
{
  "host": "broker.example.internal",
  "port": 8883,
  "username": "bat-publisher",
  "password_file": "broker-password.txt",
  "ca_file": "broker-ca.pem",
  "topic_prefix": "meshcore",
  "discovery_prefix": "homeassistant"
}
```

A CA file enables TLS.  For system roots use `"tls": true`.  Without either option MQTT uses cleartext.  Discovery config is retained under `homeassistant/event/<id>/config`.  [Home Assistant MQTT events](https://www.home-assistant.io/integrations/event.mqtt/) go to `meshcore/bat/<sensor_id>/event` with QoS 1 and no retain, `event_type=BatActivity`, `verified=false` and `event_id=sensor_id:sequence`.  The worker retries outstanding records independently of collection.  Enabling it can replay a backlog.  A publish acknowledgement does not prove that Home Assistant processed a message.  Deduplicate on event ID and check original date before alerting.  The saved SQLite history remains the authoritative record.

## Validation

Run `python -B -m unittest -v test_bat_receiver test_bat_pull test_bat_mqtt test_bat_broker`.  The last test uses a disposable loopback Mosquitto instance when installed with Paho.  The firmware workflow also exercises the simulated radio, restart and storage path.  Before any deployment, repeat with a dedicated sensor, with the receiving laptop disconnected and the new service on an always-on host.  Test late delivery, power cycling, broker downtime and a second morning pull.  Confirm the original WAV receiver still works separately.
