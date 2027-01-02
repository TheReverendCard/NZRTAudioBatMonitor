"""Compare the experimental full-clip C++ port with archived Python scores.

Reads recordings; temporary PCM is written only alongside this script.
"""
import csv
import math
import subprocess
import tempfile
import wave
from pathlib import Path

here = Path(__file__).resolve().parent
root = Path.home() / 'Documents' / 'Bat'
rows = list(csv.reader((here.parent / 'PulseMix' / 'blocks.csv').open(encoding='utf-8-sig')))
rows = [r for r in rows if r[1] == '2' and r[4:6] == ['2000', '192']]
# Interleave reviewed positives and negatives, and span the archive.
selected = []
for grade in ('5', '4', '3', '2', '1'):
    group = [r for r in rows if r[2] == grade]
    if group:
        selected.extend(group[i * (len(group)-1) // min(19, len(group)-1)] for i in range(min(20, len(group))) if len(group) > 1)
selected.extend(sorted(rows, key=lambda r: abs(float(r[6])-32.04293004351141))[:30])
errors = []
skipped = 0
with tempfile.TemporaryDirectory(dir=here) as tmp:
    raw = Path(tmp) / 'clip.pcm'
    for row in selected:
        try:
            with wave.open(str(root / row[3]), 'rb') as f:
                if (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) != (1, 2, 192000, 384000):
                    skipped += 1
                    continue
                raw.write_bytes(f.readframes(384000))
            actual = float(subprocess.check_output([str(here/'pulse_host.exe'), str(raw)], text=True).split()[1])
            expected = float(row[6])
            if not math.isfinite(actual):
                raise ValueError('non-finite score')
            errors.append((abs(actual-expected), row[3], expected, actual))
        except (OSError, wave.Error):
            skipped += 1
if not errors:
    raise SystemExit('No recordings compared')
errors.sort(reverse=True)
print(f'Compared {len(errors)} clips, skipped {skipped}; maximum absolute score difference {errors[0][0]:.6f}')
for err, name, expected, actual in errors[:5]:
    print(f'{err:.6f} expected={expected:.6f} actual={actual:.6f} {name}')
if errors[0][0] > 0.05:
    raise SystemExit('Parity check failed: investigate before device integration')
if any((expected >= 32.04293004351141) != (actual >= 32.04293004351141)
       for _, _, expected, actual in errors):
    raise SystemExit('Cutoff decisions differ: investigate before device integration')
print('All compared cutoff decisions agree')
