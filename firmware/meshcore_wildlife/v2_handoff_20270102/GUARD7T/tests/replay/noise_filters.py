"""Replay the V2 selective-upload comparison.  Build check_v2.exe and use Python 3.10+.
The only file written is the summary CSV.  No clip names, samples or individual scores are exported.
For each nonbaseline row the rule accepts V3 >= 600, or PM at or above the stated cutoff
together with the specified V3 minimum when present.  Blank PM denotes the baseline.
December overlap groups use the verified overlap index.  November uses individual reviews
and January uses BatDaily joins.  Combined group counts therefore mix grouping methods.
"""
from replay import Clip, december, recent
from pathlib import Path
from collections import defaultdict, Counter
import csv, argparse
from itertools import product

def read_clips():
    parser=argparse.ArgumentParser()
    parser.add_argument("--archive",type=Path,default=Path(r"C:\workspace\Dec26PulseMesh"))
    parser.add_argument("--bat",type=Path,default=Path.home()/"Documents"/"Bat")
    parser.add_argument("--driver",type=Path,default=Path(__file__).resolve().parent/"check_v2.exe")
    args=parser.parse_args()
    if not __debug__:raise SystemExit("Use Python with assertions enabled.")
    # Skip the post-midnight spillover from 30 Nov. December already includes it.
    nights=sorted(p.name for p in args.bat.glob("202611??") if (p/("XiaoRT"+p.name)).is_dir())
    nov=[r for r in recent(args.bat,nights,args.driver) if r.file.startswith("202611")]
    assert len(nov)==1718 and len({r.review for r in nov})==1718
    yield from nov
    yield from december(args.archive,args.bat,args.driver)
    jan=list(recent(args.bat,["20270101"],args.driver))
    assert len(jan)==401
    yield from jan

def summary(rows, tag, output):
    grade={x.review:x.grade for x in rows}
    expected=Counter(x.review for x in rows)
    gg=defaultdict(int)
    for c in rows: gg[c.group]=max(gg[c.group],c.grade)
    original=Counter(c.group for c in rows)
    for p,n in [(None,None)]+list(product([32.042930603027344,35,38], [None,-1000,-900,-800,-700,-600,-500,-300])):
        passed=[x for x in rows if p==None or x.peak>=600 or (x.pulse>=p and (n==None or x.peak>=n))]
        got=Counter(x.review for x in passed)
        counts=Counter(grade[k] for k in got)
        lost=[k for k in expected if grade[k]>=4 and k not in got]
        partial=[k for k in expected if grade[k]>=4 and got[k]!=expected[k] and k in got]
        result=[tag,p,n,len(passed),len(got),counts[4]+counts[5],len(partial),len(lost),counts[3],counts[1]+counts[2],round(100*(1-len(passed)/len(rows)),2)]
        group_count=Counter(c.group for c in passed)
        result.extend([sum(v>=4 for v in gg.values()), sum(v>=4 and group_count[k]>0 for k,v in gg.items()),sum(v>=4 and group_count[k]==original[k] for k,v in gg.items())])
        output.writerow(result)
        if n in (None,-900,-800,-500):print(*result)
by=defaultdict(list)
for c in read_clips():
    by[c.file[:6]].append(c)
with open("noise_filters.csv","w",newline="") as dest:
    output=csv.writer(dest)
    output.writerow(["month","PM_min","V3_min_if_PM","WAVs","reviews","positive_reviews","incomplete_positive","missing_positive","possible_reviews","low_reviews","fewer_WAV_percent","positive_groups","covered_positive_groups","complete_positive_groups"])
    for tag,rows in sorted(by.items()):summary(rows,tag,output)
    if "202612" in by and "202701" in by:summary(by["202612"]+by["202701"],"DecJan",output)
    if len(by)>=3:summary(sum(by.values(),[]),"Combined",output)
