# SPDX-License-Identifier: GPL-3.0-only
"""Offline tests.  All inputs, receiver responses and credentials are synthetic."""
from contextlib import closing, redirect_stderr, redirect_stdout
import csv
import io
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import Mock, patch

import bat_pull as b


def event(cursor, seq=None, date="2026-12-30T12:00:00Z"):
    seq = cursor if seq is None else seq
    return {"cursor": cursor, "event_id": f"test:{seq}", "sensor_id": "test", "sequence": seq,
            "date": date, "received_at": "2026-12-31T13:30:00.123456+00:00",
            "event": "BatActivity", "battery_voltage": 3.8}


def page(high_water, *events, more=False):
    return {"stream_id": "ab" * 16, "high_water": high_water, "events": list(events), "more": more}


class PullTests(unittest.TestCase):
    def setUp(self):
        sandbox = tempfile.TemporaryDirectory()
        self.addCleanup(sandbox.cleanup)
        self.root = Path(sandbox.name)
        self.out = self.root / "stage"
        self.db = self.out / b.DATABASE
        self.csv = self.out / b.CSV
        self.config = self.root / "pull.json"
        self.token = "1a" * 32
        self.options = dict(host="192.168.1.6", port=8771, token_file="read.txt",
                            ca_file="ca.pem", output_dir="stage")
        self.config.write_text(json.dumps(self.options), encoding="utf-8")
        (self.root / "read.txt").write_text(self.token + "\n", encoding="ascii")

    def rows(self):
        with self.csv.open(encoding="utf-8", newline="") as file:
            return list(csv.DictReader(file))

    def cursor(self):
        with closing(sqlite3.connect(self.db)) as db:
            return b.checkpoint(db)[1:]

    def test_late_arrival_utc_and_auckland_and_restart(self):
        first = event(2, seq=35)
        late = dict(event(6, seq=19, date="2026-06-01T12:00:00Z"),
                    received_at="2026-12-31T13:30:01Z", battery_voltage=None)
        fetch = Mock(side_effect=[page(6, first, more=True), page(6, late), page(6)])
        self.assertEqual(b.pull(self.out, fetch), 2)
        original = self.csv.read_bytes()
        self.assertEqual(b.pull(self.out, fetch), 0)
        self.assertEqual([c.args for c in fetch.call_args_list], [(0,), (2,), (6,)])
        self.assertEqual(self.csv.read_bytes(), original)
        a, z = self.rows()
        self.assertEqual([a["event_id"], z["event_id"]], ["test:35", "test:19"])
        self.assertEqual(a["event_utc"], first["date"])
        self.assertEqual(a["event_auckland"], "2026-12-31T01:00:00+13:00")
        self.assertEqual(z["event_auckland"], "2026-06-02T00:00:00+12:00")
        self.assertEqual(a["received_utc"], "2026-12-31T13:30:00.123456Z")
        self.assertEqual(z["received_auckland"], "2027-01-01T02:30:01+13:00")
        self.assertEqual(z["battery_voltage"], "")
        self.assertEqual(a["classification"], "notification_only")
        self.assertEqual(a["event"], "BatActivity")

    def test_outage_mid_download_and_high_water_rewind(self):
        b.pull(self.out, lambda after: page(1, event(1)))
        original = self.csv.read_bytes()
        with self.assertRaises(TimeoutError):
            b.pull(self.out, Mock(side_effect=[page(4, event(2), more=True), TimeoutError()]))
        self.assertEqual(self.cursor(), (2, 4))
        self.assertEqual(self.csv.read_bytes(), original)
        for bad in [page(3, event(3)), dict(page(4, event(4)), stream_id="f" * 32)]:
            with self.assertRaises(b.PullError):
                b.pull(self.out, lambda after: bad)
            self.assertEqual(self.cursor(), (2, 4))
        fetch = Mock(return_value=page(4, event(3), event(4)))
        b.pull(self.out, fetch)
        fetch.assert_called_once_with(2)
        self.assertEqual(len(self.rows()), 4)

    def test_duplicates_conflicts_and_malformed_page_roll_back(self):
        b.pull(self.out, lambda after: page(1, event(1)))
        original = self.csv.read_bytes()
        for bad in (
            page(2, event(1), event(2)), page(3, event(2), event(3, seq=1)),
            page(3, event(2), dict(event(3, seq=1), battery_voltage=4.1)),
            page(3, event(2), event(3, seq=2)), page(2, event(2), event(2)),
            page(3, event(2)), page(2, more=True), page(2, event(2), more=True),
            page(2, event(3)), page(True), dict(page(1), more=0),
            dict(page(1), stream_id="bad"), page(102, *(event(i) for i in range(2, 103))),
        ):
            with self.subTest(bad=bad["high_water"]), self.assertRaises((ValueError, b.PullError)):
                b.pull(self.out, lambda after: bad)
            self.assertEqual(self.cursor(), (1, 1))
            self.assertEqual(self.csv.read_bytes(), original)

    def test_invalid_notification(self):
        for changes in [
            {"sequence": True}, {"sensor_id": "=1+2"}, {"event_id": "other:1"},
            {"event": "Heartbeat"}, {"date": "2026-02-30T00:00:00Z"},
            {"received_at": "2026-12-30T12:00:00+13:00"}, {"battery_voltage": float("nan")},
            {"battery_voltage": True}, {"battery_voltage": 6.01}, {"audio": "absent"},
        ]:
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                b.pull(self.out, lambda after: page(1, dict(event(1), **changes)))
            self.assertEqual(self.cursor(), (0, 0))
            self.assertFalse(self.csv.exists())

    def test_failed_csv_replace_is_repaired_from_sqlite(self):
        b.pull(self.out, lambda after: page(0))
        old = self.csv.read_bytes()
        with patch.object(b.os, "replace", side_effect=PermissionError), self.assertRaises(PermissionError):
            b.pull(self.out, lambda after: page(1, event(1)))
        self.assertEqual(self.cursor(), (1, 1))
        self.assertEqual(self.csv.read_bytes(), old)
        self.assertFalse(list(self.out.glob(".bat-*")))
        fetch = Mock(return_value=page(1))
        self.assertEqual(b.pull(self.out, fetch), 0)
        fetch.assert_called_once_with(1)
        self.assertEqual(len(self.rows()), 1)

    def test_protect_other_files_and_corrupt_state(self):
        self.out.mkdir()
        self.csv.write_bytes(b"other report\n")
        fetch = Mock()
        with self.assertRaises(b.PullError):
            b.pull(self.out, fetch)
        self.assertFalse(self.db.exists())
        self.assertEqual(self.csv.read_bytes(), b"other report\n")
        self.db.write_bytes(b"other file")
        with self.assertRaises(sqlite3.DatabaseError):
            b.pull(self.out, fetch)
        self.assertEqual(self.db.read_bytes(), b"other file")
        fetch.assert_not_called()

    def test_protect_replaced_csv_and_local_checkpoint(self):
        b.pull(self.out, lambda after: page(1, event(1)))
        self.csv.write_bytes(b"replacement\n")
        with self.assertRaises(b.PullError):
            b.pull(self.out, lambda after: page(1))
        self.assertEqual(self.csv.read_bytes(), b"replacement\n")
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("DELETE FROM notifications")
        fetch = Mock()
        with self.assertRaises(b.PullError):
            b.pull(self.out, fetch)
        fetch.assert_not_called()

    @patch.object(b.http.client, "HTTPSConnection")
    @patch.object(b.ssl, "SSLContext")
    def test_https_auth_ca_redirect_and_redaction(self, tls, https):
        client = https.return_value
        response = client.getresponse.return_value.__enter__.return_value
        response.status = 200
        response.headers.get_content_type.return_value = "application/json"
        response.read.return_value = json.dumps(page(3, event(3))).encode()
        response.length = 0
        capture = io.StringIO()
        with redirect_stdout(capture), redirect_stderr(capture):
            self.assertEqual(b.main(["--config", str(self.config)]), 0)
            tls.assert_called_once_with(b.ssl.PROTOCOL_TLS_CLIENT)
            tls.return_value.load_verify_locations.assert_called_once_with(cafile=str(self.root / "ca.pem"))
            https.assert_called_once_with("192.168.1.6", 8771, timeout=15, context=tls.return_value)
            client.request.assert_called_once_with("GET", "/bat-activity?after=0&limit=100",
                                                   headers={"Authorization": "Bearer " + self.token})
            for status in (302, 401, 503):
                response.status = status
                self.assertEqual(b.main(["--config", str(self.config)]), 1)
            self.assertEqual(client.request.call_count, 4)
            self.assertEqual(client.request.call_args.args[1], "/bat-activity?after=3&limit=100")
            client.request.side_effect = OSError(self.token)
            self.assertEqual(b.main(["--config", str(self.config)]), 1)
        self.assertNotIn(self.token, capture.getvalue())
        self.assertNotIn(self.token, self.csv.read_text(encoding="utf-8"))
        self.assertEqual(self.cursor(), (3, 3))

    def test_config_and_token_validation(self):
        for changed in [dict(host="127.0.0.1"), dict(host="203.0.113.8"), dict(port=True),
                        dict(port=65536), dict(token=self.token), dict(output_dir="")]:
            self.config.write_text(json.dumps(self.options | changed), encoding="utf-8")
            with self.assertRaises((ValueError, b.PullError)):
                b.settings(self.config)
        for bad in ("", "a" * 63, "A" * 64, "0" * 64, "a" * 64 + "\n\n"):
            (self.root / "read.txt").write_text(bad, encoding="ascii")
            with self.assertRaises(b.PullError):
                b.downloader({"token_file": self.root / "read.txt"})


if __name__ == "__main__":
    unittest.main()
