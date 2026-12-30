# SPDX-License-Identifier: GPL-3.0-only
"""Offline tests.  No serial device, network, or user configuration required."""
import contextlib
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
        self.ca = "-----BEGIN CERTIFICATE-----\n" + "x" * 130 + "\n-----END CERTIFICATE-----\n"
        (self.root / "ca.pem").write_bytes(self.ca.replace("\n", "\r\n").encode())
        (self.root / "token.txt").write_text(self.token, encoding="ascii")
        self.peers = ["AB" * 32 + "=test.A", "CD" * 32 + "=test.B"]
        self.args = SimpleNamespace(config_dir=self.root, wifi_file=self.wifi,
                                    peer=self.peers, host="192.168.1.6", port=8771)
        self.link = MagicMock()
        self.sent = []

        def send(data):
            self.sent.append(data)
            return len(data)

        self.link.write.side_effect = send
        ssl_mock = patch.object(p.ssl, "SSLContext")
        self.context = ssl_mock.start().return_value
        self.addCleanup(ssl_mock.stop)

    def test_sequence_and_ca_chunks(self):
        steps = p.commands(self.args)
        self.link.read_until.side_effect = [
            b"boot\r\n", b"  -> SITE OK D5-", b"01-r3\r\n",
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
        for response in (b"SITE OK D5-01\n", b"SITE OK D5-02\n", b"site version\r\n", b"SITE ERR bad\n"):
            self.sent.clear()
            self.link.read_until.return_value = response
            with self.assertRaises(p.ProvisionError):
                p.provision(self.link, p.commands(self.args))
            self.assertEqual(self.sent, [b"site version\r"])
        with patch.object(p.time, "monotonic", side_effect=[0, 7]):
            with self.assertRaises(p.ProvisionError):
                p.provision(self.link, p.commands(self.args))

    def test_staging_error_and_unconfirmed_commit(self):
        self.link.read_until.side_effect = [b"SITE OK D5-01-r3\n", b"SITE ERR fail\n"]
        with self.assertRaises(p.ProvisionError):
            p.provision(self.link, p.commands(self.args))
        self.assertEqual(self.sent[-1], b"site begin\r")
        self.link.read_until.side_effect = [b"SITE OK D5-01-r3\n", b"SITE OK\n"]
        with self.assertRaises(p.ProvisionError):
            p.provision(self.link, ["site commit"])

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
        self.link.read_until.side_effect = [b"SITE OK D5-01-r3\n", b"SITE OK\n",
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
