#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Optional D5 receiver for notification-only bat activity. No waveform ingestion."""
import argparse
from contextlib import closing
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
from pathlib import Path
import re
import secrets
import sqlite3
import sys
from threading import Event, Thread

import receiver

ID = re.compile(r"[A-Za-z0-9_.-]{1,48}")
EXPORT = re.compile(r"/bat-activity\?after=(0|[1-9][0-9]{0,18})&limit=([1-9][0-9]{0,2})")
LIMIT = 100
SCHEMA = """CREATE TABLE IF NOT EXISTS bat_activity (
    cursor INTEGER PRIMARY KEY AUTOINCREMENT,
    sensor_id TEXT NOT NULL, sequence INTEGER NOT NULL,
    date TEXT NOT NULL, received_at TEXT NOT NULL, battery_voltage REAL,
    event_id TEXT NOT NULL UNIQUE, published INTEGER NOT NULL DEFAULT 0,
    UNIQUE(sensor_id,sequence))"""


def settings(path, *, extended=False):
    cfg = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=receiver.unique_keys)
    if not isinstance(cfg, dict) or set(cfg) - {"host", "port", "data_dir", "bat_sensors", "mqtt",
                                          "tank_sensors", "tank_mqtt", "trap_sensors", "gateway"}:
        raise ValueError("Unsupported receiver settings")
    if not isinstance(cfg["host"], str):
        raise ValueError("Use an IPv4 address string")
    host = ipaddress.IPv4Address(cfg["host"])
    if not any(host in ipaddress.ip_network(block) for block in
               ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
        raise ValueError("Use a private LAN address")
    port = cfg.get("port", 8771)
    sensors = cfg["bat_sensors"]
    if (type(port) is not int or not 1 <= port <= 65535 or
            not isinstance(sensors, list) or not all(isinstance(x, str) and ID.fullmatch(x) for x in sensors)
            or len(set(sensors)) != len(sensors) or not isinstance(cfg.get("mqtt", {}), dict)
            or not isinstance(cfg["data_dir"], str) or not cfg["data_dir"].strip()):
        raise ValueError("Invalid receiver settings")
    allowed = frozenset(sensors)
    traps = cfg.get("trap_sensors")
    if "trap_sensors" in cfg:
        if (not isinstance(traps, list) or not all(isinstance(x, str) and ID.fullmatch(x) for x in traps)
                or len(set(traps)) != len(traps) or allowed.intersection(traps)):
            raise ValueError("Invalid trap bindings")
        traps = frozenset(traps)
    if traps is None and ("tank_sensors" in cfg or "gateway" in cfg):
        traps = frozenset()
    tanks = {}
    if "tank_sensors" in cfg:
        import tank_history
        tanks = tank_history.settings(cfg["tank_sensors"], allowed | (traps or set()))
    publisher = cfg.get("tank_mqtt", {})
    if not isinstance(publisher, dict) or (publisher and not tanks):
        raise ValueError("Tank publisher needs tank bindings")
    health = {}
    if "gateway" in cfg:
        import gateway_health
        health = gateway_health.settings(cfg["gateway"])
        if health["id"] in allowed or health["id"] in tanks or health["id"] in (traps or ()):
            raise ValueError("Gateway needs a distinct identity")
    base = (path.parent / cfg["data_dir"], str(host), port, allowed, cfg.get("mqtt", {}))
    return base + (traps, tanks, publisher, health) if extended else base


def prepare(root):
    """Offline opt-in only. Never replace an existing identity or recreate a missing stream."""
    db_path = root / "events.sqlite3"
    read_key = root / "pull-token.txt"
    with closing(receiver.exclusive_receiver(root)):
        receiver.read_token(root)
        receiver.tls_context(receiver.active_tls(root))
        if read_key.exists() and not db_path.is_file():
            raise ValueError("Restore the original database first")
        with closing(sqlite3.connect(db_path)) as db:
            existing = {x[0] for x in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if {"bat_stream", "bat_activity"} & existing or read_key.exists():
                raise ValueError("Already prepared or incomplete. Do not overwrite.")
            with db:
                db.execute("BEGIN IMMEDIATE")
                db.execute("CREATE TABLE bat_stream (id INTEGER PRIMARY KEY CHECK(id=1), stream_id TEXT NOT NULL)")
                db.execute("INSERT INTO bat_stream VALUES (1,?)", (secrets.token_hex(16),))
                db.execute(SCHEMA)
                receiver.private_write(read_key, secrets.token_hex(32).encode("ascii"))


def stream_info(root):
    path = root / "events.sqlite3"
    token = (root / "pull-token.txt").read_bytes()
    if not re.fullmatch(b"[a-f0-9]{64}", token) or secrets.compare_digest(token, receiver.read_token(root)):
        raise ValueError("Export credentials unavailable")
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        row = db.execute("SELECT stream_id FROM bat_stream WHERE id=1").fetchone()
        db.execute("SELECT cursor, published FROM bat_activity LIMIT 0")
        if not row or not re.fullmatch("[a-f0-9]{32}", row[0]):
            raise ValueError("Restore the activity stream")
    return row[0], token


def validate_activity(obj):
    if not ({"event", "network", "date", "sensor_id", "sequence"} <= obj.keys() <=
            {"event", "network", "date", "sensor_id", "sequence", "battery_voltage"}):
        raise ValueError
    # Enforce the same ranges as the D5 while keeping this event separate from trap states.
    if obj["event"] != "BatActivity" or not isinstance(obj["date"], str):
        raise ValueError
    stamp = datetime.strptime(obj["date"], "%Y-%m-%dT%H:%M:%SZ")
    if not 2024 <= stamp.year <= 2037 or stamp.isoformat() + "Z" != obj["date"]:
        raise ValueError
    if (obj["network"] != "MeshCore" or not isinstance(obj["sensor_id"], str)
            or not ID.fullmatch(obj["sensor_id"]) or type(obj["sequence"]) is not int
            or not 1 <= obj["sequence"] <= 4294967295):
        raise ValueError
    if "battery_voltage" in obj:
        v = obj["battery_voltage"]
        if type(v) not in (int, float) or not 1 <= v <= 6 or round(v, 3) != v:
            raise ValueError


def save(database, allowed, body, *, traps=None, tanks=None, health=None):
    obj = json.loads(body.decode("ascii"), object_pairs_hook=receiver.unique_keys)
    if not isinstance(obj, dict):
        raise ValueError
    # Only the r12 gateway diagnostics may exceed the original message limit.
    if len(body) > 768 or (len(body) > 512 and (
            obj.get("event") != "GatewayHealth" or obj.get("fw") != "D5-01-r12")):
        raise ValueError
    sensor = obj.get("sensor_id")
    if not isinstance(sensor, str) or not ID.fullmatch(sensor):
        raise ValueError
    if obj.get("event") == "GatewayHealth":
        if not health or sensor != health["id"]:
            return 403, sensor, 0
        import gateway_health
        return gateway_health.save(database, health, obj)
    if health and sensor == health["id"]:
        return 403, sensor, 0
    if obj.get("event") == "TankReading":
        if not tanks or sensor not in tanks:
            return 403, sensor, 0
        import tank_history
        status, sensor, sequence = tank_history.save(database, tanks, obj)
        return status, sensor, f"{obj['boot']} {sequence}"
    if tanks and sensor in tanks:
        return 403, sensor, 0
    if obj.get("event") != "BatActivity":
        sensor, seq, date = receiver.validate(body)
        if sensor in allowed and (obj["event"] != "Heartbeat" or "status" in obj):
            raise ValueError
        if traps is not None and sensor not in allowed and sensor not in traps:
            return 403, sensor, seq
        return receiver.persist(database, sensor, seq, date, body), sensor, seq
    validate_activity(obj)
    sensor, seq = obj["sensor_id"], obj["sequence"]
    if sensor not in allowed:
        return 403, sensor, seq
    date, received = obj["date"], datetime.now(timezone.utc).isoformat()
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=rw", uri=True, timeout=3)) as db:
        db.execute("PRAGMA synchronous=FULL")
        with db:
            db.execute("BEGIN IMMEDIATE")
            prior = db.execute("SELECT body FROM events WHERE sensor_id=? AND sequence=?",
                               (sensor, seq)).fetchone()
            if prior:
                if prior[0] != body:
                    return 409, sensor, seq
                if not db.execute("SELECT 1 FROM bat_activity WHERE sensor_id=? AND sequence=?",
                                  (sensor, seq)).fetchone():
                    raise sqlite3.IntegrityError("Missing activity row")
                return 200, sensor, seq
            db.execute("INSERT INTO events(sensor_id,sequence,date,body,received_at) VALUES (?,?,?,?,?)",
                       (sensor, seq, date, body, received))
            db.execute("""INSERT INTO bat_activity
                       (sensor_id,sequence,date,received_at,battery_voltage,event_id) VALUES (?,?,?,?,?,?)""",
                       (sensor, seq, date, received, obj.get("battery_voltage"), f"{sensor}:{seq}"))
        return 201, sensor, seq


def page(database, stream, after, limit):
    if after < 0 or after > 2**63 - 1 or not 1 <= limit <= LIMIT:
        raise ValueError
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.row_factory = sqlite3.Row
        db.execute("BEGIN")
        high = db.execute("SELECT COALESCE(MAX(cursor),0) FROM bat_activity").fetchone()[0]
        rows = db.execute("""SELECT cursor,event_id,sensor_id,sequence,date,received_at,battery_voltage,
                           'BatActivity' AS event FROM bat_activity WHERE cursor>? ORDER BY cursor LIMIT ?""",
                          (after, limit + 1)).fetchall()
        return {"stream_id": stream, "high_water": high, "more": len(rows) > limit,
                "events": [dict(row) for row in rows[:limit]]}


class BatHandler(receiver.EventHandler):
    def authorised(self, expected):
        supplied = self.headers.get_all("Authorization", [])
        return len(supplied) == 1 and secrets.compare_digest(supplied[0].encode(), expected)

    def do_GET(self):
        match = EXPORT.fullmatch(self.path)
        if not match:
            return self.reply(404)
        if not self.authorised(self.server.pull_auth):
            return self.reply(401)
        try:
            data = page(self.server.database, self.server.stream, *map(int, match.groups()))
        except ValueError:
            return self.reply(400)
        except sqlite3.Error:
            return self.reply(503)
        raw = json.dumps(data, separators=(",", ":")).encode("ascii")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(raw)

    def do_POST(self):
        if self.path != "/mesh-event":
            return super().do_POST()  # includes the existing authenticated endpoint proof
        sizes = self.headers.get_all("Content-Length", [])
        if ("Transfer-Encoding" in self.headers or len(sizes) != 1 or
                not re.fullmatch(r"[1-9][0-9]{0,2}", sizes[0]) or int(sizes[0]) > 768):
            return self.reply(400)
        length = int(sizes[0])
        body = self.rfile.read(length)
        if len(body) != length:
            return self.reply(400)
        if not self.authorised(self.server.auth):
            return self.reply(401)
        if len(self.headers.get_all("Content-Type", [])) != 1 or self.headers.get_content_type() != "application/json":
            return self.reply(415)
        try:
            status, sensor, seq = save(self.server.database, self.server.allowed, body,
                                       traps=self.server.traps, tanks=self.server.tanks, health=self.server.health)
        except (ValueError, TypeError, OverflowError):
            return self.reply(400)
        except sqlite3.Error:
            return self.reply(503)
        if status not in (200, 201):
            return self.reply(status)
        self.reply(status, f"STORED {sensor} {seq}".encode("ascii"))


class BatReceiver(receiver.Receiver):
    def __init__(self, root, host, port, allowed, *, traps=None, tanks=None, health=None):
        self.traps, self.tanks, self.health = traps, tanks, health
        self.allowed = allowed
        self.stream, secret = stream_info(root)
        self.pull_auth = b"Bearer " + secret
        super().__init__(root, host, port)
        try:
            if tanks:
                import tank_history
                tank_history.prepare(self.database)
            if health:
                import gateway_health
                gateway_health.prepare(self.database, health)
        except Exception:
            self.server_close()
            raise
        self.RequestHandlerClass = BatHandler


def publish_loop(database, mqtt, base, stop):
    from bat_mqtt import publish_pending
    retry = 2
    while not stop.is_set():
        try:
            count = publish_pending(database, mqtt, base)
            retry = 2
            stop.wait(0.25 if count else 5)
        except Exception:
            print("MQTT unavailable. Unconfirmed events remain on disk.", file=sys.stderr, flush=True)
            stop.wait(retry)
            retry = min(300, retry * 2)


def run(config, action):
    root, host, port, allowed, mqtt, traps, tanks, publisher, health = settings(config, extended=True)
    if action == "init":
        receiver.setup(root, host)
    if action == "enable" and not (root / "events.sqlite3").is_file():
        raise ValueError("Restore the original event database first")
    if action in ("init", "enable"):
        prepare(root)
        print("Private stream prepared. Keep the entire data directory backed up.")
        return
    if action == "rotate":
        receiver.change_tls(root, host)
        print("New TLS certificate selected. Verify the new endpoint on R1.")
        return
    if action == "rollback":
        receiver.change_tls(root)
        print("Restored previous certificate. Match its original address before serving.")
        return
    stop = Event()
    with BatReceiver(root, host, port, allowed, traps=traps, tanks=tanks, health=health) as server:
        fingerprint = hashlib.sha256(server.ca_pem).hexdigest()[:16]
        print(f"HTTPS receiver {host}:{port}, CA {fingerprint}, {len(allowed)} bat bindings", flush=True)
        workers = []

        def launch(fn, *args):
            worker = Thread(target=fn, args=(server.database, *args, config.parent, stop), daemon=True)
            worker.start()
            workers.append(worker)

        try:
            if mqtt:
                launch(publish_loop, mqtt)
            if publisher:
                import tank_history
                launch(tank_history.publish_loop, tanks, publisher)
            if health:
                import gateway_health
                launch(gateway_health.monitor, health)
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            stop.set()
            for worker in workers:
                worker.join(timeout=12)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", choices=("init", "enable", "serve", "rotate", "rollback"))
    p.add_argument("--config", type=Path, required=True)
    opts = p.parse_args()
    try:
        run(opts.config.resolve(), opts.action)
    except (OSError, sqlite3.Error, ValueError, TypeError, KeyError):
        sys.exit("Check private configuration, data directory, local address and exclusive access. No automatic reset.")
