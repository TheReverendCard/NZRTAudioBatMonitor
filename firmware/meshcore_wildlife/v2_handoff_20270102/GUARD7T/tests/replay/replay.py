"""Replay archived V2 component WAV decisions with the full-clip firmware scorers.  Read only.
Grade and score represent different units.  'Covered' requires any component.
'Complete' requires all components of the reviewed recording to qualify.
"""
from pathlib import Path
from collections import namedtuple, Counter, defaultdict
import argparse, csv, hashlib, json, struct, subprocess, wave, sys
Clip = namedtuple("Clip", "file review grade peak pulse group")
def readcsv(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        yield from csv.DictReader(f)
def december(data,root,driver):
    n = 0
    peaks = {}
    with (data/"v3scores.bin").open('rb') as src:
        for name in (data/"v3ids.txt").read_text().splitlines():
            scores = struct.unpack("<750i", src.read(3000))
            assert scores[:7] == (-100000000,)*7
            peaks[name] = max(scores)
        assert src.read(1)==b""
    pulses = {r["file"]:r for r in readcsv(data/"scored.csv")}
    links = {}
    with (data/"v3_overlap.csv").open() as src:
        for a,b,joined,verified,ms in csv.reader(src):
            assert verified=="True" and 0<int(ms)<2000
            links[b] = a
    rows = [r for r in readcsv(data/"reviews.csv") if r["file"].startswith("202612")]
    firsts = {r["rid"]:r["file"] for r in rows if int(r["offset"])==0}
    with subprocess.Popen([str(driver)], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as scorer:
      for r in rows:
        fn = r["file"]
        if not fn.startswith("202612"): continue
        p = pulses[fn]
        assert r["hash"]==p["hash"] and p["valid"]=="True"
        group = p["key"]
        while group in links: group = links[group]
        n += 1
        wav=root/r["night"]/("XiaoRT"+r["night"])/firsts[r["rid"]]
        with wave.open(str(wav),"rb") as stream:
            assert (stream.getframerate(),stream.getsampwidth(),stream.getnchannels())==(192000,2,1)
            stream.setpos(int(r["offset"]))
            samples=stream.readframes(384000)
        assert len(samples)==768000 and hashlib.sha256(samples).hexdigest()==r["hash"], fn
        scorer.stdin.write(samples)
        scorer.stdin.flush()
        peak,first,pulse=scorer.stdout.readline().decode("ascii").strip().split(",")
        assert int(peak)==peaks[fn],fn
        if n%500==0: print(n,"of",len(rows),"checked",flush=True)
        yield Clip(fn, r["rid"], int(r["grade"]), int(peak), float(pulse), group)
      scorer.stdin.close()
      assert scorer.wait()==0
    assert n==8518
def recent(root, nights, driver):
    with subprocess.Popen([str(driver)], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as scorer:
        for night in nights:
            folder = root/night/("XiaoRT"+night)
            if not folder.is_dir(): raise FileNotFoundError(folder)
            for wav in sorted(folder.glob("*.wav")):
                r = json.loads(wav.with_suffix(".rt.json").read_text(encoding="utf-8-sig"))
                review = json.loads(wav.with_suffix(".bmp.data").read_text(encoding="utf-8-sig"))[0]
                grade = int(review["BatDailyReview"]["grade"])
                assert 1<=grade<=5
                with wave.open(str(wav), "rb") as stream:
                    assert (stream.getframerate(),stream.getsampwidth(),stream.getnchannels())==(192000,2,1)
                    pcm = stream.readframes(stream.getnframes())
                assert hashlib.sha256(pcm).hexdigest() == r["pcm_sha256"]
                for part in r.get("components",[dict(offset=0,samples=384000,pcm_sha256=r["pcm_sha256"],file=wav.name)]):
                    start = 2*part["offset"]
                    samples = pcm[start:start+2*part["samples"]]
                    assert len(samples)==768000 and hashlib.sha256(samples).hexdigest()==part["pcm_sha256"]
                    scorer.stdin.write(samples)
                    scorer.stdin.flush()
                    peak,first,pulse=scorer.stdout.readline().decode("ascii").strip().split(",")
                    yield Clip(part["file"], r["rt_event_id"], grade, int(peak), float(pulse), r["rt_event_id"])
        scorer.stdin.close()
        assert scorer.wait()==0
def summarise(label, rows, thresholds, output):
    print(label, len(rows), "components", len(set(x.review for x in rows)), "reviews")
    expected = Counter(x.review for x in rows)
    groups = defaultdict(int)
    grades = {}
    for x in rows:
        groups[x.group]=max(groups[x.group],x.grade)
        grades[x.review]=x.grade
    group_counts = Counter(x.group for x in rows)
    def metric(tag, func):
        passed = [x for x in rows if func(x)]
        got = Counter(x.review for x in passed)
        covered = Counter(grades[k] for k in got)
        complete = sum(grades[k]>=4 and got[k]==n for k,n in expected.items())
        g = set(x.group for x in passed)
        group_hits = Counter(x.group for x in passed)
        all_pos_group_count = sum(groups[k]>=4 and group_counts[k]==group_hits[k] for k in g)
        result = [label,tag,len(passed),len(got),covered[4]+covered[5],complete,covered[3],covered[1]+covered[2],len(g),sum(groups[k]>=4 for k in g),all_pos_group_count,sum(groups[k]==3 for k in g),sum(groups[k]<=2 for k in g)]
        print(" ".join(map(str,result[1:])))
        output.writerow(result)
    print("rule WAVs reviews positive completePositive possible low groups positiveGroups completePositiveGroups possibleGroups lowGroups")
    metric("all",lambda x:True)
    for t in thresholds: metric(f"v3>={t}",lambda x:x.peak>=t)
    for p in (struct.unpack("<f",struct.pack("<f",32.04293004351141))[0],35,38,40,42,45,50):
        for n in (1404,600,0):
            metric(f"pm>={p:g}|v3>={n}",lambda x:x.peak>=n or x.pulse>=p)
    positive = sorted((max(v.peak for v in rows if v.review==k),max(v.pulse for v in rows if v.review==k),k,grades[k]) for k in grades if grades[k]>=4)
    print("Weakest peak per positive review",positive[:8])
def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--archive",type=Path,default=Path(r"C:\workspace\Dec26PulseMesh"))
    parser.add_argument("--bat",type=Path,default=Path.home()/"Documents"/"Bat")
    parser.add_argument("--nights",nargs="*",default=["20270101"])
    parser.add_argument("--driver",type=Path,default=Path(__file__).resolve().parent/"check_v2.exe")
    parser.add_argument("--csv",type=Path,default=Path("replay.csv"))
    args=parser.parse_args()
    with args.csv.open("w",newline="",encoding="utf-8") as dest:
        out=csv.writer(dest)
        out.writerow(["sample","rule","original_WAVs","any_reviews","any_positive_reviews","complete_positive_reviews","possible_reviews","low_reviews","groups","positive_groups","complete_positive_groups","possible_groups","low_groups"])
        thresholds=(-1000,-900,-800,-750,-700,-600,-500,-400,-300,-200,-100,0,100,200,400,600,820,1080,1404)
        for day in args.nights:
            fresh=list(recent(args.bat,[day],args.driver))
            summarise(day,fresh,thresholds,out)
            dest.flush()
        historical=list(december(args.archive,args.bat,args.driver))
        summarise("Dec26",historical,thresholds,out)
if __name__=="__main__":main()
