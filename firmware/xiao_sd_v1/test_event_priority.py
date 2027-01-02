"""V1 one-second priority test.  No recording data is bundled or written."""
import argparse
from collections import Counter
import csv
import hashlib
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
CUTOFF = 38.009174833370665
PINS = {
    "blocks.py": "e12c2a54bde7ee7a868eff8952e8935368ce7f3a84927caf8331b302596b5119",
    "features.py": "ab69396e3f260a16d5655aeb3d43ecccf426f570355b15c140c9f638fa80a994",
}

def replay(child, args):
    import numpy as np
    for name, sha in PINS.items():
        if hashlib.sha256((args.study/name).read_bytes()).hexdigest()!=sha:
            raise ValueError("Changed study source: "+name)
    sys.path.insert(0, str(args.study.resolve()))
    import blocks
    for name in ("blocks", "features"):
        if Path(sys.modules[name].__file__).resolve()!=args.study.resolve()/(name+".py"):
            raise ValueError("Wrong study import")
    win=np.hanning(192)
    with args.manifest.open(encoding="utf-8-sig",newline="") as f:
        manifest=list(csv.DictReader(f))
    refs={(r["night"], Path(r["path"]).name):r["pcm_sha256"] for r in manifest}
    if not manifest or len(refs)!=len(manifest) or len(set(refs.values()))!=len(refs):
        raise ValueError("Missing or duplicate manifest records")
    root=args.root.resolve()
    records=[]
    maxerr=0.
    mismatches=0
    for night in sorted(set(day for day, _ in refs)):
        if len(night)!=8 or not night.isdigit():
            raise ValueError("Invalid night")
        with (root/"Daily_Timeline"/night/"events.csv").open(encoding="utf-8-sig",newline="") as f:
            rows=list(csv.DictReader(f))
        for row in rows:
            p=Path(row["source"])
            if p.parent!=Path(night)/("Xiao"+night) or p.suffix!=".wav":
                continue
            if not (root/p).resolve().is_relative_to(root) or (night,p.name) not in refs:
                raise ValueError("Timeline differs from manifest")
            grade=int(row["human_grade"])
            if grade not in range(1,6):
                raise ValueError("Invalid grade")
            with wave.open(str(root/p),"rb") as w:
                if (w.getnchannels(),w.getframerate(),w.getsampwidth(),w.getcomptype())!=(1,192000,2,"NONE"):
                    raise ValueError("Expected mono 192 kHz PCM16")
                frames=w.getnframes()
                pcm=w.readframes(frames)
            if len(pcm)!=frames*2 or hashlib.sha256(pcm).hexdigest()!=refs.pop((night,p.name)):
                raise ValueError("Audio mismatch")
            pcm=pcm[:384000]
            child.stdin.write(struct.pack("<I",len(pcm)//2)+pcm)
            child.stdin.flush()
            high, score=child.stdout.readline().split()
            high=int(high)
            score=float(score)
            if len(pcm)<384000:
                if high!=1 or not math.isnan(score):
                    raise ValueError("Short file did not get priority")
            else:
                data=np.frombuffer(pcm,dtype="<i2").reshape(-1,192)
                ref=float(blocks.score(abs(np.fft.rfft(data*win,axis=1))))
                if not math.isfinite(score) or not math.isfinite(ref):
                    raise ValueError("Non-finite score")
                maxerr=max(maxerr,abs(ref-score))
                mismatches+=int(high!=(ref>=CUTOFF))
            records.append((p.name.startswith("event_"),grade,high,frames*2,len(pcm)<384000))
        print("Processed through",night,"count",len(records),flush=True)
    if refs:
        raise ValueError("Missing recovery entries")
    for label,subset in (("all",records),("event",[r for r in records if r[0]])):
        print(label,"n",len(subset),"priority",sum(r[2] for r in subset),
              "by grade",dict(sorted(Counter(r[1] for r in subset if r[2]).items())),
              "PCM bytes",sum(r[3] for r in subset if r[2]),
              "short",sum(r[4] for r in subset))
    print("max absolute score error",maxerr,"decision differences",mismatches)
    if mismatches or maxerr>.02:
        raise RuntimeError("Parity check failed")

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root",type=Path,help="BatDaily archive")
    parser.add_argument("--study",type=Path,help="Pinned PulseMix source folder")
    parser.add_argument("--manifest",type=Path,help="Private recovery clips.csv")
    args=parser.parse_args()
    if any(vars(args).values()) and not all(vars(args).values()):
        parser.error("Supply all three paths for replay or none for synthetic tests")
    with tempfile.TemporaryDirectory() as td:
        host=Path(td)/("priority.exe" if os.name=="nt" else "priority")
        src=HERE/"event_priority_host.cpp"
        includes=[d for d in (HERE,HERE/"xiao_bat_overnight",HERE.parent/"xiao_bat_overnight") if (d/"EventPriority.h").is_file()]
        if len(includes)!=1:
            raise ValueError("Expected exactly one EventPriority.h")
        folder=str(includes[0])
        cmd=(["cl","/nologo","/std:c++17","/O2","/EHsc","/utf-8","/I"+folder,str(src),"/Fe:"+str(host)] if os.name=="nt" else
             ["g++","-O2","-Wall","-Wextra","-std=c++17","-I"+folder,str(src),"-o",str(host)])
        subprocess.run(cmd,cwd=td,check=True)
        with subprocess.Popen([str(host)],stdin=subprocess.PIPE,stdout=subprocess.PIPE) as child:
            try:
                if args.manifest:
                    replay(child,args)
            finally:
                child.stdin.close()
            if child.wait():
                raise RuntimeError("C++ scorer failed")
if __name__=="__main__":
    main()
