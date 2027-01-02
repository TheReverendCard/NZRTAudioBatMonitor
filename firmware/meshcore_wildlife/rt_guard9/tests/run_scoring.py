"""Compare two V2 nzrt source folders offline.  No hardware or network access."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import random
import subprocess
import tempfile
import wave

# GUARD8U reference headers, with LF line endings.
REFERENCE = {
    "DeliveryPolicy.h": "f14244b244697b3afaf886e045ffa4dd5b483d388685380c5ae97012fcce2980",
    "pulse_train.h": "adaf6d2b710de61169243e06ac3f8869fbacd8476934f49f0e04890c3e2b62a7",
    "V3Scorer.h": "22bceb5507f542b1176d681fc8a789d37eca3ff4f0dccc82e0dee9b2c6e2e73b",
    "PulseMixFull.h": "f9345ec5ac3f13616bd0be0aaeb719c880981ab763298effbefabee3b066b42a",
    "model.h": "d9cf3d94f5aec64d9df2188ec8f5a7af332b5bcd3ce3cb2452631dd63a393179",
}


def build(base, candidate, compiler, folder):
    src = {}
    for name, expected in REFERENCE.items():
        data = (base / name).read_bytes().replace(b"\r\n", b"\n")
        if sha256(data).hexdigest() != expected:
            raise ValueError("Different GUARD8U reference header  " + name)
        if name in ("DeliveryPolicy.h", "pulse_train.h", "model.h"):
            if (candidate / name).read_bytes().replace(b"\r\n", b"\n") != data:
                raise ValueError("Changed reference policy or model  " + name)
        src[name] = data.decode("utf8")
    ref = src["V3Scorer.h"].replace("class Scorer {", "class Guard8V3 {")
    ref += "\n" + src["PulseMixFull.h"].replace("namespace pm {", "namespace pm8 {")
    (folder / "Guard8.h").write_text(ref, encoding="utf8")
    exe = folder / ("check.exe" if os.name == "nt" else "check")
    check = Path(__file__).resolve().with_name("check.cpp")
    if Path(compiler).stem.lower() == "cl":
        cmd = [compiler, "/nologo", "/O2", "/fp:precise", "/std:c++17", "/EHsc",
               "/I" + str(candidate), "/I" + str(folder), str(check), "/Fe:" + str(exe)]
    else:
        cmd = [compiler, "-std=c++11", "-O2", "-ffp-contract=off", "-I", str(candidate),
               "-I", str(folder), str(check), "-o", str(exe)]
    subprocess.run(cmd, cwd=folder, check=True)
    return exe


def samples(directory):
    if directory is None:
        yield bytes(768000)
        yield random.Random(123).randbytes(768000)
        return
    for path in sorted(directory.rglob("*.wav")):
        with wave.open(str(path), "rb") as wav:
            if wav.getparams()[:4] != (1, 2, 192000, 384000):
                continue
            data = wav.readframes(384000)
        if len(data) != 768000:
            raise ValueError("Incomplete PCM clip")
        yield data


def run(exe, directory):
    clips = blocks = 0
    with subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            for data in samples(directory):
                proc.stdin.write(data)
                proc.stdin.flush()
                row = proc.stdout.readline().decode("ascii").strip().split(",")
                if len(row) != 10 or any(int(row[i]) for i in (0, 4, 5)):
                    raise RuntimeError("Scorer failed or decisions and frames differ")
                clips += 1
                blocks += int(row[3])
        finally:
            proc.stdin.close()
        if proc.wait() or clips == 0:
            raise RuntimeError("No matching clips or child process failed")
    print("Matched decisions and V3 frames across", clips, "clips.")
    print("PulseMix blocks used", blocks, "of", 4*clips)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="GUARD8U overlay/nzrt directory")
    parser.add_argument("candidate", type=Path, help="GUARD9 overlay/nzrt directory")
    parser.add_argument("--compiler", default="c++", help="C++ compiler, or cl from a Developer Command Prompt")
    parser.add_argument("--recordings", type=Path, help="Optional original 2-second mono 192 kHz PCM16 WAVs")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        binary = build(args.reference.resolve(), args.candidate.resolve(), args.compiler, Path(scratch))
        run(binary, args.recordings)
