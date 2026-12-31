# SPDX-License-Identifier: GPL-3.0-only
"""Local MQTT v5 simulation. No broker, radio, or Paho installation required."""
from contextlib import closing
from datetime import datetime, timezone
import json
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bat_mqtt
import bat_receiver


class Broker:
    """Deliver CONNACK and PUBACK via loop(), as the Paho v2 callbacks do."""
    def __init__(self, reasons=(), connack=0):
        self.reasons = iter(reasons)
        self.connack = connack
        self.sent = []
        self.expiry = []
        self.closed = False

    def tls_set(self, ca_certs):
        self.ca = ca_certs

    def username_pw_set(self, username, password):
        self.credentials = (username, password)

    def connect(self, host, port):
        self.address = host, port
        self.pending = lambda: self.on_connect(self, None, None, SimpleNamespace(value=self.connack), None)
        return 0

    def publish(self, topic, data, qos, retain, properties=None):
        self.sent.append((topic, json.loads(data), qos, retain))
        self.expiry.append(getattr(properties, "MessageExpiryInterval", None))
        mid = len(self.sent)
        rc = next(self.reasons, 0)
        self.pending = lambda: self.on_publish(self, None, mid, SimpleNamespace(value=rc), None)
        if rc is None:  # Drop the connection without a PUBACK
            self.pending = None
        return SimpleNamespace(mid=mid, rc=0)

    def loop(self, timeout):
        if self.pending is None:
            return 1
        self.pending()
        return 0

    def disconnect(self):
        self.closed = True


class BatMqttTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.db = self.root / "events.sqlite3"
        self.settings = {"host": "broker.invalid"}
        self.now = int(datetime(2026, 9, 1, 1, 2, 18, tzinfo=timezone.utc).timestamp())
        self.clock = patch.object(bat_mqtt.time, "time", side_effect=lambda: self.now)
        self.clock.start()
        self.addCleanup(self.clock.stop)
        expiry = patch.object(bat_mqtt, "_expiry",
                              side_effect=lambda s: SimpleNamespace(MessageExpiryInterval=s))
        expiry.start()
        self.addCleanup(expiry.stop)
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("""CREATE TABLE bat_activity(
                cursor INTEGER PRIMARY KEY, sensor_id TEXT, sequence INTEGER, date TEXT,
                received_at TEXT, battery_voltage REAL, event_id TEXT UNIQUE, published INTEGER DEFAULT 0)""")
            for i, (sensor, seq, volts) in enumerate([("bat.1", 7, 3.74), ("bat.1", 5, None),
                                                       ("bat-1", 1, 3.75)]):
                db.execute("""INSERT INTO bat_activity VALUES(?,?,?,'2026-09-01T01:02:03Z',
                              '2026-09-01 01:02:15',?,?,0)""", (i + 1, sensor, seq, volts, f"id{i}"))

    def flags(self):
        with closing(sqlite3.connect(self.db)) as db:
            return [r[0] for r in db.execute("SELECT published FROM bat_activity ORDER BY cursor")]

    def publish(self, client):
        with patch.object(bat_mqtt, "_new_client", return_value=client):
            return bat_mqtt.publish_pending(self.db, self.settings, self.root)

    def state(self):
        return {s["sensor_id"]: s for s in bat_mqtt.delivery_status(self.db)}

    def test_discovery_and_events(self):
        broker = Broker([16, 0, 16, 0, 0])
        self.assertEqual(self.publish(broker), 3)
        self.assertTrue(broker.closed)
        self.assertEqual(broker.address, ("broker.invalid", 1883))
        self.assertEqual([(q, r) for _, _, q, r in broker.sent],
                         [(1, True), (1, False), (1, True), (1, False), (1, False)])
        self.assertEqual(broker.expiry, [None, 285, None, 285, 285])
        cfg, first, other, last, delayed = broker.sent
        self.assertEqual(cfg[0], f"homeassistant/event/{cfg[1]['unique_id']}/config")
        self.assertNotEqual(cfg[0], other[0])
        self.assertEqual(other[1]["state_topic"], last[0])
        self.assertEqual(cfg[1]["event_types"], ["BatActivity"])
        self.assertEqual(cfg[1]["state_topic"], first[0])
        self.assertEqual(first[0], "meshcore/bat/bat.1/event")
        self.assertEqual(first[1], {"event_type": "BatActivity", "verified": False, "event_id": "id0",
                                    "sensor_id": "bat.1", "sequence": 7, "battery_voltage": 3.74,
                                    "date": "2026-09-01T01:02:03Z", "received_at": "2026-09-01 01:02:15"})
        self.assertEqual(delayed[1]["sequence"], 5)
        self.assertNotIn("battery_voltage", delayed[1])
        self.assertEqual(self.flags(), [1, 1, 1])
        with patch.object(bat_mqtt, "_new_client", side_effect=AssertionError):
            self.assertEqual(bat_mqtt.publish_pending(self.db, self.settings, self.root), 0)

    def test_restart_after_lost_puback(self):
        first, next_client = Broker([0, None]), Broker()
        with patch.object(bat_mqtt, "_new_client", side_effect=[first, next_client]):
            self.assertEqual(bat_mqtt.publish_pending(self.db, self.settings, self.root), 1)
        self.assertTrue(first.closed)
        self.assertTrue(next_client.closed)
        self.assertEqual(self.flags(), [0, 0, 1])
        self.assertEqual(self.state()["bat.1"]["error"], "connection_lost")
        self.assertEqual(self.publish(None), 0)  # no new socket during backoff
        self.now += 5
        second = Broker()
        self.assertEqual(self.publish(second), 2)
        self.assertEqual(first.sent[-1], second.sent[1])
        self.assertEqual(second.expiry[1], 280)
        self.assertEqual(self.flags(), [1, 1, 1])
        self.assertEqual(self.state()["bat.1"]["failures"], 0)

    def test_repeated_disconnect_stops_reconnecting(self):
        first, other = Broker([0, None]), Broker([None])
        with patch.object(bat_mqtt, "_new_client", side_effect=[first, other]):
            with self.assertRaises(ConnectionError):
                bat_mqtt.publish_pending(self.db, self.settings, self.root)
        self.assertTrue(first.closed and other.closed)
        self.assertEqual(self.flags(), [0, 0, 0])
        self.assertEqual([s["failures"] for s in self.state().values()], [1, 1])

    def test_rejected_connection_is_global(self):
        broker = Broker(connack=135)
        with self.assertRaises(ConnectionError):
            self.publish(broker)
        self.assertTrue(broker.closed)
        self.assertEqual(self.flags(), [0, 0, 0])
        self.assertEqual([s["failures"] for s in self.state().values()], [0, 0])

    def test_negative_ack_and_no_event_subscriber(self):
        # A's discovery failure, then its event failures, never hold up B.
        self.assertEqual(self.publish(Broker([135])), 1)
        self.assertEqual(self.flags(), [0, 0, 1])
        self.assertEqual(self.state()["bat.1"], {
            "sensor_id": "bat.1", "acknowledged": 0, "history_only": 0, "pending": 2,
            "failures": 1, "error": "publish_rejected", "retry_in_s": 5, "oldest_pending_s": 3})
        self.now += 5
        self.assertEqual(self.publish(Broker([0, 135])), 0)
        self.assertEqual(self.state()["bat.1"]["retry_in_s"], 10)
        self.now += 10
        self.assertEqual(self.publish(Broker([0, 16])), 0)
        self.assertEqual(self.state()["bat.1"]["error"], "no_subscriber")
        self.assertEqual(self.flags(), [0, 0, 1])
        self.now += 20
        self.assertEqual(self.publish(Broker()), 2)
        self.assertIsNone(self.state()["bat.1"]["error"])
        self.assertEqual(self.flags(), [1, 1, 1])

    def test_persistent_bounded_backoff_and_aging(self):
        self.settings["max_event_age_s"] = 86400
        for delay in [5, 10, 20, 40, 80, 160, 300, 300]:
            self.publish(Broker([0, 16]))
            self.assertEqual(self.state()["bat.1"]["retry_in_s"], delay)
            self.now += delay - 1
            self.assertEqual(self.publish(None), 0)
            self.now += 1
        self.settings["max_event_age_s"] = 300
        self.assertEqual(self.publish(None), 0)
        self.assertEqual(self.state()["bat.1"]["history_only"], 2)
        self.assertEqual(self.state()["bat.1"]["pending"], 0)
        self.assertEqual(self.flags(), [0, 0, 1])

    def test_legacy_database_and_archive_only_replay(self):
        self.assertEqual(self.state()["bat.1"]["pending"], 2)
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("SELECT name FROM sqlite_master WHERE type='table'").fetchall(),
                             [("bat_activity",)])
        before = bat_receiver.page(self.db, "demo", 0, 100)
        self.now += 285  # exactly at the live expiry boundary
        self.assertEqual(self.publish(None), 0)
        self.assertEqual(self.flags(), [0, 0, 0])
        self.assertEqual(self.state()["bat-1"]["history_only"], 1)
        self.assertEqual(self.state()["bat-1"]["acknowledged"], 0)
        self.assertEqual(self.state()["bat.1"]["pending"], 0)
        self.now -= 285  # an earlier clock never revives historical alerts
        self.assertEqual(self.publish(None), 0)
        self.assertEqual(bat_receiver.page(self.db, "demo", 0, 100), before)

    def test_clock_fault_or_late_capture_does_not_block_fresh_data(self):
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("UPDATE bat_activity SET date='2026-09-01T01:03:05Z' WHERE cursor=1")
            db.execute("UPDATE bat_activity SET date='2026-08-31T01:03:05Z' WHERE cursor=3")
        self.assertEqual(self.publish(Broker()), 1)
        self.assertEqual(self.flags(), [0, 1, 0])
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("SELECT reason FROM bat_mqtt_history ORDER BY cursor").fetchall(),
                             [("clock_ahead",), ("expired",)])

    def test_recheck_expiry_after_slow_discovery(self):
        class SlowDiscovery(Broker):
            def publish(inner, *args, **kwargs):
                self.now += 1
                return super().publish(*args, **kwargs)
        self.settings["max_event_age_s"] = 16
        client = SlowDiscovery()
        self.assertEqual(self.publish(client), 0)
        self.assertEqual(len(client.sent), 1)
        self.assertTrue(client.sent[0][-1])  # retained discovery only
        self.assertEqual(self.flags(), [0, 0, 0])

    def test_noisy_station_cannot_fill_a_whole_batch(self):
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("UPDATE bat_activity SET cursor=2000 WHERE cursor=3")
            db.executemany("""INSERT INTO bat_activity VALUES(?, 'bat.1',?,
                              '2026-09-01T01:02:03Z','2026-09-01 01:02:15',3.74,?,0)""",
                           [(i, i, f"id{i}") for i in range(10, 151)])
        client = Broker([0, 16])
        self.assertEqual(self.publish(client), 1)
        self.assertEqual(self.state()["bat-1"]["acknowledged"], 1)
        self.assertEqual(self.state()["bat.1"]["pending"], 143)
        self.now += 5
        self.assertEqual(self.publish(Broker()), 128)
        self.assertEqual(self.publish(Broker()), 15)
        self.assertEqual(self.state()["bat.1"]["acknowledged"], 143)

    def test_more_stations_than_one_batch(self):
        with closing(sqlite3.connect(self.db)) as db, db:
            db.executemany("""INSERT INTO bat_activity VALUES(?,?,1,
                              '2026-09-01T01:02:03Z','2026-09-01 01:02:15',3.74,?,0)""",
                           [(i, f"sensor{i}", f"id{i}") for i in range(10, 160)])
        self.assertEqual(self.publish(Broker([135] * 128)), 0)
        self.now += 5
        self.assertEqual(self.publish(Broker([135] * 128)), 0)
        self.assertTrue(all(s["failures"] >= 1 for s in self.state().values()))

    def test_expired_night_cannot_delay_current_capture(self):
        with closing(sqlite3.connect(self.db)) as db, db:
            db.executemany("""INSERT INTO bat_activity VALUES(?, 'bat.1',?,
                              '2026-08-31T19:02:03Z','2026-09-01 01:02:15',3.74,?,0)""",
                           [(i, i, f"id{i}") for i in range(10, 6293)])
            db.execute("""INSERT INTO bat_activity VALUES(6293,'bat.1',6293,
                          '2026-09-01T01:02:17Z','2026-09-01 01:02:18',3.74,'latest',0)""")
        broker = Broker()
        self.assertEqual(self.publish(broker), 4)
        self.assertEqual(broker.sent[-1][1]["event_id"], "latest")
        self.assertEqual(self.state()["bat.1"]["history_only"], 6283)
        self.assertEqual(self.state()["bat.1"]["pending"], 0)
        self.assertEqual(self.publish(None), 0)

    def test_success_resets_consecutive_backoff_inside_a_batch(self):
        self.assertEqual(self.publish(Broker([0, 16])), 1)
        self.now += 5
        self.assertEqual(self.publish(Broker([0, 0, 16])), 1)
        self.assertEqual(self.state()["bat.1"]["retry_in_s"], 5)
        self.assertEqual(self.state()["bat.1"]["failures"], 1)

    def test_invalid_ttl(self):
        for value in (0, -1, 86401, True, "300", None):
            self.settings["max_event_age_s"] = value
            with self.assertRaises(ValueError):
                self.publish(None)
        for retain, value in [(True, 1), (False, 0), (False, 2**32), (False, 1.5)]:
            with self.assertRaises(ValueError):
                bat_mqtt._send(Broker(), "topic", {}, retain, expiry_seconds=value)

    def test_external_configuration(self):
        (self.root / "test-password").write_text("sample value \n", encoding="utf-8")
        self.settings.update(username="test", password_file="test-password", ca_file="test-ca.pem",
                             discovery_prefix="ha", topic_prefix="test/house", port=8884)
        broker = Broker()
        self.publish(broker)
        self.assertEqual(broker.credentials, ("test", "sample value "))
        self.assertEqual(broker.ca, str(self.root / "test-ca.pem"))
        self.assertEqual(broker.address[1], 8884)
        self.assertTrue(broker.sent[0][0].startswith("ha/event/"))
        self.assertEqual(broker.sent[1][0], "test/house/bat/bat.1/event")


if __name__ == "__main__":
    unittest.main()
