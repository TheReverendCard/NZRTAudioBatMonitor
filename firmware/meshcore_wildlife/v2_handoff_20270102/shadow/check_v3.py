"""Compare full-clip V3 peaks with the saved December frame-score archive."""
import csv
import subprocess
import tempfile
import wave
from pathlib import Path
import numpy as np

here = Path(__file__).resolve().parent
archive = Path(r'C:\workspace\Dec26PulseMesh')
root = Path.home() / 'Documents' / 'Bat'
ids = (archive/'v3ids.txt').read_text().splitlines()
scores = np.memmap(archive/'v3scores.bin', dtype='<i4', mode='r', shape=(len(ids),750))
lookup = {name:i for i,name in enumerate(ids)}
rows = list(csv.reader((here.parent/'PulseMix'/'blocks.csv').open(encoding='utf-8-sig')))
rows = [r for r in rows if r[1]=='2' and r[4:6]==['2000','192'] and Path(r[3]).name in lookup]
selected = []
for grade in ('5','4','3','2','1'):
    group=[r for r in rows if r[2]==grade]
    if len(group)>1:
        selected.extend(group[i*(len(group)-1)//min(19,len(group)-1)] for i in range(min(20,len(group))))
errors=[]; skipped=0
with tempfile.TemporaryDirectory(dir=here) as tmp:
    raw=Path(tmp)/'clip.pcm'
    for row in selected:
        try:
            with wave.open(str(root/row[3]),'rb') as f:
                if (f.getnchannels(),f.getsampwidth(),f.getframerate(),f.getnframes())!=(1,2,192000,384000):
                    skipped+=1;continue
                raw.write_bytes(f.readframes(384000))
            actual=int(subprocess.check_output([str(here/'v3_host.exe'),str(raw)],text=True))
            expected=int(scores[lookup[Path(row[3]).name]].max())
            if actual!=expected:errors.append((row[3],expected,actual))
        except (OSError,wave.Error):skipped+=1
print(f'Compared {len(selected)-skipped} clips, skipped {skipped}, peak differences {len(errors)}')
for row in errors[:5]:print(row)
if len(selected)==skipped or errors:raise SystemExit('V3 parity check failed')
