# V3 matched activity and clip-length trial

5 December 2026, New Zealand.  V3 is the XIAO-STREAM-04 field build.  This analysis and the read-only checks run on the computer. The firmware still records fixed two-second snapshots.

## Field evidence

The five Acoustic Review reports for nights beginning 30 November through 4 December had 104 accepted pair alignments linking 116 recordings into 39 groups. For each group, solve the saved relative start shifts and project the common pulses onto that timeline. The maximum discrepancy between a fitted and saved pair shift was 11 ms. Files connected by a shared recording form one group; two neighbouring groups without a reviewed link stay separate.

The analysis uses the daily review's 28-45 kHz envelopes on a 2 ms grid. A link needs at least three peak coincidences within 20 ms. Peak times are averaged across the pair. Nine groups had insufficient evidence for a duration. Across the 30 measurable groups the median first-to-last shared peak span was 1.61 s. Four exceeded 2 s. Tightening the tolerance to 8 ms left 28 measurable groups, the same four above 2 s and the same maximum. With a V3 timing reference, 6 of 28 measurable groups included a shared peak beyond the first V3 file's end. One included a peak 84 ms before its start.

The longest group spanned 6.665 s from first to last shared peak, with a 3.953 s interval lacking shared peaks. It included two separate V3 files and two RT files. At a 1 s quiet-gap rule the longest run *in that group* was 1.935 s. Across all groups the longest run using that rule was 3.629 s, on the night starting 4 December. Its largest interval between shared peaks was 0.271 s. The eight-second target is a useful multi-pass stress case. A four-second capture is the first biologically motivated test, with some tail potentially extending past the four-second boundary due to trigger placement. In that particular 3.629 s run the last supported peak lay 4.019 s after the start of the first V3 recording.

These measurements are limited to the available recording windows and shared, automatically extracted peaks. Faint calls can disappear from one recorder, noise can coincide, and long gaps can represent missing coverage. They do not establish species, identity of an individual, sensitivity to missed events or an upper limit on real pass duration. The CSV also includes the outer span of the files themselves, which includes quiet audio.

## Storage measurements

The archived STREAM03 copy passed exact PCM/WAV header, PCM byte count, full-file CRC, and event metadata checks for 59 of 59 clips. There were no unfinished .part files in that copy. Six boot health histories with saves reported no capture gaps or unsaved clips. Their largest successful commits ranged from 2.058 to 2.474 s. Those values are per-boot maxima and exclude waiting to acquire the shared bus. Ordinary event spacing can hide that latency.

For proposed consecutive chunks, capture generates 384,000 bytes/s and each 2 s segment contains 768,000 PCM bytes. With two initially free slots, one writer, no duplicated pre-roll, and verification holding each slot, the offline 60 s load model produced:

| Service time per segment | Uninterrupted audio admitted before stopping | Last admitted segment finishes |
|---|---:|---:|
| 1.500 s | 60 s | 61.5 s |
| 2.000 s | 60 s | 62.0 s |
| 2.474 s starting with the first write | 4 s | 6.948 s |
| First two at 1.5 s, third at 5 s, fourth at 1.5 s | 8 s | 12.5 s |

The simulation models slot ownership and assumes each write eventually succeeds. It does not qualify this board, SD card, FAT metadata or behaviour on unexpected power loss. Current independent manual clips include pre-trigger overlap and do not test seamless segment boundaries.

## Bench test and stop behaviour

1. Retain the field card. Use a spare card, record its make/model, build identity, SD settings and initial health counters. Baseline this build with its serial `clip` command, first at four-second spacing, then in back-to-back bursts. Audit every expected test sequence on the card and check gaps, unsaved counts and resets.
2. For the segmented trial, use two-second, independently playable WAVs with unique names, individual start times, event/segment identity and sample offsets. Keep pre-trigger audio in the first segment only. Continue scoring while writing. Verify each file and its checksum before publishing. Prior segments must remain independently readable even if later files or a final pass index are missing.
3. Replay a known pulse train across boundaries at four and eight seconds, then sustain it for at least 60 seconds. Repeat on the target card, including a controlled slow writer. Log earliest capture time, sample offsets, free slots, queue high-water mark, bus wait, end-to-end verification latency, audio gaps and final stop reason. Check receiver ingest, timestamp and audio continuity from the card copy. The receiver currently expects fixed-size two-second files; any partial final PCM segment needs explicit receiver support or defined padding with a valid-sample count.
4. The first time no slot can accept another segment, stop extending the event. Drain the admitted segments, record the first missing sample and reason, keep scanning, and resume recording under a new segment identity when space returns. Do not overwrite an occupied slot or acknowledge a file until verification succeeds. On unrecoverable card error keep the existing storage-fault behaviour and surface the failure. On the spare card only, a separate controlled reset test can measure whether previously published WAVs survive interruptions around the write, verify and rename stages.
5. Choose a deployment cap only after the hardware test. Report both uninterrupted seconds and recoverable seconds under load, plus any omitted intervals. A successfully finished file alone cannot show that audio continued across a boundary.

## Reproduce on the computer

Run with the daily workflow's Python environment. The first command reads the existing Acoustic Review decisions and source media. Its temporary features are discarded. The second reads an archived card and runs the timing cases without connecting to hardware.

```text
python matched_pass_lengths.py BAT_ROOT Matched_Pass_Durations.csv
python clip_storage_check.py --replay --card-copy PATH_TO_STREAM03
```
