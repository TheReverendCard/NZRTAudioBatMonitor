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

## Same-recorder joins after intake, 5 December 2026

The host utility `join_review_wavs.py` creates separate 192 kHz mono PCM review WAVs from canonical RT and V3 daily imports. It runs on the computer after import. Installation into the automatic daily or receiver task is pending. Originals, annotations and intake receipts remain the authoritative copies.

On the 4 December NZDT timeline at 03:17:15, use the four-recording group with the AR4 track. RT events 5824 and 5828 share 11,520 identical samples at 192 kHz. Their two 2 s files yield 3.940 s of continuous audio. The V3 file covers 2.000 s. There is also a separate group displayed at the same second. Its earlier RT event 5822 did not pass the overlap test for extension into 5824.

In the 04:24:28 group, AR4 holds 7.636 s. Using its start as zero, Xiao SD starts at 1.507 s, V3 at 4.441 s and RT at 4.453 s. The V3 capture already includes 48,128 pre-trigger samples (0.251 s). Holding that trigger time fixed would take about 4.69 s of pre-trigger history to reach the start of the AR4 file. The AR4 carries a human grade of 5. Shared-peak extraction returned no duration for this group. Recording edges can be measured independently of the first/last biological call.

The field review identifies earlier call activity on the AR4.  Evaluating those missed lead-in calls is a detection question.  The 4.69 s figure only describes the difference between the trigger and the AR4 file boundary.  The saved V3 clip contains no audio from that earlier interval, so these records cannot isolate the microphone response, placement, trigger rule or recorder settings.  A simultaneous continuous recording from the DIY input would allow the existing recogniser to be replayed on the actual lead-in.

In the frozen 39-group timeline, 29 groups have an AR4 clip and an RT or V3 clip. Using the union of RT and V3 time coverage and summing disjoint intervals, all 29 have at least 250 ms covered by AR4 alone relative to RT/V3. In 14 the reverse also holds. This compares available recording windows in manually matched groups. It cannot measure missed passes across the whole night. Presence of an extra call requires acoustic review; automated *shared* peaks inherently miss calls recorded on only one device.

The first run across all canonical RT/V3 files for the five night folders (20261130 to 20261204) produced 23 joined review WAVs, 19 RT and 4 V3, from 50 source clips. This search includes events outside the matched groups and includes ungraded audio. The longest verified reconstruction was 7.700 s across four RT files.

```text
python join_review_wavs.py BAT_ROOT REVIEW_OUTPUT 20261130 20261201 20261202 20261203 20261204
```

Keep REVIEW_OUTPUT separate from recorder intake and training scans. Staging writes a WAV plus a sources.json manifest and verifies that the complete PCM content of each original can be read back from its recorded sample offset before publishing the directory. The manifest preserves each original timestamp at its available precision, sequence, verification hash, sample offset and length. Each join requires one recorder session, ordered events, plausible timing, an unambiguous non-flat probe, and at least 20 ms of byte-identical overlapping PCM. Separate passes with a gap remain separate. An identical rerun verifies the existing derivative. If a later import extends a chain, the longer sequence has a new name; exclude superseded derivatives when presenting pass counts. Other recorders, unsupported source formats and uncertain joins can still be shown as separate aligned tracks. Use the originals for training and counting independent events.

## Using partial passes to evaluate triggering and clip coverage

Proposed evaluation, 5 December 2026.  This extends the desktop field trial.  Deployment settings and daily training promotion still require separate qualification.

1. In a reviewed alignment, mark visible bat pulses on the original AR4 BMP, including faint or partial pulses before the DIY recording, within its window, and after it.  Use the union of each recorder’s clips, retaining interior gaps and overlapping files.  Record source identity, native time offsets, recorder uptime evidence, alignment uncertainty and reviewer confidence.  Flag disputed alignment or pulses straddling an uncertain boundary for review.  Keep AR4-only confirmed passes as a separate sample when independent clock anchors and co-located uptime support the comparison.  Preserve useful RT/V3-only examples too.
2. Extract timed windows from the original spectrogram at its native scales.  Save crop coordinates and parent IDs.  Include the background the model would actually see, faint first pulses, tails and verified hard negatives from the same nights.  Run the image recogniser with its deployed preprocessing and window length, stepping forward using only information available by the end of each window.  Score the earliest positive relative to the first annotated pulse.  Every crop and recorder view of a pass belongs to one partition.  Freeze complete nights for testing before using a separate set for tuning or training.
3. Record reference activity, availability of DIY samples, and visibility of a call on that input as separate observations.  An AR4-only crop can test the AR4 image pipeline or the model trained for the shared band.  An interval missing from a XIAO WAV has unknown signal and unknown frame score.  To evaluate the actual device trigger, use available simultaneous DIY recordings as proxies and collect short, scheduled, trigger-independent recordings on the target XIAO.  Replay its exact audio frontend and integer rules with lead-in history.  Rotate scheduled windows across the active night so that entirely missed passes can enter the comparison.
4. Compare the deployed frame trigger with the existing weaker pulse-sequence rule on the same audio.  Test whether retaining audio from the first tentative pulse while waiting for confirmation recovers the lead-in.  Size the rolling buffer for the observed time to confirmation, subject to measured memory and SD behaviour.  Report the first tentative pulse, confirmation time, first saved sample and any capture gap separately.  For tails, try a quieter continuation threshold or resettable quiet timer, with a cap on continuous recording.  Use the existing two-second verified segment design and the spare-card stress test before field deployment.  A diagnostic stop should identify whether quiet time, an upper limit, storage pressure or a capture gap ended coverage.
5. Compare the fraction of confirmed reference pulses covered, whether both the first and last pulses were retained, the fraction of eligible reference passes captured, and false clips per monitored hour.  Include SD bytes, gaps, unsaved clips and overnight USB Wh.  Report results by recorder and by night, with the count of uncertain cases.  For settings selection, compare coverage at a similar false-trigger and power budget.

Start with the 04:24:28 NZDT group on 4 December for early detection and the four-recording 03:17:15 group for fragmented coverage.  The first case needs a reviewer to locate the early pulses on the native AR4 image.  The second has a verified 3.940 s RT reconstruction for testing how much of a longer passage survives the V3 window.
