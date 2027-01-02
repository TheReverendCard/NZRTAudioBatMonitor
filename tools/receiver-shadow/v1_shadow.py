"""V1 read-only replay and watch with optional local Windows notifications."""
import argparse
from collections import Counter
import csv
from datetime import datetime, timezone
import hashlib
import io
import json
from pathlib import Path
import re
import sqlite3
import sys
import subprocess
import time
import wave

import numpy as np

from v1_notifications import (NOTIFY, PRIORITY, Policy, eligibility, read_policy,
                              unique_fields, windows_toast)

RATE = 192000
MODEL = "f9f857b24d21666831e3d5eaa145904003fc2cb0a93a64e59d0f68f4eb69588e"
PINS = {
    # SHA-256 after normalising line endings. Do not run an arbitrary study module.
    "blocks.py": "2fc00165a34e87797f1abdd1518b37f162ebb0bc46c8fa9dc0c09826bb0b5c12",
    "features.py": "2f84a6e15f7e52da9a8ce856a4e8f7316f27fa8a2b20a3b2d3619427c88388a2",
}
# First nine FIR coefficients in V3-DaySleep-01/V3MeshRX/pdm.h, mirrored about tap 8.
TAPS = [-.000571507926978, .00223070038605, .00169296469416, -.0182163567231,
        .030484138165, .00698446472915, -.119975907361, .25890005028, .676942907513]
FIR = np.array(TAPS + TAPS[-2::-1], dtype=np.float64)
PROFILE = "mix53-1s-independent-v3trial01-div8-fir17-v2"
SESSION = re.compile(r"night_[0-9]{8}T[0-9]{6}Z_(?:[0-9]{3}|[0-9a-f]{8})")
EVENT = re.compile(r"event_([0-9]{8}T[0-9]{6}Z)_[0-9]{5}\.wav")
DEVICE = re.compile(r"[0-9a-f]{12}")
VERSION = re.compile(r"XiaoSD-[0-9]+\.[0-9]+\.[0-9]+")
SCHEMA = """
CREATE TABLE IF NOT EXISTS decisions (
    clip_id TEXT NOT NULL, profile TEXT NOT NULL, pcm_sha256 TEXT NOT NULL,
    capture_us INTEGER NOT NULL, receipt_us INTEGER NOT NULL, origin TEXT NOT NULL,
    firmware TEXT NOT NULL, seconds REAL NOT NULL, mix53 REAL, priority_cut REAL NOT NULL,
    priority INTEGER, v3_peak INTEGER, v3_cut INTEGER NOT NULL, would_alert_if_timely INTEGER,
    decision TEXT NOT NULL, model_sha256 TEXT NOT NULL, signature TEXT NOT NULL,
    PRIMARY KEY(clip_id, profile));
CREATE TABLE IF NOT EXISTS watches (source TEXT PRIMARY KEY, since_us INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS notifications_v17 (
    clip_id TEXT NOT NULL, profile TEXT NOT NULL, checked_us INTEGER NOT NULL,
    revision INTEGER NOT NULL, mode TEXT NOT NULL, freshness_seconds INTEGER NOT NULL,
    outcome TEXT NOT NULL, PRIMARY KEY(clip_id,profile));
CREATE TABLE IF NOT EXISTS claims_v17 (
    device TEXT NOT NULL, capture_us INTEGER NOT NULL, pcm_sha256 TEXT NOT NULL,
    PRIMARY KEY(device,capture_us), UNIQUE(device,pcm_sha256));
"""


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Scorer:
    def __init__(self, project):
        study = (project / "PulseMix").resolve()
        for name, digest in PINS.items():
            if sha((study / name).read_bytes().replace(b"\r\n", b"\n")) != digest:
                raise ValueError("Changed PulseMix source " + name)
        model = (project / "stream-trial/output/frame_model.npz").read_bytes()
        if sha(model) != MODEL:
            raise ValueError("Changed Trial 01 frame_model.npz")
        with np.load(io.BytesIO(model), allow_pickle=False) as saved:
            self.m = dict(saved)
        sys.dont_write_bytecode = True
        sys.path.insert(0, str(study))
        try:
            import blocks
            for name in ("blocks", "features"):
                if Path(sys.modules[name].__file__).resolve() != study / (name + ".py"):
                    raise ValueError("Wrong study import " + name)
            self.score_mix = blocks.score
        finally:
            sys.path.pop(0)
        self.window = np.hanning(192)
        self.v3window = np.hanning(513)[:-1].astype("f")
        self.w, self.v = self.m["qw"].astype("i4"), self.m["qv"].astype("i4")

    def mix(self, samples):
        if len(samples) < RATE:
            return None
        first = samples[:RATE].reshape(-1, 192)
        result = float(self.score_mix(abs(np.fft.rfft(first * self.window, axis=1))))
        return result if np.isfinite(result) else None

    def adjust(self, samples):
        # Approximate V3 microphone preprocessing, never rewrite the input.
        return np.rint(np.convolve(samples.astype("f8") / 8, FIR, "same")).clip(
            -32768, 32767).astype("<i2")

    def peaks(self, samples):
        # Bat Monitor stream-trial/score_wav.py, vectorised over complete 512-sample
        # frames. Return the integer accumulators BEFORE the model output scale.
        m = self.m
        if len(samples) < 8 * 512:
            return np.empty(0, dtype="i4")
        x = self.adjust(samples)
        frames = x[:len(x) // 512 * 512].reshape(-1, 512)
        power = np.abs(np.fft.rfft(frames * self.v3window, axis=1))**2
        edges = m["edges"]
        bands = np.stack([np.log1p(power[:, a:b].mean(axis=1))
                          for a, b in zip(edges, edges[1:])], axis=1).astype("f")
        taps = m["taps"]
        end = np.arange(max(taps), len(bands))
        history = bands[end[:, None] - taps].reshape(len(end), -1)
        qx = np.rint((history - m["mean"]) / m["std"] / m["sx"]).clip(-127, 127).astype("i4")
        hidden = np.maximum(qx @ self.w + m["qb"], 0)
        qh = np.rint(hidden * (m["sx"] * m["sw"]) / m["sh"]).clip(0, 127).astype("i4")
        return qh @ self.v + m["qc"]

    def assess(self, samples, priority_cut=PRIORITY, v3_cut=NOTIFY):
        mix = self.mix(samples)
        priority = None if mix is None else int(mix >= priority_cut)
        scores = self.peaks(samples)
        peak = int(scores.max()) if scores.size else None
        if priority is None or peak is None:
            return mix, priority, peak, None, "unknown"
        hit = int(peak >= v3_cut)
        return mix, priority, peak, hit, "would_alert" if hit else "below_alert"


def fingerprint(wav, receipt):
    a, b = wav.stat(), receipt.stat()
    return f"{a.st_size}:{a.st_mtime_ns}:{b.st_size}:{b.st_mtime_ns}"


def check_pair(wav, receipt):
    if receipt.stat().st_size > 16384 or wav.stat().st_size > 3840044:
        raise ValueError("Oversize pair")
    info = json.loads(receipt.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_fields)
    if not isinstance(info, dict) or info.get("schema") != "sd104-wifi-receipt-1":
        raise ValueError("Wrong receipt schema")
    if info.get("capture_valid") is not True:
        return None
    if not VERSION.fullmatch(str(info.get("firmware", ""))) or info.get("sample_rate") != RATE:
        raise ValueError("Unsupported uploader or sample rate")
    us = int(info["start_est_utc_us"])
    if datetime.fromtimestamp(us // 1_000_000, timezone.utc).strftime("%Y%m%dT%H%M%SZ") != EVENT.fullmatch(wav.name)[1]:
        raise ValueError("Capture time mismatch")
    with wave.open(str(wav), "rb") as f:
        if (f.getnchannels(), f.getframerate(), f.getsampwidth(), f.getcomptype()) != (1, RATE, 2, "NONE"):
            raise ValueError("Expected mono 192 kHz PCM16")
        if not 0 < f.getnframes() <= 10 * RATE:
            raise ValueError("Invalid recording length")
        raw = f.readframes(f.getnframes())
        if len(raw) != f.getnframes()*2 or wav.stat().st_size != len(raw)+44:
            raise ValueError("Incomplete receiver WAV")
    if len(raw) != info.get("pcm_bytes") or sha(raw) != info.get("pcm_sha256"):
        raise ValueError("PCM verification failed")
    return info, us, np.frombuffer(raw, "<i2")


def now_us():
    return time.time_ns() // 1000


def record(db, row, policy, outcome, checked, device, deliver):
    key, profile, pcm, capture = row[:4]
    with db:
        inserted = db.execute("INSERT OR IGNORE INTO decisions VALUES(" +
                              ",".join(["?"] * len(row)) + ")", row).rowcount
        if not inserted:
            return None
        if outcome == "eligible":
            reserved = db.execute("INSERT OR IGNORE INTO claims_v17 VALUES(?,?,?)",
                                  (device, capture, pcm)).rowcount
            outcome = "reserved" if reserved else "duplicate_audio"
        db.execute("INSERT INTO notifications_v17 VALUES(?,?,?,?,?,?,?)",
                   (key, profile, checked, policy.revision, policy.mode, policy.freshness, outcome))
    if outcome == "reserved":
        # Durable reservation first. A crash may lose a toast, never resend it.
        try:
            deliver(capture + policy.freshness * 1_000_000)
            outcome = "submitted"
        except (OSError, subprocess.SubprocessError, KeyError):
            outcome = "error"
        with db:
            db.execute("UPDATE notifications_v17 SET outcome=? WHERE clip_id=? AND profile=?",
                       (outcome, key, profile))
    return outcome


def scan(db, clips, scorer, *, night=None, since=None, device=None, started=None,
         policy_dir=None, armed=False, deliver=windows_toast, clock=now_us):
    policy_dir = policy_dir or clips.parent / "Stream" / "UploadTiming"
    if since is None or night is not None:
        started = None
    elif started is None:
        started = since
    counts = Counter()
    for d in sorted(clips.glob(device or "*")):
        if not DEVICE.fullmatch(d.name) or not d.is_dir() or d.is_symlink():
            continue
        for folder in sorted(d.glob("night_" + (night or "") + "*"), reverse=since is not None):
            if not SESSION.fullmatch(folder.name) or folder.is_symlink() or not folder.is_dir():
                continue
            if since is not None and folder.stat().st_mtime_ns // 1000 < since:
                continue
            for receipt in sorted(folder.glob("event_*.wav.json"), reverse=since is not None):
                wav = receipt.with_suffix("")
                if not EVENT.fullmatch(wav.name):
                    continue
                key = wav.relative_to(clips).as_posix()
                try:
                    if receipt.is_symlink() or wav.is_symlink() or not wav.resolve().is_relative_to(clips.resolve()):
                        raise ValueError("Unexpected path")
                    received = receipt.stat().st_mtime_ns // 1000
                    if since is not None and received < since:
                        continue
                    sig = fingerprint(wav, receipt)
                    old = db.execute("SELECT pcm_sha256,signature FROM decisions WHERE clip_id=? AND profile=?",
                                     (key, PROFILE)).fetchone()
                    if old and old[1] == sig and since is not None:
                        counts["duplicate"] += 1
                        continue
                    pair = check_pair(wav, receipt)
                    if pair is None:
                        counts["invalid_capture"] += 1
                        continue
                    meta, us, samples = pair
                    if old:
                        if old[0] != meta["pcm_sha256"]:
                            raise ValueError("Conflicting replacement")
                        counts["duplicate"] += 1
                        continue
                    policy = read_policy(policy_dir, d.name) if started is not None else Policy("replay")
                    mix, priority, peak, hit, decision = scorer.assess(samples, policy.priority, policy.threshold)
                    if sig != fingerprint(wav, receipt):
                        raise ValueError("Pair changed during scoring")
                    checked = clock()
                    outcome = eligibility(policy, meta, us, received, checked, started, hit, armed and device == d.name)
                    if outcome == "eligible" and read_policy(policy_dir, d.name) != policy:
                        outcome = "policy_changed"
                    origin = "replay" if started is None else ("backlog" if us < started else "arrival")
                    row = (key, PROFILE, meta["pcm_sha256"], us, received, origin, meta["firmware"],
                           len(samples) / RATE, mix, policy.priority, priority, peak,
                           policy.threshold, hit, decision, MODEL, sig)
                    result = record(db, row, policy, outcome, checked, d.name, deliver)
                    if result is None:
                        counts["duplicate"] += 1
                    else:
                        counts[decision] += 1
                        counts["scored"] += 1
                        if priority:
                            counts["priority"] += 1
                        if hit and not priority:
                            counts["hit_below_priority"] += 1
                        counts["delivery_" + result] += 1
                except (OSError, ValueError, KeyError, TypeError, RecursionError, OverflowError, wave.Error, EOFError) as exc:
                    counts["error"] += 1
                    print(f"{key} unavailable ({type(exc).__name__})", file=sys.stderr)
    return counts


def health(counts, watching, armed, policy):
    status = "degraded" if (counts["error"] or counts["unknown"] or counts["delivery_error"]
                            or armed and policy.status != "ok") else "ok"
    return {"utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
            "status": status, "profile": PROFILE,
            "mode": "watch" if watching else "replay", "scan": dict(counts),
            "policy": policy.status, "revision": policy.revision, "upload_mode": policy.mode,
            "v3_threshold": policy.threshold, "priority_cut": policy.priority,
            "freshness_seconds": policy.freshness,
            "notifications_armed": bool(watching and armed and policy.enabled and
                                        policy.mode in ("near-event", "strict-night"))}


def backup_root(home):
    config = home / "Bat" / "bat_config.json"
    if config.exists():
        receiver = json.loads(config.read_text(encoding="utf-8-sig"))["receiver"]
        return home / "Bat" / (receiver.get("backup_root") or "WiFi_Backup")
    return home / "Bat" / "WiFi_Backup"


def main():
    home = Path.home() / "Documents"
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--project", type=Path, default=home / "ChatGPT" / "Bat Monitor")
    p.add_argument("--clips", type=Path, help="Receiver Clips folder (defaults to local Bat config)")
    p.add_argument("--policy-dir", type=Path, help="Stream/UploadTiming beside Clips by default")
    p.add_argument("--allow-notifications", action="store_true",
                   help="Allow this device to request local toasts via its policy during --watch")
    p.add_argument("--ledger", type=Path, required=True)
    p.add_argument("--device", help="Optional 12-character lowercase receiver device folder")
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--night", help="Replay a receiver session date YYYYMMDD in UTC")
    mode.add_argument("--watch", action="store_true", help="Watch only arrivals from first start")
    p.add_argument("--poll", type=int, default=30)
    p.add_argument("--csv", type=Path, help="Create a new private all-ledger CSV after replay")
    args = p.parse_args()
    if args.night is not None:
        try:
            if not re.fullmatch(r"[0-9]{8}", args.night):
                raise ValueError
            datetime.strptime(args.night, "%Y%m%d")
        except ValueError:
            p.error("Use an eight-digit UTC folder date, for example 20270101")
    if args.device and not DEVICE.fullmatch(args.device):
        p.error("Invalid device folder")
    if args.poll < 5 or args.watch and args.csv:
        p.error("Use at least five seconds between polls. CSV export is replay-only.")
    if args.allow_notifications and not (args.watch and args.device):
        p.error("Local notifications require --watch and exactly one --device.")
    args.clips = args.clips or backup_root(home) / "Clips"
    args.policy_dir = args.policy_dir or args.clips.parent / "Stream" / "UploadTiming"
    if not args.clips.is_dir():
        p.error("Missing receiver Clips folder")
    if any(f and f.resolve().is_relative_to(args.clips.resolve()) for f in (args.ledger, args.csv)):
        p.error("Keep outputs outside the receiver Clips tree")
    if args.csv and (args.csv.exists() or args.csv.resolve() == args.ledger.resolve()):
        p.error("Choose a fresh CSV path separate from the ledger")
    start = time.time_ns() // 1000
    scorer = Scorer(args.project)
    args.ledger.parent.mkdir(parents=True, exist_ok=True)
    with sqlite3.connect(args.ledger, timeout=10) as db:
        db.executescript(SCHEMA)
        since = None
        if args.watch:
            source = str(args.clips.resolve()) + "|" + (args.device or "*")
            db.execute("INSERT OR IGNORE INTO watches VALUES (?,?)", (source, start))
            db.commit()
            since = db.execute("SELECT since_us FROM watches WHERE source=?", (source,)).fetchone()[0]
        while True:
            counts = scan(db, args.clips, scorer, night=args.night, since=since, device=args.device,
                          started=start, policy_dir=args.policy_dir, armed=args.allow_notifications)
            if args.watch and args.device:
                policy = read_policy(args.policy_dir, args.device)
            else:
                policy = Policy("multiple" if args.watch else "replay")
            print(json.dumps(health(counts, args.watch, args.allow_notifications, policy),
                             sort_keys=True), flush=True)
            if not args.watch:
                break
            time.sleep(args.poll)
        if args.csv:
            with args.csv.open("x", encoding="utf-8", newline="") as file:
                cur = db.execute("SELECT d.*,n.checked_us,n.revision,n.mode,n.freshness_seconds,n.outcome "
                                 "FROM decisions d LEFT JOIN notifications_v17 n USING(clip_id,profile) "
                                 "ORDER BY d.capture_us,d.clip_id,d.profile")
                writer = csv.writer(file)
                writer.writerow([col[0] for col in cur.description])
                writer.writerows(cur)
    if not counts:
        print("No matching triggered receipts for this date and device.", file=sys.stderr)
        return 2
    return 1 if counts["error"] or counts["unknown"] else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass
