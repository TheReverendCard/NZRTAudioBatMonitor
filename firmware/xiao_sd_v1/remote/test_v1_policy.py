"""Offline only.  Supply --receiver PATH to verify disposable copies of the two original modules."""
import io
import json
import os
from pathlib import Path
import runpy
import sys
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
ctl = SimpleNamespace(**runpy.run_path(str(HERE / "Set-V1Policy.py")))
api = ctl.v1
DEVICE = "a1b2c3d4e5f6"
SOURCE = None
SIMULATE_LINKS = False


class PolicyTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(dir=HERE)
        self.addCleanup(work.cleanup)
        self.base = Path(work.name)
        self.root = self.base / "Stream"
        self.root.mkdir()
        self.folder = self.root / "UploadTiming"
        self.path = self.folder / (DEVICE + ".policy.json")
        self.receipt = self.folder / (DEVICE + ".policy.applied.json")
        self.handler = SimpleNamespace(server=SimpleNamespace(root=self.root, commit_lock=threading.Lock(),
                                                              tokens=[b"fake-device"]),
                                       reply=lambda status, body: (status, body))
        self.default = api.v1_wire(api.V1_DEFAULT)

    def poll(self, message=None, *, version="1", token="Bearer fake-device", device=DEVICE):
        self.handler.path = "/stream-upload-timing"
        self.handler.headers = {"X-Device": device, "Authorization": token, "X-V1-Policy": version,
                                "X-V1-Applied": self.default if message is None else message}
        if hasattr(self.handler, "do_GET"):
            return self.handler.do_GET()
        return api.v1_route(self.handler, self.folder, device)

    def status(self):
        return json.loads(ctl.policy(self.root, DEVICE, "status"))

    def test_round_trip_and_status(self):
        self.assertEqual(self.poll()[0], 404)
        self.assertEqual(self.status()["applied"], api.V1_DEFAULT)
        ctl.policy(self.root, DEVICE, "set", dict(mode="strict-night", notifications_enabled=True))
        code, wire = self.poll()
        self.assertEqual((code, wire), (200, "P1,1,strict-night,38009,1,2000,120"))
        self.assertEqual(self.status()["state"], "Pending")
        self.poll(wire)
        self.assertEqual(self.status()["state"], "Confirmed")
        report = api.v1_json(self.receipt)
        report["checked_utc"] = "2000-01-01T00:00:00+00:00"
        self.receipt.write_text(json.dumps(report))
        self.assertEqual(self.status()["state"], "Pending")
        self.poll("P1,7,morning,45000,0,3000,11")
        self.assertIn("Superseded", self.status()["state"])
        ctl.policy(self.root, DEVICE, "set", dict(v3_threshold=2500))
        self.assertEqual(self.poll()[1], "P1,8,morning,45000,0,2500,11")
        ctl.policy(self.root, DEVICE, "defaults")
        self.assertEqual(self.poll()[1], "P1,9,near-event,38009,0,2000,120")
        self.assertNotIn(b"fake-device", self.receipt.read_bytes())

    def test_invalid_and_oversized(self):
        for bad in ({"mode": "command"}, {"pulse_milli": 0}, {"pulse_milli": 1000001},
                    {"notifications_enabled": 1}, {"v3_threshold": True}, {"v3_threshold": 10001},
                    {"freshness_seconds": 0}, {"freshness_seconds": 301}, {"url": "ignored"}):
            with self.assertRaises(ValueError):
                ctl.policy(self.root, DEVICE, "set", bad)
        self.assertFalse(self.folder.exists())
        for value in ("", self.default + "\n", "x" * 64, self.default.replace(",0,", ",00,")):
            self.assertEqual(self.poll(value)[0], 422)
        self.assertEqual(self.poll(version="2")[0], 422)
        ctl.policy(self.root, DEVICE, "defaults")
        for raw in (b"{}", b"x" * 4097, b'{"version":1,"version":1}', b"[" * 2000, b"\xff"):
            self.path.write_bytes(raw)
            self.assertEqual(self.poll()[0], 422)
        self.assertFalse(self.receipt.exists())

    def test_failed_write(self):
        ctl.policy(self.root, DEVICE, "defaults")
        with patch.object(os, "replace", side_effect=PermissionError()):
            self.assertEqual(self.poll()[0], 200)
            with self.assertRaises(PermissionError):
                ctl.policy(self.root, DEVICE, "set", dict(mode="morning"))
        self.assertEqual(list(self.folder.iterdir()), [self.path])
        self.assertEqual(self.status()["desired"]["revision"], 1)

    def test_unknown_source(self):
        (self.base / ctl.timing.MODULE).write_text("# unknown")
        sd = self.base / ctl.SD
        sd.write_text("# unknown")
        for action in ("check", "install", "rollback"):
            with self.assertRaises(ValueError):
                ctl.install(sd, action)
        self.assertEqual(len(list(self.base.iterdir())), 3)

    def copy_source(self, legacy=False):
        if not SOURCE:
            self.skipTest("Supply --receiver PATH for integration.")
        sd = self.base / ctl.SD
        stream = self.base / ctl.timing.MODULE
        sd.write_bytes(SOURCE.read_bytes())
        raw = SOURCE.with_name(ctl.timing.MODULE).read_bytes()
        stream.write_bytes(ctl.timing.patched(raw) if legacy else raw)
        return sd, stream

    def test_auth_legacy_install_rollback(self):
        sd, stream = self.copy_source()
        before = [x.read_bytes() for x in (sd, stream)]
        self.assertIn("Verified in memory", ctl.install(sd, "check"))
        backup = sd.with_name(sd.name + ctl.BEFORE)
        backup.write_bytes(b"other")
        with self.assertRaises(ValueError):
            ctl.install(sd, "install")
        self.assertEqual(before, [x.read_bytes() for x in (sd, stream)])
        backup.unlink()
        ctl.install(sd, "install")
        self.assertIn("Already", ctl.install(sd, "install"))
        cls = runpy.run_path(str(stream))["Receiver"]
        stub = object.__new__(cls)
        stub.server, stub.reply = self.handler.server, self.handler.reply
        self.handler = stub
        self.assertEqual(self.poll(token="Bearer bad")[0], 401)
        self.assertEqual(self.poll(device="../invalid")[0], 422)
        self.assertFalse(self.folder.exists())
        ctl.policy(self.root, DEVICE, "defaults")
        ctl.timing.timing(self.root, DEVICE, "morning")
        self.assertEqual(self.poll(), (200, "P1,1,near-event,38009,0,2000,120"))
        self.assertEqual(self.poll(device="f" * 12)[0], 404)
        stub.headers = {"Authorization": "Bearer fake-device", "X-Device": DEVICE,
                        "X-Upload-Applied": "near-event"}
        self.assertEqual(stub.do_GET(), (200, "morning"))
        self.assertIn("Pending", ctl.timing.timing(self.root, DEVICE, "status"))
        ctl.install(sd, "rollback")
        self.assertEqual(before, [x.read_bytes() for x in (sd, stream)])
        self.assertEqual(before, [x.read_bytes() for x in (SOURCE, SOURCE.with_name(stream.name))])

    def test_authenticated_clip_and_replay(self):
        sd, stream = self.copy_source(legacy=True)
        old = stream.read_bytes()
        ctl.install(sd, "install")
        mod = runpy.run_path(str(sd))
        obj = object.__new__(mod["Handler"])
        obj.server = SimpleNamespace(root=self.base, tokens=["fake-device"], commit_lock=threading.Lock())
        obj.connection = SimpleNamespace(settimeout=lambda n: None)
        obj.path = "/clip"
        obj.reply = lambda code, body: setattr(obj, "code", code)
        if SIMULATE_LINKS:
            # Some confined test runners deny NTFS hard links. Exercise only
            # the receipt and idempotency logic with an exclusive-create double.
            def exclusive(source, dest):
                with Path(dest).open("xb") as f:
                    f.write(Path(source).read_bytes())
            substitute = patch.object(os, "link", exclusive)
            substitute.start()
            self.addCleanup(substitute.stop)

        def submit(index, live=None, firmware="1.0.17", pcm=b"\x00\x01", token="Bearer fake-device"):
            name = f"{DEVICE}_night_20270101T101010Z_001_event_20270101T101111Z_{index:05d}.wav"
            obj.headers = {"Authorization": token, "X-Name": name, "Content-Length": str(len(pcm)),
                           "X-FNV1a": mod["fnv"](pcm), "X-Firmware": firmware, "X-Sample-Rate": "192000",
                           "X-Capture-Valid": "1", "X-Start-UTC-Us": "1800000000000000"}
            if live is not None:
                obj.headers["X-Live"] = live
            obj.rfile = io.BytesIO(pcm)
            obj.code = None
            obj.do_POST()
            return obj.code

        def read(index):
            return json.loads(next((self.base / "Clips").rglob(f"*_{index:05d}.wav.json")).read_bytes())

        self.assertEqual(submit(1, "1", token=""), 401)
        self.assertFalse((self.base / "Clips").exists())
        self.assertEqual(submit(1, "1"), 200)
        self.assertIs(read(1)["live"], True)
        self.assertEqual(submit(1, "0"), 200)
        self.assertIs(read(1)["live"], True)
        self.assertEqual(submit(1, "0", pcm=b"\x00\x02"), 409)
        self.assertEqual(submit(2, "0"), 200)
        self.assertIs(read(2)["live"], False)
        self.assertEqual(submit(2, "1"), 200)
        self.assertIs(read(2)["live"], False)
        self.assertEqual(submit(3, None, "1.0.16"), 200)
        self.assertNotIn("live", read(3))
        self.assertEqual(submit(3, "1"), 200)
        self.assertNotIn("live", read(3))
        self.assertEqual(read(3)["firmware"], "1.0.16")
        ctl.install(sd, "rollback")
        self.assertEqual(stream.read_bytes(), old)


if __name__ == "__main__":
    if "--simulate-links" in sys.argv:
        sys.argv.remove("--simulate-links")
        SIMULATE_LINKS = True
        print("Test only.  Using exclusive-create double for hard links.", file=sys.stderr)
    if len(sys.argv) == 3 and sys.argv[1] == "--receiver":
        SOURCE = Path(sys.argv[2])
        del sys.argv[1:]
    unittest.main(verbosity=2)

