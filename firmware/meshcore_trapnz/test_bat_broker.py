# SPDX-License-Identifier: GPL-3.0-only
"""Optional integration test using a private loopback-only Mosquitto 2.x process."""
from contextlib import closing
from datetime import datetime, timezone
import json
from pathlib import Path
import shutil
import socket
import sqlite3
import subprocess
import tempfile
import time
import threading
import unittest

import bat_mqtt

try:
    import paho.mqtt.client as mqtt
except ImportError:
    mqtt = None

HOST = "127.0.0.1"
MOSQUITTO = shutil.which("mosquitto")
EVENT = "meshcore/bat/bench.01/event"


@unittest.skipUnless(MOSQUITTO and mqtt, "install mosquitto and paho-mqtt>=2,<3")
class BrokerIntegration(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        with socket.socket() as sock:
            sock.bind((HOST, 0))
            self.port = sock.getsockname()[1]
        # Mosquitto 2.x binds -p to localhost without needing a readable
        # external config file. Never use that option on 1.x.
        version = subprocess.run([MOSQUITTO, "-h"], stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, timeout=5).stdout
        self.assertIn(b"mosquitto version 2.", version)
        broker = subprocess.Popen([MOSQUITTO, "-p", str(self.port), "-v"],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.addCleanup(broker.stdout.close)
        self.addCleanup(self.stop, broker)
        ready = threading.Event()
        output = []

        def collect():
            for line in broker.stdout:
                output.append(line)
                if b" running" in line:
                    ready.set()
            ready.set()

        reader = threading.Thread(target=collect, daemon=True)
        reader.start()
        self.assertTrue(ready.wait(timeout=8), "No response from test broker")
        report = b"".join(output)
        self.assertIn(b" running", report)
        self.assertNotIn(b"Address already in use", report)
        self.assertIsNone(broker.poll())

    @staticmethod
    def stop(broker):
        if broker.poll() is None:
            broker.terminate()
            try:
                broker.wait(timeout=4)
            except subprocess.TimeoutExpired:
                broker.kill()
                broker.wait()

    def pump(self, client, complete):
        end = time.monotonic() + 8
        while not complete():
            self.assertLess(time.monotonic(), end, "Timed out waiting for MQTT callback")
            self.assertEqual(client.loop(timeout=0.1), mqtt.MQTT_ERR_SUCCESS)

    def subscribe(self):
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv5,
                             reconnect_on_failure=False)
        self.addCleanup(client.disconnect)
        connack, suback, messages = [], [], []
        client.on_connect = lambda c, u, flags, rc, props: connack.append(rc.value)
        client.on_subscribe = lambda c, u, mid, codes, props: suback.extend(rc.value for rc in codes)
        client.on_message = lambda c, u, msg: messages.append(msg)
        self.assertEqual(client.connect(HOST, self.port), mqtt.MQTT_ERR_SUCCESS)
        self.pump(client, lambda: connack)
        self.assertEqual(connack, [0])
        rc, _ = client.subscribe("#", qos=1)
        self.assertEqual(rc, mqtt.MQTT_ERR_SUCCESS)
        self.pump(client, lambda: suback)
        self.assertEqual(suback, [1])
        return client, messages

    def test_delivery_and_retention(self):
        db = self.root / "outbox.sqlite3"
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("""CREATE TABLE bat_activity(
                cursor INTEGER PRIMARY KEY, sensor_id TEXT, sequence INTEGER, date TEXT,
                received_at TEXT, battery_voltage REAL, event_id TEXT UNIQUE, published INTEGER DEFAULT 0)""")
            stamp = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
            conn.execute("""INSERT INTO bat_activity VALUES (1, 'bench.01', 3, ?,
                            ?, 3.72, 'bench.01:3', 0)""", (stamp, stamp))

        live, received = self.subscribe()  # SUBACK before any publications
        settings = {"host": HOST, "port": self.port}
        self.assertEqual(bat_mqtt.publish_pending(db, settings, self.root), 1)
        self.pump(live, lambda: len(received) >= 2)
        self.assertEqual(len(received), 2)
        config, event = received
        discovery = json.loads(config.payload)
        self.assertEqual(config.topic, f"homeassistant/event/{discovery['unique_id']}/config")
        self.assertEqual(discovery["state_topic"], EVENT)
        self.assertEqual(discovery["event_types"], ["BatActivity"])
        self.assertEqual((event.topic, event.qos, event.retain), (EVENT, 1, False))
        self.assertTrue(0 < event.properties.MessageExpiryInterval <= 300)
        data = json.loads(event.payload)
        self.assertEqual(data["event_type"], "BatActivity")
        self.assertEqual(data["event_id"], "bench.01:3")
        self.assertFalse(data["verified"])
        with closing(sqlite3.connect(db)) as conn:
            self.assertEqual(conn.execute("SELECT published FROM bat_activity").fetchall(), [(1,)])
        self.assertEqual(bat_mqtt.publish_pending(db, settings, self.root), 0)
        live.disconnect()

        late, replay = self.subscribe()
        # A marker on the same connection follows Mosquitto's retained messages.
        # Wait for it rather than assuming a fixed delay proves non-delivery.
        marker = late.publish("test/complete", b"done", qos=1)
        self.assertEqual(marker.rc, mqtt.MQTT_ERR_SUCCESS)
        self.pump(late, lambda: any(msg.topic == "test/complete" for msg in replay))
        self.assertEqual([m.topic for m in replay], [config.topic, "test/complete"])
        self.assertTrue(replay[0].retain)
        self.assertEqual(replay[0].payload, config.payload)


if __name__ == "__main__":
    unittest.main()
