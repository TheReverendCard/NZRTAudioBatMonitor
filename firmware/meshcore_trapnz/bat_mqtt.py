# SPDX-License-Identifier: GPL-3.0-only
"""Optional Home Assistant event publisher. Run a single worker for each database.

Install paho-mqtt>=2,<3. Pass config["mqtt"] and the config directory. A ca_file
enables verified TLS, or use tls=true for system trust. Plain MQTT is unencrypted.
Only discovery is retained. Broker acknowledgement is not Home Assistant delivery.
Consumers should deduplicate event_id and check date for delayed notifications.
Run with --status DATABASE to inspect delivery without starting a worker.
"""
from contextlib import closing
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import sqlite3
import sys
import time


def _new_client():
    import paho.mqtt.client as mqtt
    return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv5,
                       reconnect_on_failure=False)


def _wait(client, result):
    # Pump the network synchronously on our own worker. Exactly one packet in flight.
    deadline = time.monotonic() + 10
    while not result:
        if time.monotonic() >= deadline:
            raise TimeoutError("MQTT acknowledgement timed out")
        if client.loop(timeout=0.25):
            raise ConnectionError("MQTT connection lost")
    return result[0]


def _connect(client, settings, base):
    ca = settings.get("ca_file")
    tls = settings.get("tls", bool(ca))
    if type(tls) is not bool or (ca and not tls):
        raise ValueError("Invalid MQTT TLS configuration")
    if tls:
        client.tls_set(ca_certs=str(base / ca) if ca else None)
    user, path = settings.get("username"), settings.get("password_file")
    if path and not user:
        raise ValueError("MQTT password file requires a username")
    if user:
        secret = (base / path).read_text(encoding="utf-8").rstrip("\r\n") if path else None
        if path and (not secret or "\n" in secret):
            raise ValueError("Expected one MQTT password line")
        client.username_pw_set(user, secret)
    result = []
    client.on_connect = lambda c, u, flags, rc, props: result.append(rc.value)
    port = settings.get("port", 8883 if tls else 1883)
    if client.connect(settings["host"], port) or _wait(client, result) != 0:
        raise ConnectionError("MQTT connection rejected")


class _Rejected(ConnectionError):
    """The broker responded to this packet, so the connection is still usable."""


def _expiry(seconds):
    from paho.mqtt.packettypes import PacketTypes
    from paho.mqtt.properties import Properties
    properties = Properties(PacketTypes.PUBLISH)
    properties.MessageExpiryInterval = seconds
    return properties


def _send(client, topic, payload, retain, expiry_seconds=None):
    # Paho's wait_for_publish alone does not report MQTT 5 negative PUBACK reasons.
    acks = []
    client.on_publish = lambda c, u, mid, rc, props: acks.append((mid, rc.value))
    data = json.dumps(payload, separators=(",", ":"), allow_nan=False)
    kwargs = {}
    if expiry_seconds is not None:
        if retain or type(expiry_seconds) is not int or not 1 <= expiry_seconds <= 0xffffffff:
            raise ValueError("Expected a positive expiry for a non-retained message")
        kwargs["properties"] = _expiry(expiry_seconds)
    info = client.publish(topic, data, qos=1, retain=retain, **kwargs)
    if info.rc:
        raise ConnectionError("MQTT publish failed")
    mid, reason = _wait(client, acks)
    # 0x10 means no matching subscribers. A retained config remains useful.
    if mid != info.mid:
        raise ConnectionError("Unexpected MQTT acknowledgement")
    if reason != 0 and not (retain and reason == 0x10):
        raise _Rejected("no_subscriber" if reason == 0x10 else "publish_rejected")


# Keep acknowledgement counts and the legacy export schema intact.  A historical
# observation is not a successful publication and it must never become live again.
def _prepare(db):
    db.execute("""CREATE TABLE IF NOT EXISTS bat_mqtt_history (
        cursor INTEGER PRIMARY KEY, event_id TEXT NOT NULL UNIQUE, reason TEXT NOT NULL)""")
    db.execute("""CREATE TABLE IF NOT EXISTS bat_mqtt_station (
        sensor_id TEXT PRIMARY KEY, turn INTEGER NOT NULL, failures INTEGER NOT NULL,
        retry_at INTEGER NOT NULL, error TEXT, retry_cursor INTEGER)""")
    db.execute("""CREATE INDEX IF NOT EXISTS bat_mqtt_pending
                  ON bat_activity(sensor_id,cursor) WHERE published=0""")


_BATCH = """
    SELECT a.cursor,a.sensor_id,a.sequence,a.date,a.received_at,a.battery_voltage,a.event_id
    FROM bat_activity AS a LEFT JOIN bat_mqtt_station AS s USING(sensor_id)
    WHERE a.published=0
      AND NOT EXISTS (SELECT 1 FROM bat_mqtt_history AS h WHERE h.cursor=a.cursor)
      AND (s.retry_at IS NULL OR s.retry_at <= :now OR s.retry_at > :now+300)
    ORDER BY ROW_NUMBER() OVER (PARTITION BY a.sensor_id ORDER BY a.cursor),
             COALESCE(s.turn,0), a.cursor
    LIMIT 128"""


def _batch(db, lifetime):
    now = int(time.time())
    rows = db.execute(_BATCH, {"now": now}).fetchall()
    # A whole night may arrive at once.  Do not sleep for a poll interval per
    # 128 expired rows before a fresh observation from that same station.
    cutoff = datetime.fromtimestamp(now - lifetime, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    if any(row["date"] <= cutoff for row in rows):
        # Validated capture times use fixed-width UTC Z format.  Keep the
        # original rows and all publisher flags exactly as they were.
        with db:
            db.execute("""INSERT INTO bat_mqtt_history(cursor,event_id,reason)
                          SELECT a.cursor,a.event_id,'expired' FROM bat_activity a
                          WHERE a.published=0 AND a.date<=?
                          AND NOT EXISTS (SELECT 1 FROM bat_mqtt_history h WHERE h.cursor=a.cursor)""",
                       (cutoff,))
            db.execute("""UPDATE bat_mqtt_station SET failures=0,retry_at=0,error=NULL,retry_cursor=NULL
                          WHERE retry_cursor IS NOT NULL AND EXISTS (
                              SELECT 1 FROM bat_mqtt_history h WHERE h.cursor=retry_cursor)""")
        rows = db.execute(_BATCH, {"now": now}).fetchall()
    return rows


def _checkpoint(db, row, turn, *, failed=None, history=None):
    """One transaction per outcome.  Only a matching PUBACK advances published."""
    failures = 0
    if failed:
        prior = db.execute("SELECT failures FROM bat_mqtt_station WHERE sensor_id=?",
                           (row["sensor_id"],)).fetchone()
        failures = prior[0] + 1 if prior else 1
    retry_at = int(time.time()) + min(300, 5 << min(failures - 1, 6)) if failed else 0
    with db:
        if history:
            db.execute("INSERT INTO bat_mqtt_history VALUES(?,?,?)",
                       (row["cursor"], row["event_id"], history))
        elif not failed:
            result = db.execute("""UPDATE bat_activity SET published=1
                                   WHERE cursor=? AND event_id=? AND published=0""",
                                (row["cursor"], row["event_id"]))
            if result.rowcount != 1:
                raise sqlite3.IntegrityError("Event changed while awaiting acknowledgement")
        db.execute("""INSERT OR REPLACE INTO bat_mqtt_station
                      (sensor_id,turn,failures,retry_at,error,retry_cursor) VALUES(?,?,?,?,?,?)""",
                   (row["sensor_id"], turn, failures, retry_at, failed, row["cursor"] if failed else None))
    return failures == 1


def _epoch(value):
    # Older SQLite timestamps have no timezone suffix and were written in UTC.
    date = datetime.fromisoformat(value.replace("Z", "+00:00"))
    if date.tzinfo is None:
        date = date.replace(tzinfo=timezone.utc)
    return int(date.timestamp())


def _remaining(row, lifetime):
    """Seconds left for delivery.  Fail closed on missing or implausible clocks."""
    try:
        captured, received = _epoch(row["date"]), _epoch(row["received_at"])
    except (AttributeError, ValueError, OSError, OverflowError):
        return 0, "invalid_time"
    now = int(time.time())
    if max(captured, received) > now + 30 or captured > received + 30:
        return 0, "clock_ahead"
    seconds = lifetime - max(0, now - min(captured, received))
    return (seconds, None) if seconds > 0 else (0, "expired")


def publish_pending(database: Path, settings: dict, base: Path) -> int:
    """One bounded round-robin batch.  Return only confirmed publication count."""
    prefix = settings.get("topic_prefix", "meshcore")
    discovery = settings.get("discovery_prefix", "homeassistant")
    for name in (prefix, discovery):
        if not re.fullmatch(r"[\w.-]+(?:/[\w.-]+)*", name, re.ASCII):
            raise ValueError("Invalid MQTT topic prefix")

    lifetime = settings.get("max_event_age_s", 300)
    if type(lifetime) is not int or not 1 <= lifetime <= 86400:
        raise ValueError("Expected max_event_age_s between 1 and 86400")
    count = 0
    seen, blocked = set(), set()
    new_faults = 0
    client = None
    reconnects = 0
    uri = database.resolve().as_uri() + "?mode=rw"
    with closing(sqlite3.connect(uri, uri=True)) as db:
        db.row_factory = sqlite3.Row
        _prepare(db)
        turn = db.execute("SELECT COALESCE(MAX(turn),0) FROM bat_mqtt_station").fetchone()[0]
        rows = _batch(db, lifetime)
        try:
            for row in rows:
                sensor = row["sensor_id"]
                if sensor in blocked:
                    continue
                turn += 1
                if not re.fullmatch(r"[a-zA-Z0-9_.-]{1,48}", sensor):
                    _checkpoint(db, row, turn, history="invalid_station")
                    continue
                _, reason = _remaining(row, lifetime)
                if reason:
                    _checkpoint(db, row, turn, history=reason)
                    continue
                if client is None:
                    # Connection failures affect the whole broker.  Let the
                    # existing service apply its global reconnect backoff.
                    client = _new_client()
                    _connect(client, settings, base)
                try:
                    topic = f"{prefix}/bat/{sensor}/event"
                    if sensor not in seen:
                        uid = "bat_" + hashlib.sha256(topic.encode()).hexdigest()[:24]
                        _send(client, f"{discovery}/event/{uid}/config", {
                            "unique_id": uid, "name": f"{sensor} unverified bat activity",
                            "event_types": ["BatActivity"], "state_topic": topic, "qos": 1,
                        }, retain=True)
                        seen.add(sensor)
                    # Waiting for CONNACK or discovery may have aged this event.
                    remaining, reason = _remaining(row, lifetime)
                    if reason:
                        _checkpoint(db, row, turn, history=reason)
                        continue
                    event = {key: row[key] for key in row.keys()
                             if key != "cursor" and row[key] is not None}
                    event.update(event_type="BatActivity", verified=False)
                    _send(client, topic, event, retain=False, expiry_seconds=remaining)
                except _Rejected as exc:
                    new_faults += _checkpoint(db, row, turn, failed=str(exc))
                    blocked.add(sensor)
                except OSError:
                    # Do not reuse a client with uncertain in-flight messages.
                    new_faults += _checkpoint(db, row, turn, failed="connection_lost")
                    blocked.add(sensor)
                    if reconnects:
                        raise
                    client.disconnect()
                    client = None
                    reconnects += 1
                else:
                    _checkpoint(db, row, turn)
                    count += 1
        finally:
            if client is not None:
                client.disconnect()
            if new_faults:
                print(f"New MQTT station failures {new_faults}. Check bat_mqtt.py --status.",
                      file=sys.stderr, flush=True)
    return count


def delivery_status(database: Path) -> list[dict]:
    """Read a consistent local snapshot, including on an unmodified r7 database."""
    now = int(time.time())
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.row_factory = sqlite3.Row
        db.execute("BEGIN")
        tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        history = "bat_mqtt_history" if "bat_mqtt_history" in tables else "(SELECT NULL cursor)"
        station = ("bat_mqtt_station" if "bat_mqtt_station" in tables else
                   "(SELECT NULL sensor_id,0 failures,0 retry_at,NULL error)")
        rows = db.execute(f"""
            SELECT a.sensor_id, SUM(a.published=1) acknowledged,
                   SUM(h.cursor IS NOT NULL) history_only,
                   SUM(a.published=0 AND h.cursor IS NULL) pending,
                   MIN(CASE WHEN a.published=0 AND h.cursor IS NULL THEN a.received_at END) oldest,
                   COALESCE(s.failures,0) failures, COALESCE(s.retry_at,0) retry_at, s.error
            FROM bat_activity a LEFT JOIN {history} h ON h.cursor=a.cursor
            LEFT JOIN {station} s ON s.sensor_id=a.sensor_id
            GROUP BY a.sensor_id ORDER BY a.sensor_id""").fetchall()
    result = []
    for row in rows:
        item = dict(row)
        oldest = item.pop("oldest")
        wait = item.pop("retry_at") - now
        item["retry_in_s"] = wait if 0 < wait <= 300 else 0
        item["oldest_pending_s"] = max(0, now - _epoch(oldest)) if oldest else None
        result.append(item)
    return result


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--status", type=Path, required=True, metavar="DATABASE")
    print(json.dumps(delivery_status(parser.parse_args().status), indent=2))
