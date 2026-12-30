# SPDX-License-Identifier: GPL-3.0-only
"""End-to-end HTTPS tests with throwaway private material and loopback only."""
import hashlib
import hmac
import http.client
import io
import json
import sqlite3
import ssl
import tempfile
import threading
import unittest
from contextlib import closing, redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

import receiver


HOST = "127.0.0.1"
NONCE = b"0123456789abcdef0123456789abcdef"
BODY = (b'{"sensor_id":"bench.01","date":"2026-12-02T00:00:00Z","event":"Sprung",'
        b'"network":"MeshCore","sequence":7,"status":"Sprung","battery_voltage":3.750}')


class ReceiverTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "private"
        receiver.setup(self.root, HOST)
        self.ctx = ssl.create_default_context(cafile=str(self.root / "ca.pem"))
        self.auth = "Bearer " + (self.root / "token.txt").read_text()
        self.start()
        self.addCleanup(self.stop)

    def start(self, host=HOST):
        self.server = receiver.Receiver(self.root, host, 0)
        self.thread = threading.Thread(target=self.server.serve_forever, args=(0.01,))
        self.thread.start()

    def stop(self):
        self.server.shutdown()
        self.thread.join()
        self.server.server_close()

    def post(self, body=BODY, auth=None, path="/mesh-event", content_type="application/json"):
        with closing(http.client.HTTPSConnection(*self.server.server_address, timeout=4,
                                                 context=self.ctx)) as conn:
            headers = {"Content-Type": content_type}
            if auth is not None or path != "/mesh-check":
                headers["Authorization"] = self.auth if auth is None else auth
            if path == "/mesh-check":
                headers["Host"] = "incorrect.invalid:1111"
            conn.request("POST", path, body, headers)
            reply = conn.getresponse()
            data = reply.read()
            self.assertEqual(reply.getheader("Content-Length"), str(len(data)))
            return reply.status, data

    def probe(self, nonce=NONCE, content_type="text/plain", auth=None):
        return self.post(nonce, auth=auth, path="/mesh-check", content_type=content_type)

    def rows(self):
        with closing(sqlite3.connect(self.server.database)) as db:
            return db.execute("SELECT sensor_id,sequence,date,body FROM events ORDER BY 1,2").fetchall()

    def test_commit_lost_receipt_restart_and_conflict(self):
        # Disconnect the server after actual commit but before writing the response.
        with patch.object(receiver.EventHandler, "reply", side_effect=ConnectionResetError):
            with self.assertRaises(http.client.RemoteDisconnected):
                self.post()
        self.stop()
        self.start()
        self.assertEqual(self.post(), (200, b"STORED bench.01 7"))
        self.assertEqual(self.post(BODY.replace(b"3.750", b"3.751")), (409, b""))
        self.assertEqual(self.rows(), [("bench.01", 7, "2026-12-02T00:00:00Z", BODY)])

    def test_new_late_and_second_sensor(self):
        self.assertEqual(self.post(), (201, b"STORED bench.01 7"))
        late = BODY.replace(b'":7,', b'":6,').replace(b"12-02", b"12-01")
        self.assertEqual(self.post(late), (201, b"STORED bench.01 6"))
        self.assertEqual(self.post(BODY.replace(b"bench.01", b"bench.02")), (201, b"STORED bench.02 7"))
        self.assertEqual(len(self.rows()), 3)
        self.assertEqual(self.rows()[0][-1], late)
        self.assertEqual(self.rows()[1][-1], BODY)

    def test_auth_validation_and_storage_failures(self):
        self.assertEqual(self.post(auth="Bearer " + "0" * 64), (401, b""))
        self.assertEqual(self.post(auth=""), (401, b""))
        self.assertEqual(self.post(path="/other"), (404, b""))
        self.assertEqual(self.post(content_type="text/plain"), (415, b""))
        self.assertEqual(self.post(b"x" * 513), (413, b""))
        for body in [b"[]", b"{", BODY.replace(b"bench.01", b"wrong id"),
                     BODY.replace(b'":7,', b'":true,'), BODY.replace(b"3.750", b"NaN"),
                     BODY.replace(b"2026", b"2038"), BODY.replace(b"Sprung", b"Set", 1),
                     BODY.replace(b"Sprung", b"Baitlevel"), BODY.replace(b"Sprung", b"Vibration"),
                     BODY.replace(b"MeshCore", b"Other"), BODY[:-1] + b',"sequence":8}']:
            self.assertEqual(self.post(body), (400, b""))
        with patch.object(receiver, "persist", side_effect=sqlite3.OperationalError):
            self.assertEqual(self.post(), (503, b""))
        self.assertEqual(self.rows(), [])

    def test_read_only_listing(self):
        output = io.StringIO()
        second = BODY.replace(b'":7,', b'":6,')
        for body in (BODY, second):
            self.assertEqual(self.post(body)[0], 201)
        with redirect_stdout(output), patch.object(Path, "read_bytes", side_effect=AssertionError):
            receiver.main(["list", "--dir", str(self.root)])
        self.assertEqual([json.loads(line) for line in output.getvalue().splitlines()],
                         [json.loads(BODY), json.loads(second)])
        self.assertEqual(len(self.rows()), 2)
        other = self.root / "empty"
        other.mkdir()
        with self.assertRaises(sqlite3.OperationalError):
            receiver.list_events(other)
        self.assertFalse((other / "events.sqlite3").exists())

    def test_receiver_proof(self):
        ca = (self.root / "ca.pem").read_bytes()
        token = (self.root / "token.txt").read_bytes()
        address = f"{HOST}:{self.server.server_port}".encode("ascii")
        message = (b"D5-01-r4 receiver " + NONCE + b" " +
                   hashlib.sha256(ca).hexdigest().encode("ascii") + b" " + address)
        expected = hmac.digest(token, message, "sha256").hex().encode("ascii")
        log = io.StringIO()
        with redirect_stdout(log), redirect_stderr(log), patch.object(
                sqlite3, "connect", side_effect=AssertionError):
            status, proof = self.probe()
            self.assertEqual(status, 200)
            self.assertTrue(hmac.compare_digest(proof, expected))
            crlf = ca.replace(b"\n", b"\r\n")
            self.assertTrue(hmac.compare_digest(proof, receiver.probe_proof(
                token, NONCE, crlf, *self.server.server_address)))
            self.assertFalse(hmac.compare_digest(proof, self.probe(b"a" * 32)[1]))
            self.assertEqual(self.probe(content_type="application/json"), (415, b""))
            self.assertEqual(self.probe(auth=self.auth), (400, b""))
            for invalid in (NONCE[:-1], NONCE + b"\n", NONCE.upper(), b"g" * 32):
                self.assertEqual(self.probe(invalid), (400, b""))
        self.assertEqual(log.getvalue(), "")
        self.assertEqual(self.rows(), [])

    def test_offline_rotation_and_rollback(self):
        new_host = "127.0.0.2"
        saved = {name: (self.root / name).read_bytes()
                 for name in ("server.key", "server.pem", "ca.pem", "token.txt")}
        self.assertEqual(self.post(), (201, b"STORED bench.01 7"))
        before = self.rows()
        original_ctx = self.ctx
        with self.assertRaises(ValueError):
            receiver.change_tls(self.root, new_host)
        self.stop()
        with redirect_stdout(io.StringIO()):
            receiver.main(["rotate", "--dir", str(self.root), "--host", new_host])
        rotated = receiver.active_tls(self.root)
        self.assertNotEqual(rotated, self.root)
        self.assertFalse((rotated / "token.txt").exists())
        self.start(new_host)
        with self.assertRaises(ssl.SSLCertVerificationError):
            self.probe()
        self.ctx = ssl.create_default_context(cafile=str(rotated / "ca.pem"))
        expected = receiver.probe_proof(saved["token.txt"], NONCE,
                                        (rotated / "ca.pem").read_bytes(), *self.server.server_address)
        self.assertTrue(hmac.compare_digest(self.probe()[1], expected))
        self.assertEqual(self.post(), (200, b"STORED bench.01 7"))
        with self.assertRaises(ValueError):
            receiver.change_tls(self.root)
        self.stop()
        with redirect_stdout(io.StringIO()):
            receiver.main(["rollback", "--dir", str(self.root)])
        self.assertEqual(receiver.active_tls(self.root), self.root)
        self.assertTrue((rotated / "server.pem").is_file())
        for name, data in saved.items():
            self.assertTrue((self.root / name).read_bytes() == data)
        self.start()
        with self.assertRaises(ssl.SSLCertVerificationError):
            self.probe()
        self.ctx = original_ctx
        self.assertEqual(self.post(), (200, b"STORED bench.01 7"))
        self.assertEqual(self.rows(), before)

    def test_failed_rotation_keeps_active_certificates(self):
        self.stop()
        with self.assertRaises(ValueError):
            receiver.change_tls(self.root)
        with self.assertRaises(ValueError):
            receiver.change_tls(self.root, "0.0.0.0")
        with patch.object(receiver.os, "replace", side_effect=OSError):
            with self.assertRaises(OSError):
                receiver.change_tls(self.root, HOST)
        self.assertEqual(receiver.active_tls(self.root), self.root)
        self.start()
        self.assertEqual(self.post(), (201, b"STORED bench.01 7"))

    def test_private_setup(self):
        with self.assertRaises(FileExistsError):
            receiver.setup(self.root, HOST)
        self.assertLess((self.root / "ca.pem").stat().st_size, 1800)
        with self.assertRaises(ValueError):
            receiver.local_address("0.0.0.0")
        with self.assertRaises(ssl.SSLCertVerificationError):
            self.ctx = ssl.create_default_context()
            self.post()
        self.stop()
        (self.root / "token.txt").write_bytes(b"bad")
        with self.assertRaises(ValueError):
            receiver.Receiver(self.root, HOST, 0)


if __name__ == "__main__":
    unittest.main()
