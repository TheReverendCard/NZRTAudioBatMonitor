# TankMeter history on the receiver

**31 December 2026.  Experimental, opt-in.**  The PR2100 can keep every accepted tank reading while Home Assistant shows the latest fresh value.  The receiver code and tests do not install a service, change a radio or enable a pump.  r7 does not accept TM1.

## Three independent records

| Location | What it keeps |
|---|---|
| R1 | Plan for one pending reading or probe fault per tank, valid for less than 120 seconds from first reception.  A disconnected radio, outage or restart can leave gaps. |
| PR2100 | The separate `tank_readings` table in the existing SQLite database stores every accepted reading, including unchanged observations, faults and calibration.  No automatic purge.  A failed MQTT publication does not erase history. |
| Home Assistant | Recorder tracks the states it actually receives.  Water depth, usable height and probe voltage use `state_class: measurement` for long-term statistics.  Probe status is text.  Enable Recorder and include these entities.  Check the configured retention period. |

Home Assistant normally keeps detailed history for 10 days and long-term hourly statistics indefinitely for eligible sensors.  Statistics describe values that reached Home Assistant.  They cannot reconstruct missing samples.  Do not replay a stale reading to fill a graph.  Use the NAS history to investigate individual reports.  An unchanged water level can produce several NAS rows with just one Home Assistant state change.

See [Recorder](https://www.home-assistant.io/integrations/recorder/), [History](https://www.home-assistant.io/integrations/history/), [sensor statistics](https://developers.home-assistant.io/docs/core/entity/sensor/) and [MQTT sensors](https://www.home-assistant.io/integrations/sensor.mqtt/).

## Test configuration

Use a separate private test database and broker first.  Add the following keys to the receiver JSON.  These heights are examples above the probe, measured at the outlet and overflow.  The computed percentage represents usable height.  Converting it to volume requires the tank geometry.

```json
{
  "tank_sensors": {
    "tank01": {"empty_mm": 0, "full_mm": 3000, "interval_minutes": 15}
  },
  "tank_mqtt": {
    "host": "127.0.0.1",
    "username": "tank-publisher",
    "password_file": "tank-mqtt.secret"
  }
}
```

- The broker can stay on NAS loopback when the receiver runs in the same network namespace.  Omit `tank_mqtt` for history only.  Use a separate restricted publishing account with access to the exact state and discovery topics.  Grant Home Assistant the corresponding reads.  The existing acoustic publisher needs no new rights.
- The default state topic for this example is `meshcore/tank/tank01/state`.  Discovery uses `homeassistant/device/tank_<hash>/config`, where the hash is the first 24 hexadecimal characters of SHA-256 of the state topic.  Keep station ID and prefix stable to preserve entity IDs.  The discovery function returns the exact topic for ACL setup.
- Match the configured interval to the sender, from 10 to 1,440 minutes.  Changing the NAS setting changes expiry only.  Discovery is retained.  The state message is never retained and carries only the remaining MQTT 5 message lifetime.  Home Assistant marks the entities unavailable after three missed intervals, 45 minutes by default.  A probe fault instead publishes a status and null depth and height.  Never interpret a `low` probe signal as an empty tank.

## Contract and recovery

TankMeter 0.2 sends direct private text such as `TM1,B0010001,3,1056,1500,ok`.  Enforce the full key binding, tank role, authenticated direct route and empty path at R1.  The receiver trusts the authenticated gateway for these checks.  The sender has no reliable capture clock.  Translate the report for the existing authenticated HTTPS `/mesh-event` endpoint, using the gateway's original trusted UTC reception time.

```json
{"event":"TankReading","network":"MeshCore","sensor_id":"tank01","boot":"B0010001","sequence":3,"date":"2026-12-31T05:00:00Z","mv":1056,"depth_mm":1500,"status":"ok"}
```

Use `depth_mm` of -1 on `low`, `high`, `unstable` or `config`.  Bound voltages, boot tags and sequences follow TankMeter 0.2.  The receipt `STORED tank01 B0010001 3` confirms the database commit only.  Retry exactly the same observation including its original timestamp.  An identical retry gets 200, first insert 201, changed content, decreasing sequence, retired boot or regressing timestamp 409, an unregistered role 403 and a malformed or future-dated sample 400.  A new boot can restart its sequence.  A repeated boot tag cannot reopen a retired session.

Late but otherwise valid new readings remain in the NAS history only.  Superseded readings never start another delivery attempt.  The worker checks freshness after discovery and gives another tank a turn after failure.  MQTT delivery can repeat if a broker acknowledgement is lost.  A published row records broker acceptance, with no guarantee of dashboard display.  The state and history do not participate in the acoustic cursor, WAV receipts, BatDaily or trap submission.

To inspect a private database locally, use the following read-only command.  The output is one JSON object per line.  Supply the final `cursor` as `--after` for the next page.  `date` is gateway reception time and `received_at` is NAS reception time, both UTC.  Maintain private, consistent SQLite backups and monitor free disk space.

```sh
python -B tank_history.py /data/receiver/events.sqlite3 tank01 --after 0 --limit 1000
```

## Bench checks

Run `python -B -m unittest -v test_tank_history` from this directory.  The tests use disposable SQLite files, a simulated clock and MQTT callbacks.  Separately verify a real tank key, clock, radio route, credentials, history after Home Assistant restart, lost contact, a probe fault, a second tank and MQTT recovery before relying on water levels.  Keep the existing nRF administrator companion intact until alternate administration and recovery have been proven.
