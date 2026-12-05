"""Create derived pass WAVs from sample-identical overlaps after RT/V3 daily intake."""
import argparse
import hashlib
import json
import os
import re
import tempfile
import wave
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path


RATE = 192000
PROBE = 512  # bytes; uniqueness and full overlap are checked separately


@dataclass
class Clip:
    path: Path
    group: tuple
    seq: int
    utc: float
    clock: float
    precision: float
    digest: str
    hash_wav: bool


def load_source(side):
    d = json.loads(side.read_text(encoding="utf-8-sig"))
    path = side.with_suffix("").with_suffix(".wav")
    if side.name.endswith(".v3.json"):
        if d["kind"] not in ("event", "pulse"):
            return None
        boot = str(d["boot"]).upper()
        seq = int(d["sequence"])
        if not re.fullmatch(r"[0-9A-F]{8}", boot) or path.stem.upper() != f"V3_{boot}_{seq:08}_{d['kind']}".upper():
            raise ValueError(f"Unexpected V3 identity: {path.name}")
        clock = d["trigger_uptime_ms"]/1000 - d["pre_samples"]/RATE
        return Clip(path, ("V3", boot), seq, d["utc_start"], clock, .050, d["wav_sha256"], True)
    session, run, seq = d["rt_event_id"].split(":")
    device = str(d["device"]).lower()
    if not re.fullmatch("[0-9a-f]{12}", device) or not re.fullmatch("[0-9a-fA-F]{8}", session):
        raise ValueError(f"Unexpected RT identity: {path.name}")
    if not path.stem.lower().endswith(f"_rt_{session.lower()}_{int(run)}_{int(seq)}"):
        raise ValueError(f"Receipt identity differs from filename: {path.name}")
    return Clip(path, ("RT", device, session.upper(), str(int(run))), int(seq), d["utc_start"],
                d["utc_start"], 1.001, d["pcm_sha256"], False)


def pcm(clip):
    with wave.open(str(clip.path), "rb") as src:
        if (src.getnchannels(), src.getsampwidth(), src.getframerate(), src.getcomptype()) != (1, 2, RATE, "NONE"):
            raise ValueError(f"Unexpected format: {clip.path}")
        samples = src.readframes(src.getnframes())
        if len(samples) != 2*src.getnframes():
            raise ValueError(f"Short source: {clip.path}")
    data = clip.path.read_bytes() if clip.hash_wav else samples
    if hashlib.sha256(data).hexdigest() != clip.digest:
        raise ValueError(f"Source differs from intake receipt: {clip.path}")
    return samples


def file_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def overlap_samples(a, b, elapsed, tolerance):
    # Fractional timing in RT receipts is unavailable. PCM proves the join.
    probe = b[:PROBE]
    if len(probe) != PROBE or len(set(probe)) < 8:
        return 0
    pos = a.find(probe)
    if pos <= 0 or pos % 2 or a.find(probe, pos+1) != -1:
        return 0
    size = len(a) - pos
    if size < 2*(RATE//50) or size >= len(b) or abs(pos/(2*RATE)-elapsed) > tolerance:
        return 0
    return size//2 if a[pos:] == b[:size] else 0


def publish(chain, out):
    first = chain[0][0]
    stem = "_".join([*first.group, str(first.seq), str(chain[-1][0].seq)])
    out.mkdir(parents=True, exist_ok=True)
    destination = out/stem
    with tempfile.TemporaryDirectory(dir=out, prefix=".joining-") as tmp:
        stage = Path(tmp)/stem
        stage.mkdir()
        name = stem+".wav"
        sources = []
        total = 0
        with wave.open(str(stage/name), "wb") as dst:
            dst.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            for clip, overlap in chain:
                audio = pcm(clip)
                sources.append({"file":clip.path.name, "sequence":clip.seq, "utc_start_as_recorded":clip.utc,
                                "source_sha256":clip.digest, "hash_covers":"wav" if clip.hash_wav else "pcm",
                                "first_sample_in_joined_wav":total-overlap, "overlap_samples":overlap,
                                "source_samples":len(audio)//2})
                dst.writeframesraw(audio[2*overlap:])
                total += len(audio)//2-overlap
        # Verify each original can be reconstructed bit-for-bit at its recorded offset.
        with wave.open(str(stage/name), "rb") as check:
            if check.getnframes() != total:
                raise ValueError("Wrong output sample count")
            for (clip, _), row in zip(chain, sources):
                check.setpos(row["first_sample_in_joined_wav"])
                if check.readframes(row["source_samples"]) != pcm(clip):
                    raise ValueError(f"Output does not reproduce {clip.path}")
        info = {"schema":"matched-audio-join-1", "recorder_session":list(first.group), "sample_rate":RATE,
                "utc_start_as_recorded":first.utc, "samples":total, "wav_sha256":file_hash(stage/name),
                "sources":sources}
        manifest = "sources.json"
        (stage/manifest).write_text(json.dumps(info,indent=2)+"\n",encoding="utf8")
        try:
            os.rename(stage, destination)
        except OSError:
            if not destination.is_dir():
                raise
            if ((destination/manifest).read_bytes() != (stage/manifest).read_bytes()
                    or file_hash(destination/name) != info["wav_sha256"]):
                raise ValueError(f"Different existing derivative: {destination}")
        return name, total


def join_day(day, out):
    groups = defaultdict(list)
    for subdir, ext in [("XiaoRT", ".rt.json"), ("XiaoV3", ".v3.json")]:
        for side in (day/(subdir+day.name)).glob("*"+ext):
            item = load_source(side)
            if item:
                groups[item.group].append(item)
    products = []
    for clips in groups.values():
        previous = None
        tail = b""
        chain = []
        for clip in sorted(clips,key=lambda c:c.seq):
            overlap = 0
            current = b""
            if previous:
                if previous.seq == clip.seq:
                    raise ValueError(f"Conflicting sequence: {clip.path}")
                elapsed = clip.clock-previous.clock
                if -clip.precision <= elapsed <= 2+clip.precision:
                    current = pcm(clip)
                    overlap = overlap_samples(tail or pcm(previous), current, elapsed, clip.precision)
            if not overlap:
                if len(chain)>1:
                    products.append(publish(chain,out/day.name))
                chain = []
            chain.append((clip, overlap))
            previous, tail = clip, current
        if len(chain)>1:
            products.append(publish(chain,out/day.name))
    return products


if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("bat_root",type=Path)
    p.add_argument("output",type=Path,help="Separate review output directory")
    p.add_argument("nights",nargs="+",help="Night folder dates, YYYYMMDD")
    args=p.parse_args()
    if any(not re.fullmatch(r"\d{8}",d) or not (args.bat_root/d).is_dir() for d in args.nights):
        p.error("Expected an existing nightly directory for each YYYYMMDD")
    for d in args.nights:
        day=(args.bat_root/d).resolve()
        if args.output.resolve()==day or day in args.output.resolve().parents or day==(args.output/d).resolve():
            p.error("Keep review output outside the nightly intake directories")
        for name,count in join_day(day,args.output):
            print(f"{d} {name} {count/RATE:.6f} s")
