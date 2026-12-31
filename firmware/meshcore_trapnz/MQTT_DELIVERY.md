# Acoustic notification delivery

**31 December 2026.  Experimental receiver for the r8 bench.**  This supersedes the
backlog behaviour in BAT_ACTIVITY.md when the new publisher is installed.  A receiver
upgrade is independent of the D5 firmware.  Keep the running server on its current
version until an isolated copy has passed the checks below.

## Fresh alerts and historical captures

Set `max_event_age_s` inside the receiver's existing `mqtt` object to an integer
from 1 through 86400.  The proposed default is 300 seconds.  Choose the window
according to how late a phone alert is still useful.  The limit affects live MQTT
only.  The authenticated morning export keeps every observation on its original
capture date, including older records and those without a matching MQTT subscriber.
There is no WAV receipt, BatDaily import or species identification in this path.

The worker counts age from the earlier of capture and receipt.  At the limit,
the record becomes history only.  It applies the same rule to invalid timestamps
and clocks more than 30 seconds ahead of receipt or the server.  Keep the server
and recorder clocks synchronised.  Correcting the clock or changing the window
does not revive archived alerts.  Inspect `bat_mqtt_history.reason` if needed.

The worker retains discovery configuration, publishes each event without retain
and sets its remaining lifetime using MQTT 5 Message Expiry Interval.  The topic,
discovery ID and event payload are unchanged.  Deduplicate on `event_id` and check
`date` in downstream actions because an acknowledgement can arrive after a retry.
A broker acknowledgement cannot prove that Home Assistant displayed the event.

## Fair delivery and inspection

Run one publishing worker per database.  Each batch takes up to 128 rows, offering
each eligible station a turn before its neighbours get another.  Within a station
the worker retains arrival order.  A negative publish acknowledgement or missing
subscriber defers that station.  Delays start at five seconds, double with
consecutive failures and stop at five minutes.  The schedule survives process
restart.  A lost connection allows one reconnect in the batch.  Repeated transport
failures or a failed broker connection return control to the service's existing
global backoff.  A global outage can delay all stations.

To inspect a local database without connecting to MQTT, run the following from
the receiver directory using its Python interpreter.  Use the actual private path.

```sh
python -B bat_mqtt.py --status /data/receiver/events.sqlite3
```

| Field | Meaning |
|---|---|
| acknowledged | Publications confirmed by the broker |
| history_only | Preserved observations withheld from live delivery |
| pending | Records still awaiting a publication decision or confirmation |
| oldest_pending_s | Age of the oldest pending receipt on this server, or null |
| failures, retry_in_s, error | Station-specific failure count, remaining delay and latest unresolved category |

The read-only query works on the old schema.  The first worker run adds two
tables and a partial index.  It leaves the original `published` flag at zero
for historical records, since they have no broker acknowledgement.  Only the
new worker understands the history table.  **Do not start the old publisher
on a database with archived rows.**  It could publish old observations as new.
Before migration, stop the receiver and protect the complete data directory.
Test on an isolated copy with the broker and automations separated from production.
Keep the newer database and reconcile new observations if a rollback is necessary.

## Verification

Run `python -B -m unittest -v test_bat_mqtt test_bat_broker test_bat_receiver test_bat_pull`.
The mock exercises lost acknowledgements, subscriber absence, station fairness
across batches, 6,283 expired observations followed by a fresh capture, expiry
around slow discovery and unchanged morning export.  The
loopback test requires Mosquitto 2 and Paho 2.  Confirm live and expired events,
repeated export, outage recovery and the Home Assistant display separately
before commissioning.
