# SPDX-License-Identifier: GPL-3.0-only
"""TankMeter TM1 history and latest-only Home Assistant state. See TANK_HISTORY.md."""
import argparse
from contextlib import closing
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import sqlite3
import sys
import time

import bat_mqtt

ID = re.compile(r"[A-Za-z0-9_.-]{1,48}")
MAX_AGE = 120
FIELDS = {"sensor_id", "boot", "sequence", "event", "network", "date", "mv", "depth_mm", "status"}


def settings(raw, allowed):
    """Require explicit outlet and overflow heights above each probe in millimetres."""
    if not isinstance(raw, dict):
        raise ValueError("Invalid tank_sensors")
    tanks = {}
    for sensor, cfg in raw.items():
        if (not isinstance(sensor, str) or not ID.fullmatch(sensor) or sensor in allowed
                or not isinstance(cfg, dict)
                or not {"empty_mm", "full_mm"} <= cfg.keys() <= {"empty_mm", "full_mm", "interval_minutes"}):
            raise ValueError("Check tank registration and roles")
        empty, full, minutes = cfg["empty_mm"], cfg["full_mm"], cfg.get("interval_minutes", 15)
        if (any(type(n) is not int for n in (empty, full, minutes))
                or not 0 <= empty < full <= 5000 or not 10 <= minutes <= 1440):
            raise ValueError("Check tank calibration and interval")
        tanks[sensor] = dict(cfg, interval_minutes=minutes)
    return tanks


def _connect(database, mode="rw"):
    db = sqlite3.connect(database.resolve().as_uri() + "?mode=" + mode, uri=True, timeout=3)
    db.row_factory = sqlite3.Row
    return db


def prepare(database):
    """Extend only an existing receiver database. Never replace it or reuse the BA1 cursor."""
    with closing(_connect(database)) as db, db:
        db.execute("BEGIN IMMEDIATE")
        db.execute("""CREATE TABLE IF NOT EXISTS tank_readings (
            cursor INTEGER PRIMARY KEY, sensor_id TEXT NOT NULL, boot TEXT NOT NULL,
            sequence INTEGER NOT NULL, gateway_at INTEGER NOT NULL, received_at INTEGER NOT NULL,
            mv INTEGER NOT NULL, status TEXT NOT NULL, depth_mm INTEGER, level_tenths INTEGER,
            empty_mm INTEGER NOT NULL, full_mm INTEGER NOT NULL, delivery TEXT NOT NULL,
            retry_at INTEGER NOT NULL DEFAULT 0, UNIQUE(sensor_id, boot, sequence))""")
        db.execute("CREATE INDEX IF NOT EXISTS tank_history ON tank_readings(sensor_id, cursor)")
        db.execute("""CREATE UNIQUE INDEX IF NOT EXISTS tank_latest ON tank_readings(sensor_id)
                      WHERE delivery='pending'""")


def _validate(obj):
    # Match TankMeter 0.2 gateway/TankPayload.h. The nRF has no trusted capture clock.
    if (not isinstance(obj, dict) or obj.keys() != FIELDS or obj["network"] != "MeshCore"
            or obj["event"] != "TankReading" or not isinstance(obj["sensor_id"], str)
            or not ID.fullmatch(obj["sensor_id"]) or not isinstance(obj["boot"], str)
            or not re.fullmatch("[0-9A-F]{8}", obj["boot"]) or not isinstance(obj["date"], str)
            or any(type(obj[key]) is not int for key in ("sequence", "mv", "depth_mm"))
            or not 1 <= obj["sequence"] <= 4294967295 or not 0 <= obj["mv"] <= 3000):
        raise ValueError
    if obj["status"] == "ok":
        if not 0 <= obj["depth_mm"] <= 5000 or not 420 <= obj["mv"] <= 2520:
            raise ValueError
    elif obj["status"] not in ("low", "high", "unstable", "config") or obj["depth_mm"] != -1:
        raise ValueError
    stamp = datetime.strptime(obj["date"], "%Y-%m-%dT%H:%M:%SZ")
    if not 2024 <= stamp.year <= 2037 or stamp.isoformat() + "Z" != obj["date"]:
        raise ValueError
    return int(stamp.replace(tzinfo=timezone.utc).timestamp())


def save(database, tanks, obj):
    """Commit one authenticated observation. A duplicate never extends the freshness window."""
    gateway = _validate(obj)
    sensor, boot, seq = obj["sensor_id"], obj["boot"], obj["sequence"]
    if sensor not in tanks:
        return 403, sensor, seq
    cfg = tanks[sensor]
    empty, full = cfg["empty_mm"], cfg["full_mm"]
    depth, level = None, None
    if obj["status"] == "ok":
        depth = obj["depth_mm"]
        span = full - empty
        level = (min(span, max(0, depth - empty)) * 1000 + span // 2) // span
    with closing(_connect(database)) as db, db:
        db.execute("PRAGMA synchronous=FULL")
        db.execute("BEGIN IMMEDIATE")
        prior = db.execute("""SELECT gateway_at,mv,status,depth_mm FROM tank_readings
                              WHERE sensor_id=? AND boot=? AND sequence=?""", (sensor, boot, seq)).fetchone()
        if prior:
            same = tuple(prior) == (gateway, obj["mv"], obj["status"], depth)
            return (200 if same else 409), sensor, seq
        now = int(time.time())
        if gateway > now:
            raise ValueError("Untrusted gateway time")
        last = db.execute("""SELECT boot,sequence,gateway_at FROM tank_readings WHERE sensor_id=?
                             ORDER BY cursor DESC LIMIT 1""", (sensor,)).fetchone()
        if last:
            if (gateway <= last["gateway_at"] or (boot == last["boot"] and seq <= last["sequence"])
                    or (boot != last["boot"] and db.execute(
                        "SELECT 1 FROM tank_readings WHERE sensor_id=? AND boot=? LIMIT 1",
                        (sensor, boot)).fetchone())):
                return 409, sensor, seq
        db.execute("""UPDATE tank_readings SET delivery='superseded'
                      WHERE sensor_id=? AND delivery='pending'""", (sensor,))
        db.execute("""INSERT INTO tank_readings
                      (sensor_id,boot,sequence,gateway_at,received_at,mv,status,depth_mm,level_tenths,
                       empty_mm,full_mm,delivery) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)""",
                   (sensor, boot, seq, gateway, now, obj["mv"], obj["status"], depth, level, empty, full,
                    "pending" if now - gateway < MAX_AGE else "expired"))
    return 201, sensor, seq


def _iso(epoch):
    return datetime.fromtimestamp(epoch, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _state(row):
    tenths = row["level_tenths"]
    return dict(boot=row["boot"], seq=row["sequence"], date=_iso(row["gateway_at"]), mv=row["mv"],
                depth_mm=row["depth_mm"], level_pct=None if tenths is None else tenths / 10,
                status=row["status"])


def history(database, sensor, after=0, limit=1000):
    """Read original observations with the calibration used at ingestion, even without MQTT."""
    if not ID.fullmatch(sensor) or not 0 <= after < 2**63 or not 1 <= limit <= 10000:
        raise ValueError
    with closing(_connect(database, mode="ro")) as db:
        return [dict(_state(r), cursor=r["cursor"], sensor_id=sensor, received_at=_iso(r["received_at"]),
                     empty_mm=r["empty_mm"], full_mm=r["full_mm"], delivery=r["delivery"])
                for r in db.execute("""SELECT * FROM tank_readings WHERE sensor_id=? AND cursor>?
                                       ORDER BY cursor LIMIT ?""", (sensor, after, limit))]


def discovery(sensor, cfg, mqtt):
    prefix = mqtt.get("topic_prefix", "meshcore")
    root = mqtt.get("discovery_prefix", "homeassistant")
    if not ID.fullmatch(sensor) or not all(re.fullmatch(r"[\w.-]+(?:/[\w.-]+)*", n, re.ASCII)
                                           for n in (prefix, root)):
        raise ValueError("Invalid MQTT topic")
    topic = f"{prefix}/tank/{sensor}/state"
    uid = "tank_" + hashlib.sha256(topic.encode()).hexdigest()[:24]
    components = {}
    for field, name, unit, device_class in (
        ("depth_mm", "Water depth", "mm", "distance"),
        ("level_pct", "Usable height", "%", None),
        ("mv", "Probe signal", "mV", "voltage"),
        ("status", "Probe status", None, None),
    ):
        component = dict(platform="sensor", name=name, unique_id=f"{uid}_{field}",
                         value_template="{{ value_json." + field + " }}",
                         expire_after=3 * 60 * cfg["interval_minutes"])
        if unit:
            component.update(unit_of_measurement=unit, state_class="measurement")
        if device_class:
            component["device_class"] = device_class
        if field in ("mv", "status"):
            component["entity_category"] = "diagnostic"
        components[field] = component
    return f"{root}/device/{uid}/config", {
        "device": {"identifiers": [uid], "name": sensor, "model": "TankMeter TM1"},
        "origin": {"name": "MeshCore tank receiver"}, "state_topic": topic,
        "qos": 1, "components": components,
    }


def publish_pending(database, tanks, mqtt, base):
    """Single tank worker. No network operation holds a SQLite transaction open."""
    count = 0
    with closing(_connect(database)) as db:
        now = int(time.time())
        with db:
            db.execute("""UPDATE tank_readings SET delivery='expired' WHERE delivery='pending'
                          AND (gateway_at<=? OR received_at>?)""", (now - MAX_AGE, now))
        rows = db.execute("""SELECT * FROM tank_readings WHERE delivery='pending' AND retry_at<=?
                             ORDER BY retry_at,cursor LIMIT 64""", (now,)).fetchall()
        if not rows:
            return 0
        client = bat_mqtt._new_client()
        try:
            bat_mqtt._connect(client, mqtt, base)
            for row in rows:
                sensor, cursor = row["sensor_id"], row["cursor"]
                cfg = tanks.get(sensor)
                if not cfg or (cfg["empty_mm"], cfg["full_mm"]) != (row["empty_mm"], row["full_mm"]):
                    with db:
                        db.execute("""UPDATE tank_readings SET delivery='retired'
                                      WHERE cursor=? AND delivery='pending'""", (cursor,))
                    continue
                topic, payload = discovery(sensor, cfg, mqtt)
                try:
                    bat_mqtt._send(client, topic, payload, retain=True)
                    # A new report may have arrived during discovery. Recheck before sending state.
                    if not db.execute("""SELECT 1 FROM tank_readings WHERE cursor=?
                                         AND delivery='pending'""", (cursor,)).fetchone():
                        continue
                    now = int(time.time())
                    remaining = row["gateway_at"] + MAX_AGE - now
                    if now < row["received_at"] or remaining <= 0:
                        with db:
                            db.execute("""UPDATE tank_readings SET delivery='expired'
                                          WHERE cursor=? AND delivery='pending'""", (cursor,))
                        continue
                    bat_mqtt._send(client, payload["state_topic"], _state(row),
                                   retain=False, expiry_seconds=remaining)
                except (ConnectionError, TimeoutError, OSError):
                    # The next pass can serve the other tanks even if one ACL keeps failing.
                    with db:
                        db.execute("""UPDATE tank_readings SET retry_at=?
                                      WHERE cursor=? AND delivery='pending'""", (int(time.time()) + 5, cursor))
                    raise
                with db:
                    db.execute("""UPDATE tank_readings SET delivery='published'
                                  WHERE cursor=? AND delivery='pending'""", (cursor,))
                count += 1
        finally:
            client.disconnect()
    return count


def publish_loop(database, tanks, mqtt, base, stop):
    retry = 2
    while not stop.is_set():
        try:
            count = publish_pending(database, tanks, mqtt, base)
            retry = 2
            stop.wait(0.25 if count else 5)
        except Exception:
            print("Tank MQTT unavailable. Retaining history and expiring old state.", file=sys.stderr, flush=True)
            stop.wait(retry)
            retry = min(20, retry * 2)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Read local tank observations as JSON lines")
    parser.add_argument("database", type=Path)
    parser.add_argument("sensor")
    parser.add_argument("--after", type=int, default=0)
    parser.add_argument("--limit", type=int, default=1000)
    args = parser.parse_args()
    for reading in history(args.database, args.sensor, args.after, args.limit):
        print(json.dumps(reading, separators=(",", ":")))
