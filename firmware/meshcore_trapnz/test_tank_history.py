# SPDX-License-Identifier: GPL-3.0-only
"""Isolated SQLite and MQTT v5 tests. No hardware or external services."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bat_mqtt
import bat_receiver
import tank_history as tank
from test_bat_mqtt import Broker


class TankBroker(Broker):
    def __init__(self, reasons=(), on_config=None):
        super().__init__(reasons)
        self.on_config = on_config
        self.lifetimes = []

    def publish(self, topic, data, qos, retain, properties=None):
        self.lifetimes.append(properties.MessageExpiryInterval if properties else None)
        if retain and self.on_config:
            self.on_config()
        return super().publish(topic, data, qos, retain)


class TankTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.db = self.base / "events.sqlite3"
        self.db.touch()
        tank.prepare(self.db)
        self.tanks = tank.settings({
            "tank01": {"empty_mm": 0, "full_mm": 3000},
            "tank02": {"empty_mm": 200, "full_mm": 2600, "interval_minutes": 30}
        }, {"bat01"})
        self.now = 1798700100
        self.enterContext(patch.object(tank, "time", SimpleNamespace(time=lambda: self.now)))

    def report(self, **changes):
        row = dict(event="TankReading", network="MeshCore", sensor_id="tank01", boot="B0010001",
                   sequence=3, date=tank._iso(self.now), mv=1056, depth_mm=1500, status="ok")
        return dict(row, **changes)

    def save(self, **changes):
        return tank.save(self.db, self.tanks, self.report(**changes))[0]

    def publish(self, broker):
        expiry = lambda n: SimpleNamespace(MessageExpiryInterval=n)
        with patch.object(bat_mqtt, "_new_client", return_value=broker), patch.object(bat_mqtt, "_expiry", expiry):
            return tank.publish_pending(self.db, self.tanks, {"host": "broker.invalid"}, self.base)

    def test_config_and_calibration(self):
        for raw in (None, [], {"bat01": self.tanks["tank01"]}, {"t/#": self.tanks["tank01"]},
                    {"a": {"empty_mm": 0}}, {"a": {"empty_mm": 9, "full_mm": 9}},
                    {"a": {"empty_mm": False, "full_mm": 3000}},
                    {"a": {"empty_mm": 0, "full_mm": 3000, "interval_minutes": 9}}):
            with self.assertRaises(ValueError):
                tank.settings(raw, {"bat01"})
        for seq, (depth, pct) in enumerate(((0, 0), (200, 0), (1400, 50), (1402, 50.1), (4990, 100)), 1):
            self.now += 1
            self.assertEqual(self.save(sequence=seq, sensor_id="tank02", depth_mm=depth), 201)
            self.assertEqual(tank.history(self.db, "tank02")[-1]["level_pct"], pct)

    def test_wire_and_roles(self):
        for change in (dict(boot="bad00bad"), dict(mv=419), dict(mv=2521), dict(depth_mm=5001),
                       dict(depth_mm=-1), dict(status="low"), dict(status="other", depth_mm=-1),
                       dict(mv=3001, depth_mm=-1, status="high"), dict(status="ok", depth_mm=None),
                       dict(sequence=True), dict(sequence=0), dict(sequence=2**32), dict(depth_mm=1.0),
                       dict(date=tank._iso(self.now+1)), dict(date="2026-02-29T00:00:00Z"),
                       dict(voltage=12), dict(network="other"), dict(event="Heartbeat")):
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.save(**change)
        self.assertEqual(self.save(sensor_id="unknown"), 403)
        self.assertEqual(tank.history(self.db, "tank01"), [])

        def post(**changes):
            return bat_receiver.save(self.db, {"bat01"}, json.dumps(self.report(**changes)).encode(),
                                     tanks=self.tanks)
        self.assertEqual(post(), (201, "tank01", "B0010001 3"))
        self.assertEqual(post(sensor_id="bat01")[0], 403)
        self.assertEqual(post(event="Sprung")[0], 403)

    def test_lost_receipt_and_reboot(self):
        self.assertEqual(self.save(), 201)
        original = self.report()
        self.now += 15
        tank.prepare(self.db)
        self.assertEqual(tank.save(self.db, self.tanks, original)[0], 200)
        self.assertEqual(self.save(), 409)  # rewritten time on an existing ID
        self.assertEqual(self.save(mv=520, date=original["date"]), 409)
        self.assertEqual(self.save(sequence=2), 409)
        self.assertEqual(self.save(sequence=4, date=original["date"]), 409)
        self.assertEqual(self.save(boot="DEADBEEF", sequence=1), 201)
        self.now += 15
        self.assertEqual(self.save(sequence=4), 409)  # retired boot
        self.assertEqual(tank.save(self.db, self.tanks, original)[0], 200)
        rows = tank.history(self.db, "tank01")
        self.assertEqual([r["delivery"] for r in rows], ["superseded", "pending"])
        self.assertEqual(tank.history(self.db, "tank01", rows[0]["cursor"], 1), rows[1:])
        self.assertEqual(rows[0]["received_at"], original["date"])

    def test_history_independent_of_latest_state_and_faults(self):
        self.assertEqual(self.save(), 201)
        for seq, status in enumerate(("high", "unstable", "config", "low"), 4):
            self.now += 60
            self.assertEqual(self.save(sequence=seq, depth_mm=-1, mv=0, status=status), 201)
        broker = TankBroker()
        self.assertEqual(self.publish(broker), 1)
        self.assertEqual(broker.sent[1][1]["status"], "low")
        self.assertIsNone(broker.sent[1][1]["depth_mm"])
        self.assertIsNone(broker.sent[1][1]["level_pct"])
        rows = tank.history(self.db, "tank01")
        self.assertEqual(len(rows), 5)
        self.assertEqual(rows[0]["level_pct"], 50)
        self.assertTrue(all(r["level_pct"] is None for r in rows[1:]))

    def test_ha_live_only_and_statistics(self):
        self.assertEqual(self.save(), 201)
        self.assertEqual(self.save(sensor_id="tank02"), 201)
        self.now += 17
        broker = TankBroker()
        self.assertEqual(self.publish(broker), 2)
        self.assertEqual(broker.lifetimes, [None, 103, None, 103])
        first, state, second, other = broker.sent
        self.assertTrue(first[0].startswith("homeassistant/device/tank_"))
        self.assertNotEqual(first[0], second[0])
        self.assertEqual([r[3] for r in broker.sent], [True, False, True, False])
        self.assertEqual(first[1]["state_topic"], state[0])
        self.assertEqual((state[0], state[2]), ("meshcore/tank/tank01/state", 1))
        self.assertEqual(other[0], "meshcore/tank/tank02/state")
        parts = first[1]["components"]
        for key in ("depth_mm", "level_pct", "mv"):
            self.assertEqual(parts[key]["state_class"], "measurement")
            self.assertEqual(parts[key]["expire_after"], 2700)
        self.assertNotIn("state_class", parts["status"])
        self.assertEqual(second[1]["components"]["status"]["expire_after"], 5400)
        self.assertEqual(self.publish(broker), 0)

    def test_one_failed_tank_does_not_block_other(self):
        self.save()
        self.save(sensor_id="tank02")
        with self.assertRaises(ConnectionError):
            self.publish(TankBroker([0, 135]))
        next_try = TankBroker()
        self.assertEqual(self.publish(next_try), 1)
        self.assertEqual(next_try.sent[1][0], "meshcore/tank/tank02/state")
        self.now += 6
        with self.assertRaises(ConnectionError):
            self.publish(TankBroker([0, None]))
        self.now += 6
        self.assertEqual(self.publish(TankBroker()), 1)
        self.assertEqual(len(tank.history(self.db, "tank01")), 1)

    def test_expired_or_uncertain_clock_never_goes_live(self):
        self.assertEqual(self.save(date=tank._iso(self.now - 120)), 201)
        self.assertEqual(self.publish(TankBroker()), 0)
        self.assertEqual(self.save(sequence=4), 201)
        self.now -= 1
        self.assertEqual(self.publish(TankBroker()), 0)
        self.now += 10
        self.assertEqual(self.save(sequence=5), 201)
        delayed = TankBroker(on_config=lambda: setattr(self, "now", self.now + 120))
        self.assertEqual(self.publish(delayed), 0)
        self.assertEqual(len(delayed.sent), 1)
        self.assertTrue(all(r["delivery"] == "expired" for r in tank.history(self.db, "tank01")))

    def test_new_sample_during_discovery(self):
        self.save()
        self.now += 60
        slow = TankBroker(on_config=lambda: self.save(sequence=4))
        self.assertEqual(self.publish(slow), 0)
        self.assertEqual(len(slow.sent), 1)
        next_try = TankBroker()
        self.assertEqual(self.publish(next_try), 1)
        self.assertEqual(next_try.sent[1][1]["seq"], 4)

    def test_rollback_on_storage_failure(self):
        self.save()
        with closing(sqlite3.connect(self.db)) as db:
            db.execute("""CREATE TRIGGER fail_write BEFORE INSERT ON tank_readings
                          BEGIN SELECT RAISE(ABORT,'simulated'); END""")
        self.now += 60
        with self.assertRaises(sqlite3.IntegrityError):
            self.save(sequence=4)
        self.assertEqual([r["delivery"] for r in tank.history(self.db, "tank01")], ["pending"])
        with self.assertRaises(sqlite3.OperationalError):
            tank.prepare(self.base / "missing.sqlite3")


if __name__ == "__main__":
    unittest.main()
