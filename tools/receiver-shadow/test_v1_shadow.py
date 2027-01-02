"""Deterministic local tests. Neither a running receiver nor private recordings are needed."""
from datetime import datetime, timezone
from contextlib import redirect_stderr
import io
import os
from collections import Counter
from unittest.mock import Mock, patch
import hashlib
import importlib.util
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
import wave

import numpy as np

from v1_shadow import MODEL, NOTIFY, PRIORITY, PROFILE, RATE, SCHEMA, Scorer, scan, health
from v1_notifications import Policy, eligibility, read_policy, windows_toast

PROJECT = Path.home() / "Documents" / "ChatGPT" / "Bat Monitor"
if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
    PROJECT = Path(sys.argv.pop(1)).resolve()
NAME = "event_20270101T072355Z_00001.wav"
CAPTURE = int(datetime(2027, 1, 1, 7, 23, 55, tzinfo=timezone.utc).timestamp() * 1e6)


def save(file, samples):
    file.parent.mkdir(exist_ok=True, parents=True)
    with wave.open(str(file), "wb") as f:
        f.setparams((1, 2, RATE, 0, "NONE", ""))
        f.writeframes(samples.tobytes())


def pair(root, data, valid=True):
    wav = root / "112233445566" / "night_20270101T072300Z_aabbccdd" / NAME
    save(wav, data)
    receipt = wav.with_suffix(".wav.json")
    receipt.write_text(json.dumps({
        "schema": "sd104-wifi-receipt-1", "capture_valid": valid,
        "pcm_sha256": hashlib.sha256(data.tobytes()).hexdigest(), "pcm_bytes": data.nbytes,
        "sample_rate": RATE, "start_est_utc_us": str(CAPTURE), "firmware": "XiaoSD-1.0.15"}))
    return wav, receipt


class ShadowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scorer = Scorer(PROJECT)
        cls.samples = np.random.default_rng(20270102).integers(-30000, 30000, RATE + 111, dtype="<i2")

    def test_frozen_reference_and_no_frame_leak(self):
        source = PROJECT / "stream-trial" / "score_wav.py"
        reference = hashlib.sha256(source.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
        self.assertEqual(reference, "acbc0ccec3d44401dab357ec9718f1f2ff31bc2d6117131c37c2799c1b3b5249")
        spec = importlib.util.spec_from_file_location("trial01", source)
        ref = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(ref)
        model = PROJECT / "stream-trial" / "output" / "frame_model.npz"
        self.assertEqual(hashlib.sha256(model.read_bytes()).hexdigest(), MODEL)
        scale = self.scorer.m["sh"] * self.scorer.m["sv"]
        with tempfile.TemporaryDirectory() as temp:
            f = Path(temp) / NAME
            for data in [self.samples, np.zeros(RATE, dtype="<i2"), self.samples]:
                save(f, self.scorer.adjust(data))
                integer = [round(float(logit) / float(scale))
                           for _, logit, _ in ref.stream_scores(f, model)]
                np.testing.assert_array_equal(self.scorer.peaks(data), integer)
        self.assertEqual(self.scorer.assess(self.samples[:RATE-1])[-1], "unknown")
        self.assertEqual(self.scorer.assess(np.zeros(RATE, dtype="<i2"))[-1], "below_alert")

    def test_both_decisions_are_inclusive(self):
        s = Scorer.__new__(Scorer)
        s.mix = lambda _: PRIORITY
        s.peaks = lambda _: np.array([-500, NOTIFY])
        self.assertEqual(s.assess(None)[-1], "would_alert")
        s.peaks = lambda _: np.array([NOTIFY-1])
        self.assertEqual(s.assess(None)[-1], "below_alert")
        s.mix = lambda _: PRIORITY - .01
        self.assertEqual(s.assess(None)[-1], "below_alert")
        s.peaks = lambda _: np.array([NOTIFY])
        self.assertEqual(s.assess(None)[1:], (0, NOTIFY, 1, "would_alert"))
        s.mix = lambda _: None
        self.assertEqual(s.assess(None)[1:], (None, NOTIFY, None, "unknown"))

    def test_replay_retry_and_conflict(self):
        with tempfile.TemporaryDirectory() as temp, sqlite3.connect(":memory:") as db:
            root = Path(temp)
            db.executescript(SCHEMA)
            wav, receipt = pair(root, self.samples)
            original = wav.read_bytes()
            for what in ("periodic", "startup", "bench"):
                receipt.with_name(receipt.name.replace("event", what)).write_text("{}")
            self.assertEqual(scan(db, root, self.scorer, night="20270101"), {"scored": 1, "below_alert": 1, "delivery_replay": 1})
            self.assertEqual(scan(db, root, self.scorer, night="20270101"), {"duplicate": 1})
            self.assertEqual(original, wav.read_bytes())
            self.assertEqual(db.execute("SELECT origin,profile FROM decisions").fetchone(), ("replay", PROFILE))
            pair(root, np.ones(RATE, dtype="<i2"))
            with redirect_stderr(io.StringIO()):
                self.assertEqual(scan(db, root, self.scorer, night="20270101"), {"error": 1})
            self.assertEqual(db.execute("SELECT count(*) FROM decisions").fetchone(), (1,))

    def test_backlog_invalid_missing_and_watch_start(self):
        with tempfile.TemporaryDirectory() as temp, sqlite3.connect(":memory:") as db:
            root = Path(temp)
            db.executescript(SCHEMA)
            wav, receipt = pair(root, self.samples, False)
            self.assertEqual(scan(db, root, self.scorer, since=0), {"invalid_capture": 1})
            pair(root, self.samples)
            self.assertFalse(scan(db, root, self.scorer, since=receipt.stat().st_mtime_ns//1000 + 1))
            save(wav, self.samples[:-1])
            with redirect_stderr(io.StringIO()):
                self.assertEqual(scan(db, root, self.scorer, since=0), {"error": 1})
            pair(root, self.samples)
            receipt.unlink()
            self.assertFalse(scan(db, root, self.scorer, since=0))
            pair(root, self.samples)
            # Use deterministic timestamps independent of the host clock.
            import os
            for target in [wav.parent, receipt]:
                os.utime(target, ns=((CAPTURE+500)*1000, (CAPTURE+500)*1000))
            self.assertEqual(scan(db, root, self.scorer, since=CAPTURE+1)["scored"], 1)
            self.assertEqual(db.execute("SELECT origin FROM decisions").fetchone()[0], "backlog")
            self.assertEqual(scan(db, root, self.scorer, since=CAPTURE+1), {"duplicate": 1})
            with sqlite3.connect(":memory:") as fresh:
                fresh.executescript(SCHEMA)
                self.assertEqual(scan(fresh, root, self.scorer, since=CAPTURE-1)["scored"], 1)
                self.assertEqual(fresh.execute("SELECT origin FROM decisions").fetchone()[0], "arrival")


DEVICE = "112233445566"
LIVE = {"firmware": "XiaoSD-1.0.17", "live": True, "source": "RAM WiFi backup; not a species label"}
RULE = {"version": 1, "revision": 1, "mode": "near-event", "pulse_milli": 38009,
        "notifications_enabled": True, "v3_threshold": 2000, "freshness_seconds": 120}


def stamp(path, us):
    os.utime(path, ns=(us*1000, us*1000))


class NotificationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.executescript(SCHEMA)
        self.scorer = Scorer.__new__(Scorer)
        self.scorer.mix = lambda _: 10
        self.scorer.peaks = lambda _: np.array([NOTIFY])
        self.samples = np.zeros(RATE, dtype="<i2")
        self.wav, self.receipt = pair(self.root, self.samples)
        self.receipt.write_text(json.dumps(json.loads(self.receipt.read_text()) | LIVE))
        stamp(self.receipt, CAPTURE + 5_000_000)
        stamp(self.wav.parent, CAPTURE + 5_000_000)
        self.path = self.root / (DEVICE + ".policy.json")
        self.configure()
        self.mock = Mock()

    def configure(self, **changes):
        self.path.write_text(json.dumps(RULE | changes))
        stamp(self.path, CAPTURE - 1_000_000)
        return read_policy(self.root, DEVICE)

    def evaluate(self, **options):
        kwargs = dict(since=CAPTURE - 10, started=CAPTURE - 5, device=DEVICE, policy_dir=self.root,
                      armed=True, deliver=self.mock, clock=lambda: CAPTURE + 30_000_000)
        return scan(self.db, self.root, self.scorer, **(kwargs | options))

    def test_independent_live_below_priority_and_dedup(self):
        result = self.evaluate()
        self.assertEqual(result["hit_below_priority"], 1)
        self.assertEqual(result["delivery_submitted"], 1)
        self.mock.assert_called_once_with(CAPTURE + 120_000_000)
        self.assertEqual(self.evaluate(), {"duplicate": 1})
        for path in (self.wav, self.receipt):
            path.with_name(path.name.replace("_00001.", "_00002.")).write_bytes(path.read_bytes())
            stamp(path.with_name(path.name.replace("_00001.", "_00002.")), CAPTURE + 8_000_000)
        self.assertEqual(self.evaluate()["delivery_duplicate_audio"], 1)
        self.mock.assert_called_once()

    def test_replay_cannot_notify_even_if_armed(self):
        self.assertEqual(self.evaluate(night="20270101", since=None)["delivery_replay"], 1)
        self.mock.assert_not_called()
        self.assertEqual(self.db.execute("SELECT origin FROM decisions").fetchone()[0], "replay")

    def test_delivery_fail_closed(self):
        p = self.configure()
        def reason(**kwargs):
            values = dict(policy=p, meta=LIVE, capture=CAPTURE, received=CAPTURE+100,
                          now=CAPTURE+200, started=CAPTURE-10, hit=1, armed=True)
            return eligibility(**(values | kwargs))
        self.assertEqual(reason(), "eligible")
        self.assertEqual(reason(policy=self.configure(mode="strict-night")), "eligible")
        self.assertEqual(reason(policy=self.configure(mode="morning")), "non_live")
        self.assertEqual(reason(policy=self.configure(notifications_enabled=False)), "disabled")
        self.assertEqual(reason(armed=False), "disabled")
        self.assertEqual(reason(hit=None), "unknown")
        self.assertEqual(reason(hit=0), "below_alert")
        self.assertEqual(reason(now=CAPTURE+120_000_001), "stale")
        self.assertEqual(reason(started=CAPTURE+1), "backlog")
        self.assertEqual(reason(received=CAPTURE+201), "future_time")
        self.assertEqual(reason(capture=CAPTURE+201), "future_time")
        self.assertEqual(reason(received=CAPTURE-1), "future_time")
        self.assertEqual(reason(meta=LIVE | {"firmware": "XiaoSD-1.0.16"}), "legacy")
        for data in ({"source": "test"}, {"live": 1}, {"live": "true"}, {"live": False}):
            self.assertEqual(reason(meta=LIVE | data), "non_live")
        self.assertEqual(reason(meta={"firmware": "XiaoSD-1.0.17"}), "non_live")
        self.assertEqual(reason(policy=Policy()), "policy_missing")
        self.assertEqual(self.evaluate(started=CAPTURE+1)["delivery_backlog"], 1)
        self.mock.assert_not_called()

    def test_no_permission_no_notification(self):
        self.assertEqual(self.evaluate(armed=False)["delivery_disabled"], 1)
        self.assertEqual(self.evaluate(), {"duplicate": 1})
        self.mock.assert_not_called()

    def test_bad_policy_and_health(self):
        self.path.unlink()
        self.assertEqual(read_policy(self.root, DEVICE), Policy())
        for field, bad in (("version", True), ("v3_threshold", 0), ("freshness_seconds", 301),
                           ("pulse_milli", False), ("notifications_enabled", 1), ("mode", "bench"),
                           ("revision", 0), ("other", 1)):
            self.assertEqual(self.configure(**{field: bad}), Policy("invalid"))
        self.path.write_text('{"version":1,"version":1}')
        self.assertEqual(read_policy(self.root, DEVICE), Policy("invalid"))
        self.assertEqual(self.evaluate()["delivery_policy_invalid"], 1)
        self.mock.assert_not_called()
        self.assertEqual(health(Counter(), True, True, Policy("invalid"))["status"], "degraded")
        self.assertFalse(health(Counter(), True, True, Policy())["notifications_armed"])
        self.assertTrue(health(Counter(), True, True, self.configure())["notifications_armed"])

    def test_custom_threshold_and_config_change(self):
        self.configure(pulse_milli=42000, v3_threshold=2200)
        self.assertEqual(self.evaluate()["below_alert"], 1)
        self.assertEqual(self.db.execute("SELECT priority_cut,v3_cut FROM decisions").fetchone(), (42, 2200))
        self.mock.assert_not_called()

    def test_setting_change_during_score(self):
        def change_policy(_):
            self.configure(notifications_enabled=False, revision=2)
            return np.array([NOTIFY])
        self.scorer.peaks = change_policy
        self.assertEqual(self.evaluate()["delivery_policy_changed"], 1)
        self.mock.assert_not_called()

    def test_no_resend_after_uncertain_delivery(self):
        self.mock.side_effect = OSError("simulated")
        self.assertEqual(self.evaluate()["delivery_error"], 1)
        self.assertEqual(self.evaluate(), {"duplicate": 1})
        self.mock.assert_called_once()

    @unittest.skipUnless(os.name == "nt", "Windows only")
    def test_local_adapter_no_real_delivery(self):
        with patch("v1_notifications.subprocess.run") as run:
            windows_toast(CAPTURE)
        command = run.call_args.args[0]
        self.assertTrue(command[0].endswith("powershell.exe"))
        self.assertIn(str(CAPTURE // 1000), command[-1])
        self.assertIn("ShowBalloonTip", command[-1])
        self.assertNotIn(DEVICE, command[-1])


if __name__ == "__main__":
    unittest.main()
