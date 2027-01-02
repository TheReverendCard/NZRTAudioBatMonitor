# V2 upload and MeshCore replay

2 January 2027 NZDT.  This test re-scored 10,637 archived V2 audio clips with the firmware's full two-second PulseMix and Trial 01 V3 code.  Both scorers reset at the start of each original 192 kHz, 16-bit mono WAV.  The December score archive supplied an independent check on each of the 8,518 V3 peaks.  All matched.  Every original PCM hash matched its stored value.

## Results

**Primary upload rule.**  Accept any V3 peak of 600 or above.  For lower peaks, require both a V3 peak of at least −900 and a full PulseMix score of at least 35.  The broad option accepts either PulseMix at 32.04293004351141 converted to float or V3 at 600.  Both rules kept all components of all 253 positive reviews.  A V3 peak of at least 1,404 qualifies for a MeshCore alert.  Each continuous group of overlapping clips can produce at most one alert.

| Sample | Original clips | Uploads | Fewer clips | Complete grade 4 or 5 reviews | Grade 3 reviews with audio | Grade 1 or 2 reviews with audio | Alert clips | Grouped alerts |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 to 31 Dec 2026 by local capture date | 8,518 | 2,518 | 70.4% | 202/202 | 43/58 | 2,211/8,058 | 178 | 146 |
| Night of 1 to 2 Jan 2027 | 401 | 167 | 58.4% | 3/3 | 1/1 | 144/366 | 5 | 2 |
| Dec and Jan | 8,919 | 2,685 | 69.9% | 205/205 | 44/59 | 2,355/8,424 | 183 | 148 |

November provided a separate check using all 1,718 available XiaoRT originals dated 11 to 30 November.  Of these, 469 would upload, including 48/48 positives, 12/14 possible and 409/1,656 low-grade recordings.  November lacks the full overlap index.  It is included in upload counts only.  The earlier clips may span firmware revisions.  All three periods together would upload 3,154/10,637 clips.  None of these samples is an independent prospective trial.

| Upload option | Nov to Jan clips | Complete positive reviews | Possible reviews with audio | Low-grade reviews with audio |
| --- | ---: | ---: | ---: | ---: |
| Broad | 7,266 | 253/253 | 71/73 | 6,804/10,080 |
| PulseMix 32.04293 with −900 floor | 4,571 | 253/253 | 58/73 | 4,145/10,080 |
| Primary, PulseMix 35 with −900 floor | 3,154 | 253/253 | 56/73 | 2,764/10,080 |
| PulseMix 38 with −900 floor | 2,294 | 253/253 | 53/73 | 1,933/10,080 |

All rows include the V3 600 override.  The weakest archived positive below that override had PulseMix 39.54 and V3 −757.  The cutoff of 35 gives this example more margin than 38.  Grade 3 remains uncertain, so exclusion of 17 possible reviews is a real trade-off.

All 176 positive overlap groups retained every original component under the upload rule.  Neither sample lost part of a positive group.  Of the 146 December alert groups, 131 had a positive review, 12 were possible and three were low grade.  This leaves 42 of 173 positive groups without an alert.  Both January alerts were positive.  The third positive, at 22:40:36 on 1 January, scored 735 with V3 and 64.39 with PulseMix.  It would upload without an alert.

The December review process changed during the month.  For alert counts we use previously verified overlaps of the original audio, including overlapping clips reviewed separately.  For the January night we use the existing BatDaily joins.  A separate comparison of adjacent recordings found no additional shared audio at 10 ms intervals up to 250 ms.  A group takes the highest grade of any review it contains.  These groups describe continuous audio.  They do not identify individual bats or distinct passes.

## Limits

December informed development and tuning.  The additional January night includes only three positive reviews.  A review grade applies to the entire reviewed recording.  An excluded clip could contain a bat even when that recording was graded low.  The estimate covers only audio available for replay.  It excludes 733 documented December starts with no archived WAV, and cannot measure activity that never triggered or audio lost to equipment or transfer failures.

All scores completed in this desktop test.  Live timeouts, busy queues, scoring failures and outgoing radio delivery are outside the replay.  Uploading clips with unknown scores can increase real traffic.  V2 has no SD copy to retrieve after a deliberate discard.  The offline decision counts show the expected direction of the change, with no guarantee of future sensitivity or radio delivery.

## Reproduce

Use the existing private BatDaily archive and December replay index on the analysis PC.  Build the host driver with MSVC and the supplied firmware headers, then run Python 3.10 or later from this directory.  Substitute the local path of the firmware's `nzrt` folder for the first argument.  The script creates only the named results CSV.  No network, receiver, device or credentials are needed.

```bat
build_replay.cmd "..\..\overlay\nzrt"
python -B replay.py --csv repeat.csv
python -B noise_filters.py
```

Use `--archive` to select the directory holding `reviews.csv`, `scored.csv`, `v3_overlap.csv`, `v3scores.bin` and `v3ids.txt`.  Use `--bat` for the BatDaily root and `--nights` for additional review directories.  Keep Python assertions enabled.  The host driver outputs V3 peak, first-second PulseMix, then full-clip PulseMix.  Only the last PulseMix value enters the upload rule.  The older December `scored.csv` contains first-second PulseMix values, so it is used only for clip identity, validity and hash checks.

In `noise_filters.csv`, select PM 35 and V3 minimum −900 for the primary rule.  A blank V3 minimum means no extra condition on PulseMix.  A blank PulseMix minimum denotes the unfiltered baseline.  November group columns count reviews individually.  Use the DecJan rows for overlap analysis.  The `full.csv` rows marked `all`, `pm>=32.0429|v3>=600` and `v3>=1404` give the December and January baseline, broad rule and alert comparison.  The short display label rounds the PulseMix cutoff.  Counts of complete groups in the V3 alert row refer only to components individually exceeding that high score.  The alert rule never removes audio.
