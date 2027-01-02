"""Offline tests.  No listener, receiver credentials or live control files are used."""
from datetime import datetime, timezone
import hmac
import json
import os
from pathlib import Path
import re
import runpy
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
ctl = SimpleNamespace(**runpy.run_path(str(HERE / "Set-UploadTiming.py")))
DEVICE = "a1b2c3d4e5f6"
OTHER = "1234567890ab"
BASE_FILE = None


def as_json(obj):
    return json.dumps(obj).encode()


class Timing(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=HERE)
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.root = self.base / "Stream"
        self.root.mkdir()
        self.folder = self.root / "UploadTiming"
        self.request = self.folder / (DEVICE + ".mode")
        self.receipt = self.folder / (DEVICE + ".applied.json")
        namespace = dict(globals())
        exec("class Route:\n" + (HERE/"stream_timing.inc").read_text(encoding="utf-8"), namespace)
        self.handler = namespace["Route"]()
        self.handler.reply = lambda status, body: (status, body)
        self.handler.server = SimpleNamespace(root=self.root, tokens=[b"fake-other", b"fake-device"],
                                              commit_lock=threading.Lock())

    def poll(self, mode="morning", device=DEVICE, auth="Bearer fake-device", route="/stream-upload-timing"):
        self.handler.path = route
        self.handler.headers = {"X-Device": device, "Authorization": auth, "X-Upload-Applied": mode}
        return self.handler.do_GET()

    def test_no_override_and_unauthenticated(self):
        self.assertIn("no override", ctl.timing(self.root, DEVICE, "status"))
        self.assertEqual(self.poll()[0], 404)
        self.assertFalse(self.folder.exists())
        ctl.timing(self.root, DEVICE, "morning")
        self.assertEqual(self.poll(auth="")[0], 401)
        self.assertEqual(self.poll(auth="Bearer wrong")[0], 401)
        self.assertEqual(self.poll(route="/stream-upload-timing?query=yes")[0], 404)
        self.assertEqual(self.poll(device="../unexpected")[0], 422)
        self.assertEqual(self.poll(device=DEVICE.upper())[0], 422)
        self.assertFalse(self.receipt.exists())

    def test_switch_both_ways_and_acknowledge(self):
        for old, new in (("morning", "near-event"), ("near-event", "morning")):
            ctl.timing(self.root, DEVICE, new)
            self.assertEqual(self.request.read_bytes(), new.encode("ascii"))
            self.assertEqual(self.poll(mode=old), (200, new))
            self.assertIn("Pending", ctl.timing(self.root, DEVICE, "status"))
            report = json.loads(self.receipt.read_bytes())
            self.assertEqual((report["mode"], report["desired"]), (old, new))
            self.assertEqual(self.poll(mode=new), (200, new))
            self.assertIn("Confirmed", ctl.timing(self.root, DEVICE, "status"))
            report["mode"] = new
            report["checked_utc"] = "2000-01-01T00:00:00+00:00"
            self.receipt.write_text(json.dumps(report))
            self.assertIn("Pending", ctl.timing(self.root, DEVICE, "status"))

    def test_independent_devices(self):
        ctl.timing(self.root, DEVICE, "morning")
        self.assertEqual(self.poll(device=OTHER)[0], 404)
        ctl.timing(self.root, OTHER, "near-event")
        self.assertEqual(self.poll(device=OTHER), (200, "near-event"))
        self.assertEqual(self.poll(), (200, "morning"))
        self.assertNotIn(b"fake-device", self.receipt.read_bytes())
        self.assertEqual(len(list(self.folder.iterdir())), 4)

    def test_malformed_modes_and_writer_failure(self):
        for device, mode in (("abc", "morning"), (DEVICE, "off"), (DEVICE, "near-event\n")):
            with self.assertRaises(ValueError):
                ctl.timing(self.root, device, mode)
        ctl.timing(self.root, DEVICE, "morning")
        self.assertEqual(self.poll(mode="bogus"), (200, "morning"))
        self.assertFalse(self.receipt.exists())
        with patch.object(os, "replace", side_effect=PermissionError()):
            self.assertEqual(self.poll(), (200, "morning"))
            with self.assertRaises(PermissionError):
                ctl.timing(self.root, DEVICE, "near-event")
        self.assertEqual(list(self.folder.iterdir()), [self.request])
        self.assertEqual(self.request.read_bytes(), b"morning")
        self.request.write_bytes(b"morning\n")
        self.assertEqual(self.poll()[0], 422)

    def test_refuse_unknown_receiver(self):
        target = self.base / ctl.MODULE
        target.write_bytes(b"# Different receiver build\n")
        for op in ("check", "install", "rollback"):
            with self.assertRaises(ValueError):
                ctl.receiver(target, op)
        self.assertEqual(target.read_bytes(), b"# Different receiver build\n")
        self.assertEqual(len(list(self.base.iterdir())), 2)

    def test_actual_receiver_round_trip(self):
        if BASE_FILE is None:
            self.skipTest("Supply --receiver PATH for integration with an original Stream module.")
        original = BASE_FILE.read_bytes()
        target = self.base / ctl.MODULE
        target.write_bytes(original)
        backup = self.base / (ctl.MODULE + ".before-upload-timing")
        self.assertIn("verified in memory", ctl.receiver(target, "check"))
        self.assertFalse(backup.exists())
        backup.write_bytes(b"unrelated backup")
        with self.assertRaises(ValueError):
            ctl.receiver(target, "install")
        self.assertEqual(target.read_bytes(), original)
        backup.unlink()
        ctl.receiver(target, "install")
        self.assertEqual(backup.read_bytes(), original)
        self.assertEqual(ctl.digest(target.read_bytes()), ctl.UPGRADED)
        self.assertIn("already present", ctl.receiver(target, "install"))
        # Only run the previously verified source copy.  Never call main or start a server.
        module = runpy.run_path(str(target))
        receiver = module["Receiver"]
        stub = object.__new__(receiver)
        stub.reply = self.handler.reply
        stub.server = self.handler.server
        self.handler = stub
        self.assertEqual(self.poll()[0], 404)
        ctl.timing(self.root, DEVICE, "near-event")
        self.assertEqual(self.poll(), (200, "near-event"))
        self.assertEqual(self.poll(mode="near-event"), (200, "near-event"))
        self.assertIn("Confirmed", ctl.timing(self.root, DEVICE, "status"))
        ctl.receiver(target, "rollback")
        self.assertEqual(target.read_bytes(), original)
        self.assertEqual(BASE_FILE.read_bytes(), original)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--receiver":
        BASE_FILE = Path(sys.argv[2])
        del sys.argv[1:]
    unittest.main(verbosity=2)
