"""Deterministic local tests. Neither a running receiver nor private recordings are needed."""
from datetime import datetime, timezone
from contextlib import redirect_stderr
import io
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

from v1_shadow import MODEL, NOTIFY, PRIORITY, PROFILE, RATE, SCHEMA, Scorer, scan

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
        self.assertEqual(self.scorer.assess(np.zeros(RATE, dtype="<i2"))[-1], "below_priority")

    def test_both_decisions_are_inclusive(self):
        s = Scorer.__new__(Scorer)
        s.mix = lambda _: PRIORITY
        s.peaks = lambda _: np.array([-500, NOTIFY])
        self.assertEqual(s.assess(None)[-1], "would_alert")
        s.peaks = lambda _: np.array([NOTIFY-1])
        self.assertEqual(s.assess(None)[-1], "below_alert")
        s.mix = lambda _: PRIORITY - .01
        self.assertEqual(s.assess(None)[-1], "below_priority")

    def test_replay_retry_and_conflict(self):
        with tempfile.TemporaryDirectory() as temp, sqlite3.connect(":memory:") as db:
            root = Path(temp)
            db.executescript(SCHEMA)
            wav, receipt = pair(root, self.samples)
            original = wav.read_bytes()
            for what in ("periodic", "startup", "bench"):
                receipt.with_name(receipt.name.replace("event", what)).write_text("{}")
            self.assertEqual(scan(db, root, self.scorer, night="20270101"), {"scored": 1, "below_priority": 1})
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


if __name__ == "__main__":
    unittest.main()
