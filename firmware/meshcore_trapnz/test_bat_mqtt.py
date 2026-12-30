# SPDX-License-Identifier: GPL-3.0-only
"""Local MQTT v5 simulation. No broker, radio, or Paho installation required."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bat_mqtt


class Broker:
    """Deliver CONNACK and PUBACK via loop(), as the Paho v2 callbacks do."""
    def __init__(self, reasons=(), connack=0):
        self.reasons = iter(reasons)
        self.connack = connack
        self.sent = []
        self.closed = False

    def tls_set(self, ca_certs):
        self.ca = ca_certs

    def username_pw_set(self, username, password):
        self.credentials = (username, password)

    def connect(self, host, port):
        self.address = host, port
        self.pending = lambda: self.on_connect(self, None, None, SimpleNamespace(value=self.connack), None)
        return 0

    def publish(self, topic, data, qos, retain):
        self.sent.append((topic, json.loads(data), qos, retain))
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
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("""CREATE TABLE bat_activity(
                cursor INTEGER PRIMARY KEY, sensor_id TEXT, sequence INTEGER, date TEXT,
                received_at TEXT, battery_voltage REAL, event_id TEXT UNIQUE, published INTEGER DEFAULT 0)""")
            for i, (sensor, seq, volts) in enumerate([("bat.1", 7, 3.74), ("bat.1", 5, None),
                                                       ("bat-1", 1, 3.75)]):
                db.execute("""INSERT INTO bat_activity VALUES(?,?,?,'2026-09-01T01:02:03Z',
                              '2026-09-02 12:34:56',?,?,0)""", (i + 1, sensor, seq, volts, f"id{i}"))

    def flags(self):
        with closing(sqlite3.connect(self.db)) as db:
            return [r[0] for r in db.execute("SELECT published FROM bat_activity ORDER BY cursor")]

    def publish(self, client):
        with patch.object(bat_mqtt, "_new_client", return_value=client):
            return bat_mqtt.publish_pending(self.db, self.settings, self.root)

    def test_discovery_and_events(self):
        broker = Broker([16, 0, 0, 16, 0])
        self.assertEqual(self.publish(broker), 3)
        self.assertTrue(broker.closed)
        self.assertEqual(broker.address, ("broker.invalid", 1883))
        self.assertEqual([(q, r) for _, _, q, r in broker.sent],
                         [(1, True), (1, False), (1, False), (1, True), (1, False)])
        cfg, first, delayed, other, last = broker.sent
        self.assertEqual(cfg[0], f"homeassistant/event/{cfg[1]['unique_id']}/config")
        self.assertNotEqual(cfg[0], other[0])
        self.assertEqual(other[1]["state_topic"], last[0])
        self.assertEqual(cfg[1]["event_types"], ["BatActivity"])
        self.assertEqual(cfg[1]["state_topic"], first[0])
        self.assertEqual(first[0], "meshcore/bat/bat.1/event")
        self.assertEqual(first[1], {"event_type": "BatActivity", "verified": False, "event_id": "id0",
                                    "sensor_id": "bat.1", "sequence": 7, "battery_voltage": 3.74,
                                    "date": "2026-09-01T01:02:03Z", "received_at": "2026-09-02 12:34:56"})
        self.assertEqual(delayed[1]["sequence"], 5)
        self.assertNotIn("battery_voltage", delayed[1])
        self.assertEqual(self.flags(), [1, 1, 1])
        with patch.object(bat_mqtt, "_new_client", side_effect=AssertionError):
            self.assertEqual(bat_mqtt.publish_pending(self.db, self.settings, self.root), 0)

    def test_restart_after_lost_puback(self):
        first = Broker([0, 0, None])
        with self.assertRaises(ConnectionError):
            self.publish(first)
        self.assertTrue(first.closed)
        self.assertEqual(self.flags(), [1, 0, 0])
        second = Broker()
        self.assertEqual(self.publish(second), 2)
        self.assertEqual(first.sent[-1], second.sent[1])
        self.assertEqual(self.flags(), [1, 1, 1])

    def test_negative_ack_and_no_event_subscriber(self):
        for broker in (Broker(connack=135), Broker([135]), Broker([0, 135]), Broker([0, 16])):
            with self.assertRaises(ConnectionError):
                self.publish(broker)
            self.assertTrue(broker.closed)
            self.assertEqual(self.flags(), [0, 0, 0])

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
