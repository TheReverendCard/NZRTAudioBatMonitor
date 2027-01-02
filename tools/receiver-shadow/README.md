# V1 receiver watcher, 1.0.17

The watcher evaluates **two independent decisions** on a completed event WAV.  First-second PulseMix estimates priority.  Adjusted V3 Trial 01 evaluates the whole recording for a possible call, even below the priority threshold.  Only received audio can be evaluated.  A recording held on the device until morning cannot generate a timely notification.

The watcher opens the receiver's WAVs, receipts and policies read-only.  It writes its own private SQLite ledger, optional replay CSV and one JSON summary per scan on standard output.  It does not acknowledge uploads, modify the receiver, contact a network service or start on its own.

## Run locally

Use Python 3.12 with NumPy (tested with 2.5.4).  From this directory run the tests, a historical replay or a passive watcher as required.

```powershell
py -3.12 -B .\test_v1_shadow.py
py -3.12 -B .\v1_shadow.py --night 20270101 --ledger "$HOME\V1-private\replay.sqlite"
py -3.12 -B .\v1_shadow.py --watch --ledger "$HOME\V1-private\watch.sqlite"
```

Keep the ledger and exports private, outside the receiver and the source tree.  Use separate replay and watch ledgers, and reuse the watch ledger across restarts.  Only run one watcher for a given device.  Use Ctrl+C to stop.  The default poll is 30 seconds.  `--poll` accepts an interval of at least five seconds.

* `--project` defaults to `~/Documents/ChatGPT/Bat Monitor`.  The external study must contain the frozen `PulseMix/blocks.py`, `PulseMix/features.py`, and `stream-trial/output/frame_model.npz`.  Their hashes are checked.  The model SHA-256 is `f9f857b24d21666831e3d5eaa145904003fc2cb0a93a64e59d0f68f4eb69588e`.  Tests also use the frozen `stream-trial/score_wav.py`.  For tests, pass a different project root as the first positional argument.
* `--clips` overrides the Clips folder under the receiver backup root in `~/Documents/Bat/bat_config.json`.  The fallback backup root is `~/Documents/Bat/WiFi_Backup`.  By default the policies live in `Stream/UploadTiming` under the same backup root.  Use `--policy-dir` to override.
* `--night YYYYMMDD` replays every matching UTC session folder and always uses the original thresholds, independent of the current device policy.  Add `--csv` with a fresh filename to export the entire ledger, including earlier profiles.  All replay decisions are retrospective.
* `--watch` checks new receipts from the first watch start saved for the selected source in this ledger.  On restart, captures from before the current process start are labelled backlog and cannot notify.  A newly received recording can still be old.  Check the per-clip outcome for freshness.

## Opt in to local Windows notifications

Delivery defaults to off.  Both an explicit watcher opt-in for one device and a valid enabled receiver policy are required.  On the signed-in recording laptop, use the receiver's 12-character lowercase hexadecimal device directory name.

```powershell
$device = Read-Host 'Receiver device folder'
py -3.12 -B .\v1_shadow.py --watch --device $device --allow-notifications --ledger "$HOME\V1-private\watch.sqlite"
```

Use the receiver settings tool to manage `<device>.policy.json`.  This example shows the defaults with delivery off.

```json
{"version":1,"revision":1,"mode":"near-event","pulse_milli":38009,"notifications_enabled":false,"v3_threshold":2000,"freshness_seconds":120}
```

A policy must contain exactly these fields.  Revision is 1 to 2147483647, pulse_milli 1 to 1000000, v3_threshold 1 to 10000, and freshness_seconds 1 to 300.  Missing or invalid policy uses the original thresholds for analysis and prevents notifications.  Policies are read for each new recording and checked again for a live candidate.  Only near-event and strict-night permit delivery.  Morning mode, legacy firmware, missing live marker, unknown score, future timestamps, previous captures, stale arrivals and replays cannot notify.  Disable delivery with the policy switch or stop the watcher.

An eligible event requires XiaoSD 1.0.17 or later and an explicit JSON boolean `live` set to true by the updated receiver for a live upload.  It must be a valid RAM WiFi backup event received by the selected device, captured after the current watcher and policy started and within the configured age.  The watcher checks capture time, mono PCM16 at 192 kHz, length and PCM SHA-256.  It ignores scheduled, startup and bench filenames.  The filesystem receipt modification time gives the arrival estimate.

The adapter requests a local Windows Forms notification via built-in Windows PowerShell.  It requires a signed-in desktop.  It shows a generic possible-call message with no recording, location or device details.  No external destination is contacted.  Windows notification settings can suppress display.  `submitted` records that Windows accepted the request.  It cannot confirm that a person saw it.

## Health and ledger

Each JSON summary reports UTC, profile, scan counts, settings status, revision, thresholds, freshness and whether notifications are armed.  Choose `--device` to see a single policy.  The multi-device summary uses baseline thresholds and cannot arm delivery.  Unexpected input or delivery failures degrade the scan status.  A stopped worker emits no heartbeat.

* The `decisions` table retains the original layout.  The independent profile ends in `-v2`.  Previous two-stage results are preserved and can coexist with new scores.  `would_alert_if_timely` is the score test alone.  `hit_below_priority` counts those positive scores outside priority.
* Join `notifications_v17` to decisions on `clip_id` and `profile` for actual outcomes.  An eligible delivery is reserved in `claims_v17` by device with unique capture time and PCM digest before invoking Windows.  Repeated receipts cannot trigger another request.  A failure or crash can lose a notification.  A reservation is never automatically retried.
* The first second uses the original mix53 scorer on 1 ms Hann spectra with two 500 ms blocks.  The special value 38009 uses the full 38.009174833370665 cutoff.  Other values are divided by 1,000.  A recording shorter than one second has unknown priority and cannot notify.
* V3 divides PCM by eight in floating point, applies the centred 17-tap symmetric V3-DaySleep-01 filter and rounds to PCM16.  Each recording starts fresh frame history.  The largest integer accumulator across complete 512-sample frames before output scaling is compared inclusively with 2,000 by default.  This evaluation does not alter V3 firmware.

## Validation

Tests cover frozen-model frame parity, independent inclusive thresholds, short input, changed audio, missing receipts, delivery eligibility, invalid and changed settings, mocked delivery, failures and deduplication.  The 1 January 2027 retrospective replay independently scored all 741 event WAVs, including 678 below priority.  Of 63 priority recordings, three also cleared the V3 threshold.  No additional recording cleared V3 on this particular night.  Twenty scheduled recordings were excluded and a second run skipped all 741 duplicates.  These are potential calls requiring human review.  Neither the replay nor the automated tests send a real notification.
