"""Read-only integrity check for Stream-04 card copies and a two-slot timing model."""
import argparse
import re
import struct
import zlib
from pathlib import Path


PCM_BYTES = 192000 * 2 * 2
HEADER = struct.pack("<4sI8sIHHIIHH4sI", b"RIFF", PCM_BYTES + 36, b"WAVEfmt ",
                     16, 1, 1, 192000, 384000, 2, 16, b"data", PCM_BYTES)
NAME = re.compile(r"(\d+)_(\d+)_(event|test|pulse)$")


def check_clip(wav):
    name = NAME.fullmatch(wav.stem)
    audio = wav.read_bytes()
    if len(audio) != len(HEADER) + PCM_BYTES or audio[:44] != HEADER:
        raise ValueError("PCM length or WAV header")
    if wav.with_suffix(".crc").read_bytes() != struct.pack("<I", zlib.crc32(audio)):
        raise ValueError("WAV checksum")
    record = wav.with_suffix(".evt").read_bytes()
    if len(record) != 28:
        raise ValueError("event record length")
    up, seq, _, pre, kind, crc = struct.unpack("<qIiIII", record)
    if (zlib.crc32(record[:24]) != crc or (seq, up) != (int(name[1]), int(name[2]))
            or kind != {"event": 0, "test": 1, "pulse": 2}[name[3]]
            or not 0 < pre <= 48128 or pre % 512):
        raise ValueError("event ID, kind, pre-trigger length or checksum")


def audit(root):
    checked = 0
    errors = []
    for boot in sorted([root, *[p for p in root.rglob("*") if p.is_dir()]]):
        if not re.fullmatch("[0-9a-fA-F]{8}", boot.name):
            continue
        # Enumerate sidecars as well to detect an event with no published WAV.
        stems = set()
        for path in boot.iterdir():
            if path.suffix.lower() == ".part":
                errors.append(f"{path}: unfinished file")
            if path.suffix.lower() in (".wav", ".evt", ".crc") and NAME.fullmatch(path.stem):
                stems.add(path.stem)
        for stem in sorted(stems):
            wav = boot / (stem + ".wav")
            try:
                check_clip(wav)
            except (ValueError, OSError) as exc:
                errors.append(f"{wav}: {exc}")
            else:
                checked += 1
    for message in errors:
        print(message)
    print(f"Verified {checked} complete WAV/header/CRC/event sets. Issues: {len(errors)}.")
    return bool(checked) and not errors


def continuous_prefix(write_ms, requested_segments, slots=2):
    """Model uninterrupted two-second chunks from empty slots, stopping at first full queue.

    A slot is occupied from its first sample through verification. One serial writer
    starts as soon as a complete chunk is available and the previous write is done.
    write_ms includes any waiting after that point. No pre-roll, retries or new events.
    """
    releases = []
    writer_free = 0
    for seq in range(requested_segments):
        start = seq * 2000
        releases = [when for when in releases if when > start]
        if len(releases) >= slots:
            return seq * 2, writer_free
        writer_free = max(writer_free, start + 2000) + write_ms[seq % len(write_ms)]
        releases.append(writer_free)
    return requested_segments * 2, writer_free


def replay():
    scenarios = [
        ("1.50 s writes", [1500], (60, 61500)),
        ("2.00 s writes", [2000], (60, 62000)),
        ("2.474 s writes", [2474], (4, 6948)),
        ("one mid-run 5 s stall", [1500, 1500, 5000, 1500], (8, 12500)),
    ]
    for name, costs, expected in scenarios:
        result = continuous_prefix(costs, 30)
        if result != expected:
            raise AssertionError(f"{name}: {result} vs {expected}")
        prefix, drain = result
        print(f"{name}: captured {prefix}/60 s, last admitted segment verified at {drain/1000:g} s (model).")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--card-copy", type=Path, help="STREAM03 or an individual boot directory")
    parser.add_argument("--replay", action="store_true")
    args = parser.parse_args()
    if not (args.card_copy or args.replay):
        parser.error("Choose --replay and/or --card-copy")
    if args.replay:
        replay()
    if args.card_copy and not audit(args.card_copy):
        raise SystemExit(1)
