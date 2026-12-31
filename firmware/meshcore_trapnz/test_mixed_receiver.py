# SPDX-License-Identifier: GPL-3.0-only
"""Real loopback HTTPS and SQLite, isolated clock and simulated MQTT v5 broker."""
from contextlib import closing
from datetime import datetime, timezone
import json
import sqlite3
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bat_mqtt
import bat_receiver
import gateway_health
import tank_history
import test_bat_receiver as fixture
from test_bat_mqtt import Broker


def wire(obj):
    return json.dumps(obj, separators=(",", ":")).encode("ascii")


class MixedHTTPS(fixture.BatTests):
    """Also repeat the original five compatibility checks with every role enabled."""

    def setUp(self):
        self.now = 1798700100
        clock = SimpleNamespace(time=lambda: self.now, monotonic=time.monotonic)
        for module in (tank_history, gateway_health, bat_mqtt):
            self.enterContext(patch.object(module, "time", clock))

        class ReceiverClock(datetime):
            @classmethod
            def now(cls, tz=None):
                return cls.fromtimestamp(self.now, tz)

        self.enterContext(patch.object(bat_receiver, "datetime", ReceiverClock))
        self.mqtt = {"host": "broker.invalid"}
        self.options = {
            "host": "192.168.1.20", "data_dir": "private", "bat_sensors": ["demo-bat01"],
            "trap_sensors": ["trap01"], "tank_sensors": {"tank01": {"empty_mm": 0, "full_mm": 3000}},
            "gateway": {"id": "gw01", "mqtt": self.mqtt}, "tank_mqtt": self.mqtt,
        }
        super().setUp()

    def start(self):
        # Reopen the same directory and trust anchor on each restart. Only bind loopback.
        self.config.write_bytes(wire(self.options))
        _, _, _, allowed, _, traps, self.tanks, _, self.health = bat_receiver.settings(
            self.config, extended=True)
        self.server = bat_receiver.BatReceiver(self.root, fixture.HOST, 0, allowed,
                                               traps=traps, tanks=self.tanks, health=self.health)
        self.thread = threading.Thread(target=self.server.serve_forever, args=(0.02,))
        self.thread.start()

    def observation(self, sensor, event, seq=13, **fields):
        date = datetime.fromtimestamp(self.now, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        return dict(sensor_id=sensor, sequence=seq, network="MeshCore", event=event, date=date, **fields)

    def checkin(self, **changes):
        obj = dict(sensor_id="gw01", network="MeshCore", event="GatewayHealth",
                   sequence=self.now, interval=3600, queued=75, capacity=100, mv=3820,
                   power="normal", io=0, blocked=0)
        return dict(obj, **changes)

    def messages(self):
        return [
            (self.observation("trap01", "Sprung", status="Sprung"), b"STORED trap01 13"),
            (self.observation("demo-bat01", "BatActivity"), b"STORED demo-bat01 13"),
            (self.observation("tank01", "TankReading", boot="B0010001", mv=1056, depth_mm=1500,
                              status="ok"), b"STORED tank01 B0010001 13"),
            (self.checkin(), f"STORED gw01 {self.now}".encode("ascii")),
        ]

    def watch(self):
        return gateway_health.snapshot(self.db, self.health)

    def test_mixed_receipts_and_morning_pull(self):
        sent = self.messages()
        for report, receipt in sent:
            self.assertEqual(self.post(wire(report)), (201, receipt))
        self.assertEqual(self.watch()["pressure"], "warning")
        self.stop()
        self.now += 15
        self.start()
        for report, receipt in sent:
            self.assertEqual(self.post(wire(report)), (200, receipt))
        self.assertEqual(self.watch()["age_seconds"], 15)
        self.assertEqual(len(tank_history.history(self.db, "tank01")), 1)
        with closing(sqlite3.connect(self.db)) as db:
            events = db.execute("SELECT sensor_id,sequence FROM events ORDER BY sensor_id,sequence").fetchall()
            self.assertEqual(events, [("demo-bat01", 13), ("trap01", 12), ("trap01", 13)])
        self.assertEqual([self.pull(), self.pull()], [1, 0])
        self.assertEqual([r["event_id"] for r in self.rows()], ["demo-bat01:13"])
        for (report, _), change in zip(sent, ({"battery_voltage": 3.6}, {"battery_voltage": 3.8},
                                               {"depth_mm": 1599}, {"queued": 2})):
            status, reply = self.post(wire(dict(report, **change)))
            self.assertEqual(status, 409)
            self.assertNotIn(b"STORED", reply)

    def test_wrong_roles_cannot_create_rows(self):
        for report, _ in self.messages():
            self.assertEqual(self.request(wire(report), self.read_key)[0], 401)
            for station in ("gw01", "tank01", "demo-bat01", "trap01", "other"):
                if station == report["sensor_id"]:
                    continue
                with self.subTest(station=station, event=report["event"]):
                    code, reply = self.post(wire(dict(report, sensor_id=station)))
                    self.assertIn(code, (400, 403))
                    self.assertNotIn(b"STORED", reply)
        self.assertEqual(self.watch()["contact"], "awaiting_first_contact")
        self.assertEqual(tank_history.history(self.db, "tank01"), [])
        self.assertEqual(self.pull(), 0)
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM events").fetchone()[0], 1)

    def test_overlapping_registration_rejected(self):
        for conflict in ({"trap_sensors": ["demo-bat01"]}, {"trap_sensors": ["tank01"]},
                         {"bat_sensors": ["tank01"]}, {"gateway": {"id": "tank01"}},
                         {"gateway": {"id": "demo-bat01"}}, {"gateway": {"id": "trap01"}}):
            self.config.write_bytes(wire(dict(self.options, **conflict)))
            with self.subTest(conflict=conflict), self.assertRaises(ValueError):
                bat_receiver.settings(self.config, extended=True)

    def test_stale_checkin_never_clears_missing_contact(self):
        self.assertEqual(self.watch()["contact"], "awaiting_first_contact")
        self.now += 8100
        self.stop()
        self.start()
        self.assertEqual(self.watch()["contact"], "missing")
        first = self.checkin(queued=90, power="critical", io=1, blocked=2)
        self.assertEqual(self.post(wire(first))[0], 201)
        self.assertEqual(self.watch()["pressure"], "critical")
        self.assertEqual(self.watch()["contact"], "online")
        self.now += 8099
        self.assertEqual(self.watch()["contact"], "online")
        self.now += 1
        self.assertEqual(self.watch()["contact"], "missing")
        self.stop()
        self.start()
        self.assertEqual(self.post(wire(first))[0], 200)
        for offset in (-121, 31):
            self.assertEqual(self.post(wire(self.checkin(sequence=self.now + offset)))[0], 409)
        self.assertEqual(self.post(wire(self.observation("trap01", "Heartbeat")))[0], 201)
        self.assertEqual(self.watch()["contact"], "missing")
        self.now += 13500
        self.assertEqual(self.watch()["contact"], "extended_outage")
        self.assertEqual(self.post(wire(self.checkin(interval=21600, queued=0)))[0], 201)
        self.assertEqual(self.watch()["pressure"], "ok")
        self.now += 21600
        self.assertEqual(self.watch()["contact"], "online")
        self.now += 22500
        self.assertEqual(self.watch()["contact"], "missing")

    def test_disconnected_broker_cannot_revive_expired_state(self):
        for report, _ in self.messages():
            self.assertEqual(self.post(wire(report))[0], 201)
        self.now += 301
        with patch.object(bat_mqtt, "_new_client", side_effect=AssertionError("stale publish")):
            self.assertEqual(bat_mqtt.publish_pending(self.db, self.mqtt, self.base), 0)
            self.assertEqual(tank_history.publish_pending(self.db, self.tanks, self.mqtt, self.base), 0)
        self.assertEqual(tank_history.history(self.db, "tank01")[0]["delivery"], "expired")
        self.assertEqual(self.pull(), 1)
        for report, _ in self.messages()[1:3]:
            self.assertEqual(self.post(wire(dict(report, sequence=14)))[0], 201)
        bat, tank, watch = Broker(), Broker(), Broker()
        expiry = lambda seconds: SimpleNamespace(MessageExpiryInterval=seconds)
        with patch.object(bat_mqtt, "_new_client", side_effect=[bat, tank, watch]), \
                patch.object(bat_mqtt, "_expiry", expiry):
            self.assertEqual(bat_mqtt.publish_pending(self.db, self.mqtt, self.base), 1)
            self.assertEqual(tank_history.publish_pending(self.db, self.tanks, self.mqtt, self.base), 1)
            gateway_health.publish(self.health, self.base, self.watch())
        for client in (bat, tank, watch):
            self.assertEqual([msg[3] for msg in client.sent], [True, False])
        self.assertEqual(bat.sent[-1][1]["event_id"], "demo-bat01:14")
        self.assertEqual(tank.sent[-1][1]["seq"], 14)
        self.assertEqual(watch.sent[-1][1]["age_seconds"], 301)
        self.assertEqual([self.pull(), self.pull()], [1, 0])


if __name__ == "__main__":
    unittest.main()
