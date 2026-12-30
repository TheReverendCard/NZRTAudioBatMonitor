# SPDX-License-Identifier: GPL-3.0-only
"""Optional Home Assistant event publisher. Run a single worker for each database.

Install paho-mqtt>=2,<3. Pass config["mqtt"] and the config directory. A ca_file
enables verified TLS, or use tls=true for system trust. Plain MQTT is unencrypted.
Only discovery is retained. Broker acknowledgement is not Home Assistant delivery.
Consumers should deduplicate event_id and check date for delayed notifications.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import sqlite3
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


def _send(client, topic, payload, retain):
    # Paho's wait_for_publish alone does not report MQTT 5 negative PUBACK reasons.
    acks = []
    client.on_publish = lambda c, u, mid, rc, props: acks.append((mid, rc.value))
    data = json.dumps(payload, separators=(",", ":"), allow_nan=False)
    info = client.publish(topic, data, qos=1, retain=retain)
    if info.rc:
        raise ConnectionError("MQTT publish failed")
    mid, reason = _wait(client, acks)
    # 0x10 means no matching subscribers. A retained config remains useful.
    if mid != info.mid or (reason != 0 and not (retain and reason == 0x10)):
        raise ConnectionError("MQTT publish unconfirmed or no event subscriber")


def publish_pending(database: Path, settings: dict, base: Path) -> int:
    """Publish outstanding rows in cursor order. Let the caller retry on failure."""
    prefix = settings.get("topic_prefix", "meshcore")
    discovery = settings.get("discovery_prefix", "homeassistant")
    for name in (prefix, discovery):
        if not re.fullmatch(r"[\w.-]+(?:/[\w.-]+)*", name, re.ASCII):
            raise ValueError("Invalid MQTT topic prefix")

    query = """SELECT cursor,sensor_id,sequence,date,received_at,battery_voltage,event_id
               FROM bat_activity WHERE published=0 ORDER BY cursor LIMIT 128"""
    count = 0
    seen = set()
    uri = database.resolve().as_uri() + "?mode=rw"
    with closing(sqlite3.connect(uri, uri=True)) as db:
        db.row_factory = sqlite3.Row
        rows = db.execute(query).fetchall()  # release the reader lock before network I/O
        if not rows:
            return 0
        client = _new_client()
        try:
            _connect(client, settings, base)
            while rows:
                for row in rows:
                    sensor = row["sensor_id"]
                    if not re.fullmatch(r"[a-zA-Z0-9_.-]{1,48}", sensor):
                        raise ValueError("Invalid MQTT sensor identifier")
                    topic = f"{prefix}/bat/{sensor}/event"
                    if sensor not in seen:
                        uid = "bat_" + hashlib.sha256(topic.encode()).hexdigest()[:24]
                        _send(client, f"{discovery}/event/{uid}/config", {
                            "unique_id": uid, "name": f"{sensor} unverified bat activity",
                            "event_types": ["BatActivity"], "state_topic": topic, "qos": 1,
                        }, retain=True)
                        seen.add(sensor)
                    event = {key: row[key] for key in row.keys()
                             if key != "cursor" and row[key] is not None}
                    event.update(event_type="BatActivity", verified=False)
                    _send(client, topic, event, retain=False)
                    # A crash here may replay the same event_id. Never delete history.
                    with db:
                        db.execute("""UPDATE bat_activity SET published=1
                                      WHERE cursor=? AND event_id=? AND published=0""",
                                   (row["cursor"], row["event_id"]))
                    count += 1
                rows = db.execute(query).fetchall()
        finally:
            client.disconnect()
    return count
