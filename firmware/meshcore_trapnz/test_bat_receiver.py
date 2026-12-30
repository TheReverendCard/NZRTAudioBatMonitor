# SPDX-License-Identifier: GPL-3.0-only
"""Exercise both roles over local TLS with throwaway credentials and storage."""
from contextlib import closing
import csv
import http.client
import json
from pathlib import Path
import sqlite3
import ssl
import tempfile
import threading
import unittest
from unittest.mock import patch

import bat_pull
import bat_receiver as br
import receiver

HOST = "127.0.0.1"


def activity(sequence, **extras):
    fields = dict(sensor_id="demo-bat01", event="BatActivity", date="2026-12-30T06:00:00Z",
                  network="MeshCore", sequence=sequence)
    fields.update(extras)
    return json.dumps(fields, separators=(",", ":")).encode("ascii")


class BatTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name)
        self.root = self.base / "private"
        self.stage = self.base / "morning"
        self.config = self.base / "receiver.json"
        receiver.setup(self.root, HOST)
        # This is the original receiver's database, with pre-existing TN1 history.
        with receiver.Receiver(self.root, HOST, 0) as previous:
            self.db = previous.database
            self.previous = activity(12, sensor_id="trap01", event="Sprung", status="Sprung")
            receiver.persist(self.db, *receiver.validate(self.previous), self.previous)
        self.write_key = receiver.read_token(self.root)
        br.prepare(self.root)
        self.read_key = (self.root / "pull-token.txt").read_bytes()
        self.ca = self.root / "ca.pem"
        self.ssl = ssl.create_default_context(cafile=str(self.ca))
        self.start()
        self.addCleanup(self.stop)

    def start(self):
        self.server = br.BatReceiver(self.root, HOST, 0, {"demo-bat01"})
        self.thread = threading.Thread(target=self.server.serve_forever, args=(0.02,))
        self.thread.start()

    def stop(self):
        self.server.shutdown()
        self.thread.join()
        self.server.server_close()

    def request(self, body=None, token=None, path="/mesh-event"):
        with closing(http.client.HTTPSConnection(*self.server.server_address, timeout=5,
                                                 context=self.ssl)) as c:
            headers = {"Content-Type": "text/plain" if path == "/mesh-check" else "application/json"}
            if token:
                headers["Authorization"] = "Bearer " + token.decode("ascii")
            c.request("POST" if body else "GET", path, body, headers)
            with c.getresponse() as r:
                return r.status, r.read()

    def post(self, body):
        return self.request(body, self.write_key)

    def pull(self):
        fetch = bat_pull.downloader(dict(host=HOST, port=self.server.server_port, ca_file=self.ca,
                                         token_file=self.root / "pull-token.txt"))
        return bat_pull.pull(self.stage, fetch)

    def test_access_and_unsuitable_payloads(self):
        path = "/bat-activity?after=0&limit=100"
        for token in (None, self.write_key):
            self.assertEqual(self.request(token=token, path=path)[0], 401)
        self.assertEqual(self.request(token=self.read_key, path=path+"0")[0], 404)
        self.assertEqual(self.request(token=self.read_key, path=path.replace("100", "101"))[0], 400)
        self.assertEqual(self.request(activity(13), self.read_key)[0], 401)
        self.assertEqual(self.post(activity(13, sensor_id="trap01"))[0], 403)
        for change in (dict(sequence=0), dict(sequence=True), dict(sequence=2**32),
                       dict(status="Sprung"), dict(audio="WAV"), dict(date="2026-02-29T06:00:00Z"),
                       dict(network="other"), dict(event="Sprung", status="Sprung"),
                       dict(event="Vibration"), dict(event="Heartbeat", status="Set"),
                       dict(battery_voltage=9), dict(battery_voltage=3.5555), dict(battery_voltage=False)):
            self.assertEqual(self.post(activity(**{"sequence": 13, **change}))[0], 400)
        self.assertEqual(self.post(b'{"event":"BatActivity","event":"Heartbeat"}')[0], 400)
        self.assertEqual(self.post(activity(14, event="Heartbeat"))[0], 201)
        self.assertEqual(self.post(self.previous)[0], 200)
        self.assertEqual(self.pull(), 0)
        self.assertEqual(self.rows(), [])

    def rows(self):
        with (self.stage / bat_pull.CSV).open(encoding="utf-8", newline="") as src:
            return list(csv.DictReader(src))

    def test_identity_and_check(self):
        self.assertNotEqual(self.read_key, self.write_key)
        self.assertEqual(self.write_key, receiver.read_token(self.root))
        nonce = b"0123456789abcdef0123456789abcdef"
        proof = receiver.probe_proof(self.write_key, nonce, self.ca.read_bytes(), *self.server.server_address)
        self.assertEqual(self.request(nonce, path="/mesh-check"), (200, proof))
        with self.assertRaises(ValueError):
            br.prepare(self.root)
        self.stop()
        try:
            with self.assertRaises(ValueError):
                br.prepare(self.root)
        finally:
            self.start()
        self.assertEqual(self.read_key, (self.root / "pull-token.txt").read_bytes())

    def test_failed_write_never_acknowledged(self):
        with closing(sqlite3.connect(self.db)) as con:
            con.execute("""CREATE TRIGGER disk_failure BEFORE INSERT ON bat_activity
                         BEGIN SELECT RAISE(ABORT, 'simulated fault'); END""")
            status, reply = self.post(activity(9))
            self.assertEqual(status, 503)
            self.assertNotIn(b"STORED", reply)
            self.assertEqual(con.execute("SELECT count(*) FROM events WHERE sequence=9").fetchone(), (0,))
            con.execute("DROP TRIGGER disk_failure")
            self.assertEqual(self.post(activity(9)), (201, b"STORED demo-bat01 9"))
            self.assertEqual(self.pull(), 1)

    def test_overnight_restart_retry_morning_and_late_data(self):
        # Neither MQTT nor the morning consumer is running while the server stores events.
        body = activity(41, battery_voltage=3.86)
        self.assertEqual(self.post(body), (201, b"STORED demo-bat01 41"))
        self.assertEqual(self.post(activity(43))[0], 201)
        self.assertFalse(self.stage.exists())
        self.stop()
        self.start()
        self.assertEqual(self.post(body), (200, b"STORED demo-bat01 41"))
        self.assertEqual(self.post(activity(41, battery_voltage=3.87))[0], 409)
        with patch.object(bat_pull, "LIMIT", 1):
            self.assertEqual(self.pull(), 2)
        self.assertEqual(self.pull(), 0)
        self.assertEqual(self.post(activity(42, date="2026-12-29T19:59:00Z"))[0], 201)
        self.assertEqual(self.pull(), 1)
        self.assertEqual(self.pull(), 0)
        rows = self.rows()
        self.assertEqual([r["event_id"] for r in rows], ["demo-bat01:41", "demo-bat01:43", "demo-bat01:42"])
        self.assertTrue(all(r["classification"] == "notification_only" for r in rows))
        self.assertEqual(rows[-1]["event_auckland"], "2026-12-30T08:59:00+13:00")
        self.assertEqual(rows[0]["battery_voltage"], "3.86")
        self.assertEqual(rows[1]["battery_voltage"], "")
        self.assertEqual({p.name for p in self.stage.iterdir()}, {bat_pull.DATABASE, bat_pull.CSV})
        with closing(sqlite3.connect(self.db)) as con:
            self.assertEqual(con.execute("SELECT count(*) FROM bat_activity WHERE published=0").fetchone(), (3,))
            self.assertEqual(con.execute("SELECT count(*) FROM events").fetchone(), (4,))

    def test_private_configuration(self):
        base = dict(data_dir="private", host="192.168.1.20", bat_sensors=["demo-bat01"])
        self.config.write_text(json.dumps(base))
        self.assertEqual(br.settings(self.config), (self.root, base["host"], 8771, {"demo-bat01"}, {}))
        for change in (dict(port=True), dict(host="0.0.0.0"), dict(host=3232235796), dict(host="8.8.8.8"),
                       dict(bat_sensors=["x", "x"]), dict(bat_sensors=["x/y"]), dict(mqtt="enabled")):
            self.config.write_text(json.dumps({**base, **change}))
            with self.assertRaises(ValueError):
                br.settings(self.config)
