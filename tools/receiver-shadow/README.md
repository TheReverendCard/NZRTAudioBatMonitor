# V1 receiver shadow scorer

This optional worker reads completed V1 receiver files.  It leaves the running HTTP receiver, BatDaily, original recordings and grades untouched.  It cannot send notifications, change firmware or acknowledge a clip.  Its private SQLite ledger records the decisions the two-stage rule would make on stored audio.  No process is installed or started automatically.

## Run on the recording laptop

Use Python 3.12 and NumPy.  The tests and replay ran with NumPy 2.5.4.  Start in this directory.  The defaults read the existing Bat Monitor study under `~/Documents/ChatGPT/Bat Monitor` and the receiver under `~/Documents/Bat/WiFi_Backup/Clips`.  For other layouts supply `--project` and `--clips` with those two directory paths.  The optional `--device` selects one lowercase 12-digit hexadecimal receiver subfolder.

```powershell
py -3.12 -B .\test_v1_shadow.py
py -3.12 -B .\v1_shadow.py --night 20270101 --ledger "$HOME\V1-private\replay.sqlite"
py -3.12 -B .\v1_shadow.py --watch --ledger "$HOME\V1-private\watch.sqlite"
```

For the tests only, pass an alternative study root as the first positional argument.  Keep all output files outside the source checkout and the receiver.  They include private recording times and clip identities.  To export a replay ledger, add `--csv` followed by a fresh local filename.  The export covers the entire ledger.  Replaying an existing ledger rechecks the PCM and suppresses duplicates.  To inspect all decisions without an export, query the table `decisions` using SQLite.

The study root must contain the existing `PulseMix/blocks.py`, `PulseMix/features.py` and `stream-trial/output/frame_model.npz`.  The parity test also needs `stream-trial/score_wav.py`.  The program verifies the source and model hashes before use.  These dependencies and private observations are external to this directory.  The model SHA-256 is `f9f857b24d21666831e3d5eaa145904003fc2cb0a93a64e59d0f68f4eb69588e`.

## How to read the results

* `--night` targets the date in the UTC receiver session folder name, including all rotated segments.  It labels rows `replay`.  For example, `20270101` covers the local recording night of 1–2 January in this deployment.  Only a matching event WAV and JSON receipt for a valid XiaoSD 192 kHz mono PCM16 capture are eligible.  The worker checks capture time, format, length and PCM SHA-256.  It ignores scheduled, bench and startup recordings.
* `--watch` inspects newly written receipts every 30 seconds by default.  The first start time is retained per source and ledger across restarts.  Use Ctrl+C to stop.  Receipts already present before that start time are excluded.  New receipts for older captures are labelled `backlog`.  Other new receipts are labelled `arrival`.  These labels describe the watch window only.  For delivery latency compare `receipt_us` and `capture_us`, both Unix microseconds.  A newly arrived file may still be a delayed morning transfer.  No row is authorised for live delivery.
* The ledger key combines the relative recording identity with the profile.  Repeat deliveries cannot create a second decision for that identity.  A conflicting replacement is reported as an error.  A missing receipt is left for a future scan.  Incomplete or mismatched pairs are reported without inserting a negative decision.  Summary counters describe new rows in the current scan, with a separate duplicate count.
* The first second uses the original mix53 scorer on 1 ms Hann spectra with two 500 ms blocks.  Priority starts at 38.009174833370665.  A clip shorter than one second is unknown.  This is independent of the recorder's fallback when a score is unavailable.  A low score skips the V3 calculation.  No audio is discarded.
* For priority clips the worker divides V1 PCM by eight in floating point, convolves with the centred 17-tap symmetric V3-DaySleep-01 filter and rounds to PCM16.  The Trial 01 calculation resets frame history for each recording and takes the largest integer accumulator across complete 512-sample frames before output scaling.  A peak of at least 2,000 yields `would_alert_if_timely=1`.  This V1 shadow threshold does not change V3's own field trigger.  These are estimated decisions, not confirmed bat passes.

## Validation

The frozen scalar scorer and the vectorised calculation agree frame by frame on deterministic test audio.  Tests also cover the inclusive cutoffs, short input, changed PCM, missing receipts, retry suppression, conflicting replacements and the distinction between old, delayed and new files.  A read-only comparison on the 12 nights starting 19–30 December reproduced the original 412 priority candidates among 3,153 graded 192 kHz event recordings.  The second stage retained 22 grade-5 and five grade-4 recordings and no lower grades at 2,000.  This is a retrospective implementation check.  It does not establish performance on future nights.

On the night starting 1 January 2027, the replay processed all 741 triggered recordings, excluded the 20 scheduled samples, prioritised 63 and flagged three for hypothetical notifications.  A second scan skipped all 741 duplicates.  These figures count recordings and require independent human review.
