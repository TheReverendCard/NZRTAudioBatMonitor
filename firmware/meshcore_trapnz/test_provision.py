# SPDX-License-Identifier: GPL-3.0-only
"""Offline tests.  No serial device, network, or user configuration required."""
import contextlib
import hashlib
import io
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

import provision as p


class ProvisionTests(unittest.TestCase):
    def setUp(self):
        sandbox = TemporaryDirectory()
        self.addCleanup(sandbox.cleanup)
        self.root = Path(sandbox.name)
        self.wifi = self.root / "input"
        self.wifi.write_text("SSID: café\nPassword: demo phrase\n", encoding="utf-8")
        self.token = "a1" * 32
        self.der = bytes(range(128))
        self.ca = p.ssl.DER_cert_to_PEM_cert(self.der)
        (self.root / "ca.pem").write_bytes(self.ca.replace("\n", "\r\n").encode())
        (self.root / "token.txt").write_text(self.token, encoding="ascii")
        self.peers = ["AB" * 32 + "=test.A", "CD" * 32 + "=test.B"]
        self.args = SimpleNamespace(config_dir=self.root, wifi_file=self.wifi,
                                    peer=self.peers, receiver_only=False, host="192.168.1.6", port=8771)
        self.common = ["--config-dir", str(self.root), "--host", self.args.host]
        self.link = MagicMock()
        self.sent = []

        def send(data):
            self.sent.append(data)
            return len(data)

        self.link.write.side_effect = send
        ssl_mock = patch.object(p.ssl, "SSLContext")
        self.context = ssl_mock.start().return_value
        self.addCleanup(ssl_mock.stop)
        self.context.get_ca_certs.return_value = [self.der]

    def test_sequence_and_ca_chunks(self):
        steps = p.commands(self.args)
        self.link.read_until.side_effect = [
            b"boot\r\n", b"  -> SITE OK D5-", b"01-r5\r\n",
            *([b"SITE OK\n"] * (len(steps) - 1)), b"  -> SITE OK saved reboot\r\n",
        ]
        p.provision(self.link, steps)
        self.assertEqual(self.sent[:2], [b"site version\r", b"site begin\r"])
        self.assertTrue(all(cmd.endswith(b"\r") and b"\n" not in cmd for cmd in self.sent))
        self.assertEqual(self.sent[-1], b"site commit\r")
        self.assertIn("site ssid " + "café".encode().hex(), steps)
        self.assertIn("site wifi " + b"demo phrase".hex(), steps)
        self.assertIn("site token " + self.token, steps)
        self.assertIn("site host 192.168.1.6 8771", steps)
        self.assertIn("site peer " + "cd" * 32 + " test.B", steps)
        self.assertFalse(any("ota-key" in s for s in steps))
        chunks = [bytes.fromhex(s[8:]) for s in steps if s.startswith("site ca ")]
        self.assertTrue(all(1 <= len(c) <= 60 for c in chunks))
        self.assertEqual(b"".join(chunks), self.ca.encode())
        self.context.load_verify_locations.assert_called_once_with(cadata=self.ca)

    def test_refuse_wrong_device_echo_error_or_timeout(self):
        for response in (b"SITE OK D5-01-r4\n", b"SITE OK D5-01-r3\n", b"SITE OK D5-01\n", b"SITE OK D5-02\n",
                         b"site version\r\n", b"SITE ERR bad\n"):
            self.sent.clear()
            self.link.read_until.return_value = response
            with self.assertRaises(p.ProvisionError):
                p.provision(self.link, p.commands(self.args))
            self.assertEqual(self.sent, [b"site version\r"])
        with patch.object(p.time, "monotonic", side_effect=[0, 7]):
            with self.assertRaises(p.ProvisionError):
                p.provision(self.link, p.commands(self.args))

    def test_staging_error_and_unconfirmed_commit(self):
        self.link.read_until.side_effect = [b"SITE OK D5-01-r5\n", b"SITE ERR fail\n"]
        with self.assertRaises(p.ProvisionError):
            p.provision(self.link, p.commands(self.args))
        self.assertEqual(self.sent[-1], b"site begin\r")
        for commit in ("site commit", "site commit receiver-only"):
            self.link.read_until.side_effect = [b"SITE OK D5-01-r5\n", b"SITE OK\n"]
            with self.assertRaises(p.ProvisionError):
                p.provision(self.link, [commit])

    def test_receiver_only_after_rotation(self):
        rotated = self.root / "rotated"
        rotated.mkdir()
        (rotated / "ca.pem").write_bytes(self.ca.encode())
        (self.root / "ca.pem").write_bytes(b"obsolete")
        self.args.receiver_only = True
        with self.assertRaises(p.ProvisionError):
            p.commands(self.args)
        self.args.peer = None
        with patch.object(p.receiver, "active_tls", return_value=rotated) as active:
            steps = p.commands(self.args)
        active.assert_called_once_with(self.root)
        self.assertIn("site token " + self.token, steps)
        self.assertFalse(any(s.startswith("site peer") for s in steps))
        self.assertEqual(steps[-1], "site commit receiver-only")

    def test_explicit_modes(self):
        peer = ["--peer", self.peers[0]]
        usb = ["--serial", "mock"]
        for invalid in (usb, peer, ["--receiver-only"], usb + ["--receiver"],
                        usb + ["--receiver-only"] + peer,
                        ["--admin-plan", "--receiver-only"], ["--admin-plan"] + peer,
                        ["--admin-plan"] + usb, ["--admin-plan", "--wifi-file", "mock"]):
            with self.subTest(invalid=invalid), contextlib.redirect_stderr(io.StringIO()), \
                    self.assertRaises(SystemExit):
                p.main(self.common + invalid)

    def test_usb_modes(self):
        port = MagicMock()
        port.Serial.return_value.__enter__.return_value = self.link
        for mode, count, commit in [
            (["--receiver-only"], 0, b"site commit receiver-only\r"),
            (["--peer", self.peers[0], "--peer", self.peers[1]], 2, b"site commit\r"),
        ]:
            self.sent.clear()
            chunks = (len(self.ca) + 59) // 60
            self.link.read_until.side_effect = [
                b"SITE OK D5-01-r5\n", *([b"SITE OK\n"] * (5 + chunks + count)),
                b"SITE OK saved reboot\n",
            ]
            with patch.dict("sys.modules", {"serial": port}), patch.object(p.time, "sleep"), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(p.main(self.common + mode + ["--serial", "mock",
                                         "--wifi-file", str(self.wifi)]), 0)
            self.assertEqual(sum(s.startswith(b"site peer ") for s in self.sent), count)
            self.assertEqual(self.sent[-1], commit)

    def test_admin_plan_public_only(self):
        rotated = self.root / "rotated"
        rotated.mkdir()
        (rotated / "ca.pem").write_bytes(self.ca.replace("\n", "\r\n").encode())
        (self.root / "ca.pem").write_bytes(b"obsolete")
        stdout, stderr = io.StringIO(), io.StringIO()
        with patch.object(p.receiver, "active_tls", return_value=rotated) as active, \
                patch.object(Path, "read_text", side_effect=AssertionError), \
                patch.object(p, "wifi_bytes", side_effect=AssertionError), \
                patch.dict("sys.modules", {"serial": None}), \
                contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            self.assertEqual(p.main(self.common + ["--admin-plan"]), 0)
        active.assert_called_once_with(self.root)
        lines = self.ca.splitlines()[1:-1]
        self.assertEqual(stdout.getvalue().splitlines(), [
            "rx begin 192.168.1.6 8771",
            *(f"rx ca {i} {line}" for i, line in enumerate(lines)), "rx test", "rx status"])
        self.assertIn(hashlib.sha256(self.ca.encode()).hexdigest()[:16], stderr.getvalue())
        self.assertNotIn(self.token, stderr.getvalue())

    def test_invalid_admin_plan_prints_no_commands(self):
        for extra in (["--host", "127.0.0.1"], ["--port", "0"], ["--port", "65536"], []):
            if not extra:
                (self.root / "ca.pem").write_bytes(b"not a public certificate")
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(p.main(self.common + ["--admin-plan"] + extra), 1)
            self.assertEqual(stdout.getvalue(), "")

    def test_strict_canonical_ca(self):
        oversized = p.ssl.DER_cert_to_PEM_cert(b"x" * 1400)
        for invalid in (self.ca * 2, self.ca.rstrip(), self.ca + "\n", oversized,
                        self.ca.replace("BEGIN", "BOGUS"), self.ca.replace("AAEC", "AA!C"),
                        self.ca.replace("AAEC", "AA\nEC"), self.ca.replace("AAEC", "AA EC")):
            (self.root / "ca.pem").write_bytes(invalid.encode())
            with self.assertRaises(p.ProvisionError):
                p.active_ca(self.root)
        (self.root / "ca.pem").write_bytes(self.ca.encode())
        self.context.get_ca_certs.return_value = []  # Leaf certificate only.
        with self.assertRaises(p.ProvisionError):
            p.active_ca(self.root)

    def test_wifi_input(self):
        self.wifi.write_bytes(b"local ssid\r\n sample pass \r\n")
        self.assertEqual(p.wifi_bytes(self.wifi), (b"local ssid", b" sample pass "))
        with patch.object(p.getpass, "getpass", side_effect=["test", "demo phrase"]):
            self.assertEqual(p.wifi_bytes(None), (b"test", b"demo phrase"))
        for invalid in ("ä" * 17 + "\npassphrase", "name\nshort", "name\n" + "x"*64,
                        "name\npassphrase\nextra", "SSID: test\npassphrase"):
            self.wifi.write_text(invalid, encoding="utf8")
            with self.assertRaises(p.ProvisionError):
                p.commands(self.args)

    def test_private_host_and_bindings(self):
        for key, invalid in [
            ("host", "127.0.0.1"), ("host", "172.32.1.15"), ("host", "192.0.2.1"),
            ("port", 0), ("port", 65536), ("peer", []), ("peer", self.peers * 3),
            ("peer", [self.peers[0], "ab"*32 + "=other"]),
            ("peer", [self.peers[0], "dd"*32 + "=test.A"]),
            ("peer", ["00"*32 + "=test"]), ("peer", ["ff"*32 + "=bad/ID"]),
            ("peer", ["ff"*32 + "=" + "s"*49]),
        ]:
            with patch.object(self.args, key, invalid), self.assertRaises(p.ProvisionError):
                p.commands(self.args)

    def test_invalid_token_or_pem(self):
        self.context.load_verify_locations.side_effect = ValueError("invalid test data")
        with self.assertRaisesRegex(p.ProvisionError, "certificate"):
            p.commands(self.args)
        for invalid in ("", "g"*64, "1"*63, "0"*64, "A"*64, "a"*64 + "\n"):
            (self.root / "token.txt").write_text(invalid, encoding="ascii")
            with self.assertRaisesRegex(p.ProvisionError, "token"):
                p.commands(self.args)

    def test_no_secret_logging(self):
        port = MagicMock()
        port.Serial.return_value.__enter__.return_value = self.link
        self.link.read_until.side_effect = [b"SITE OK D5-01-r5\n", b"SITE OK\n",
                                            b"SITE ERR " + self.token.encode() + b"\n"]
        output = io.StringIO()
        with patch.dict("sys.modules", {"serial": port}), patch.object(p.time, "sleep"), \
                contextlib.redirect_stderr(output), contextlib.redirect_stdout(output):
            result = p.main(["--serial", "mock", "--config-dir", str(self.root),
                             "--host", self.args.host, "--peer", self.peers[0],
                             "--wifi-file", str(self.wifi)])
        self.assertEqual(result, 1)
        self.assertNotIn(self.token, output.getvalue())
        self.assertNotIn("demo phrase", output.getvalue())
        self.assertNotIn("café", output.getvalue())
        self.assertNotIn("café".encode().hex(), output.getvalue())
        self.assertNotIn(b"site commit\r", self.sent)


if __name__ == "__main__":
    unittest.main()
