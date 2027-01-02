# Shared recorder firmware and V1 delivery proposal

2 January 2027 NZDT.  See the [1.0.19 implementation and bench checklist](../firmware/xiao_sd_v1/README.md).  The proposal and historical replay below preserve the original basis for testing.

## Current handoff

### 1.0.19 passed the daylight bench

On 2 January at 16:23 NZDT, V1 ran 1.0.19 with near-event delivery.  Fresh status after NTP and the final idle status both passed.  In the 90-second bench session the recorder measured 85.243 seconds of active listening with 100% coverage of that interval, zero open or completed gaps, zero read or conversion errors and no SD fault.  Setup and calibration are outside the active listening measurement.

The SD writer averaged 5.078 seconds per file including verification, with a maximum of 8.461 seconds.  V1 kept sampling through one 3.909333-second wait (375,296 detector samples).  There were no retriggers during the wait or full-buffer stops.  This exercises the previously failing path on the field card.

The first upload sent 11 WAVs.  The receiver contained all four new files (one scheduled sample and three events) and all seven from the earlier 1.0.18 test (one scheduled sample and six events).  All eleven had varying 192 kHz mono PCM16 audio and matched their receiver SHA-256 receipts.  The new four also matched the byte counts and FNV-1a values in the saved device reports.  The earlier seven were delivered by 1.0.19 as test audio.  Their original recording gaps remain.  The repeat pass checked 24 receipts across six bench folders and sent zero WAVs, with no failures or pending items.

Proceed with an overnight field trial on the normal power-only supply, keeping the receiver available.  The daylight bench separates recording from transfer.  Check simultaneous recording, scoring and near-event upload at field Wi-Fi strength, any reported pauses, and the morning backlog before concluding overnight reliability.  The phone microphone and read-only SD export remain separate checks.

### 1.0.18 bench history and 1.0.19 simulations

The previous application was 1.0.18.  Its fresh post-NTP status passed with near-event delivery.  The PC received advancing, non-flat mono PCM16 at 192 kHz exclusive and 48 kHz shared, 201 callbacks per test and no flags.  Neither this test nor Windows resampling confirms the phone path or ultrasonic bandwidth.  Automatic daylight scans yielded to USB after 174, 773 and 411 receipt checks.  The final 15:45:12 NZDT result completed 1,870 checks in 26 folders in 294 seconds with no failed or pending work.  V1 remained on the application port.  Those checks exclude bench folders.

The 90-second daytime test beginning 15:32:42 NZDT reported a periodic WAV, six event WAVs, 7,857,664 accepted detector samples (81.850667 seconds), no capture or conversion overruns and no latched SD fault.  It failed the continuous listening requirement.  Completed gaps totalled 3.882342 seconds including the conservative DMA margin.  The remainder of the 90 seconds also includes setup, clock rounding and about 3.003 seconds of calibration.  The last SD operation took 3.253292 seconds.  The helper stopped before requesting either bench upload.  No matching receiver copies were present until the following 1.0.19 bench pass.

The bench uses the production capture loop but skips live uploads and pulse scoring.  A busy writer could make 1.0.18 stop the sampler even at an ordinary event tail.  The summary does not supply individual gap reasons.  Windows registered the V1 SD Recovery disk after a read-only export request.  Initial log capture failed.  The specific bench session log was still unavailable at handoff.  The revised read-only helper checks the full status, reports drive visibility and handles file read errors separately.  Reset exits the one-shot storage mode.  The next recording test can proceed without the prior log.  SD export remains unqualified.

The [1.0.19 change](../firmware/xiao_sd_v1/README.md) holds the original clip endpoint, continues sampling while space remains, restores that endpoint after a quiet wait and keeps an intervening retrigger in the same event.  It retains the explicit pressure stop at buffer capacity, the detector, SD verification and the zero-gap gate.  The private bench tool also keeps timing diagnostics locally when it sees a failed run.  No changes were made to the receiver or the card format.

Windows tests and [all four Arduino builds](https://github.com/TheReverendCard/NZRTAudioBatMonitor/actions/runs/53237140581) passed.  A separate deterministic replay varied the first save delay (580 to 1,810 detector blocks, eight values) and one subsequent trigger (ten block positions) through both production loops.  Of 80 cases, 42 paused on 1.0.18 and two on 1.0.19.  Both remaining cases had a 9.653-second write and an event within 134 ms of the periodic clip ending.  The half-second pretrigger counts against the ten-second capacity.  This deliberately chosen timing grid measures neither field frequency nor a guaranteed improvement on this card.

### V1 1.0.18 USB and daylight repair history

On 2 January the installed version remained **1.0.17**.  The [1.0.18 candidate](../firmware/xiao_sd_v1/README.md) is staged separately.  No production receiver, policy, notification, V2 or V3 changes.  Keep the original card and installer.  Recording sensitivity, near-event delivery, the audio descriptor, PDM sample processing and no-card policy are unchanged.

* The 1.0.17 daylight helper timed out at status before requesting its bench recording.  Windows could open both 192 kHz exclusive and 48 kHz shared but received zero frames during an automatic audit.  Both interfaces belonged to V1.  The user also saw a stationary recording clock on a phone.
* Opening the same Windows endpoint promptly after RESET delivered 599,040 frames at 192 kHz and 152,160 frames at the Windows shared 48 kHz rate, with no callback flags.  These were short counters.  No audio was retained and neither amplitude nor ultrasound response was tested.
* Three automatic cold-start checks finished at 15:05:35, 15:18:43 and 15:26:24 NZDT.  They took 296, 296 and 297 seconds.  Each checked 1,870 receipts across 26 folders, sent zero WAVs, and ended complete with no failures or pending work.  After the last two passes the application port disappeared while attached.  The foreground scan blocked audio startup and command service.  The old idle checks let V1 sleep after the pass when CDC and audio were closed.  This diagnosis concerns the daytime bench issue.  It does not establish a cause for older night outages.
* The repair reserves a 30-second window for USB after startup, commands and dedicated mic use on a configured data host.  A data host prevents normal daytime sleep, including selective suspend.  A plain power supply still permits autonomous sleep.  Automatic checks poll for mic and serial requests and unwind before handling them.  On interruption confirmed receipts survive, the current audit remains due, and no extra Wi-Fi failure is counted.  Explicit bench work retains ownership until it finishes.  Frequent USB requests can postpone the full audit.
* The local 1.0.18 installer requires a complete current status block with a known clock.  The NTP fallback described below is historical.  The matching bench helper retries partial status and reports the current stage.  The private Windows Mic-Test.py checks two advancing intervals at each rate and sampled amplitude variation without saving audio.  A shared 48 kHz stream cannot establish ultrasonic coverage.
* Windows host simulations passed including the large receipt scan, 35 interruption points in a single-clip pass, media reads, HTTP acknowledgements, Wi-Fi interruption, USB state changes and charger-only behaviour.  The timing and policy integration tests also passed on disposable receiver copies, with link creation simulated for the policy suite.  Local configuration and helper checks passed.  The Windows sandbox blocked the private cross-compiler.  [Build 53235568905](https://github.com/TheReverendCard/NZRTAudioBatMonitor/actions/runs/53235568905) at 9b2a8a2dab passed Linux host checks and all four Arduino 4.0.0 XIAO ESP32-S3 OPI builds.  The portable V1 profile uses 1,234,963 bytes of flash and 120,268 bytes of static RAM.  The onsite installer must build the privately configured image in desktop PowerShell.
* Hardware gates still open on 1.0.18.  Check post-sync status, power down to refit the card and try the PC mic during an automatic audit, as well as on initial attachment.  Repeat on the phone.  Close audio clients for the 90-second daylight test and both upload passes.  Check a separate power-only cycle for ordinary delivery and sleep before treating it as a field-qualified build.

### 1.0.17 installation history

V1 was upgraded to 1.0.17.  Keep 1.0.16 for rollback.  Its daylight no-card suppression is retained.  The 1.0.17 build adds dual-buffer storage and delivery, sample-contiguous rollover where the second buffer is available, age-aware priority and quiet-interval retries, verified remount recovery, offline timing, manual USB time, 192 kHz USB microphone, exclusive read-only SD export and four XIAO capability profiles.  Retain the reference V1 detector and immediate delivery default.  Benchmark with the dedicated 90-second test and a spare card, then compare overnight coverage and energy.  The recorder, receiver adapter and watcher have separate installation states.

The optional [policy adapter](../firmware/xiao_sd_v1/remote/V1_POLICY.md) and [whole-clip watcher](../tools/receiver-shadow/README.md) are prepared.  They require local deployment for remote settings and explicit live receipts.  Keep alerts disarmed unless enabled for the device.  The hardware trials, V2 and V3 porting, BLE provisioning and authenticated OTA remain open.  This branch does not change live services or either of those recorders.

### USB verification after a 1.0.17 upload

The first 1.0.17 upload completed and V1 enumerated as the TinyUSB application.  The initial desktop status check timed out.  Keep flash completion separate from the running health receipt and from recording qualification.

The Arduino ESP32 4.0.0 USBCDC driver sets the console connected flag only with DTR and RTS both asserted.  The previous local checker left RTS low.  Individual log lines could arrive while the recorder still withheld the status block.  The corrected private installer asserts both lines on the verified application port, checks identity again before writing and sends only the lower-case s command at 115200 baud.  Keep Serial Monitor and USB microphone clients closed while checking.  The application port can differ from the loader port.

Use `Install-V1.py --status --watch` with Python 3.12 to continue after an upload.  It checks the running application without flashing and starts the log-only watcher after a successful check.  Give it up to 112 seconds once the application port is found.  If the board is asleep, tap RESET once with BOOT released.  Reserve BOOT for a deliberate loader operation.  The watcher stays open after verification.  Stopping that watcher leaves the usual WAV receiver independent.

The next check confirmed 1.0.17, near-event mode and all non-clock flags, then reported NTP success after a pre-sync Clock_known=0 block.  The checker previously kept the first reading until timeout.  The firmware sets clockKnown and anchors UTC before printing the successful NTP result.  This is evidence of synchronisation at that moment.  The absence of a later status block is unresolved.  The SD delivery pass and active recording can both delay serial service.

The 1.0.17 private checker requests another status after a successful sync.  When the only missing check was Clock_known=0 and the same verified connection reports a complete, recent NTP success, it allows seven seconds for the preferred fresh block.  The fallback receipt retains Clock_known_at_status=0 and marks clock_confirmed_by_ntp=1 and post_sync_status=0.  It cannot verify subsequent responsiveness, card state or recording quality.  Never infer a successful sync across port changes or from an old saved receipt.  Sixteen simulated scenarios cover the normal route, transient port errors, a later NTP result, an intervening reset, invalid clock evidence and independent faults.  The subsequent real check passed on 2 January at 15:00 NZDT using that NTP fallback.  The pre-sync block reported the V1 profile, allocated buffers, writer and shadow scorer ready, 192 kHz USB and SD export available, no storage fault or capture hold, and upload filtering off.  A fresh post-sync status block, SD recording, receiver delivery, USB audio and sustained field coverage remain unverified.  The watcher and receiver adapter are separate from this device check.

### Daylight bench procedure for the private V1 build

The local Bench-V1.py helper sits beside Install-V1.py and uses its device identity checks.  The default invocation checks local paths only.  Fit the card while unpowered, close audio and serial clients, leave the WAV receiver running and use `py -3.12 -B Bench-V1.py --run` during daylight.  It requests a fresh clock-known status, a 90-second background capture, two bench delivery passes and an idle status.  It neither flashes nor clears storage faults.  Add `--storage` on a spare card to run the additional two-file synthetic write and remount test.

A pass requires no reported recording pauses or capture errors, verified SD readback, a complete nonconstant ten-second 192 kHz mono PCM16 sample and matching local receiver WAVs and receipts.  The second pass must transfer zero WAVs.  The existing receiver stores the flattened bench filenames directly under Clips with capture_valid false.  These should be excluded from general recursive audio counts.  Each manual upload includes outstanding older bench sessions.  Wait for the final idle status before powering down.

The helper passed eight simulated cases including invalid audio, transfer and storage results.  This procedure does not test concurrent live night uploads, field Wi-Fi range, true ultrasonic sensitivity, USB audio streaming or SD export.  Record physical results separately.

## Historical 1.0.15 baseline

V1 already runs as an autonomous monitor on ordinary USB power with no battery.  Preserve that behaviour across profiles.  A power supply alone does not open a USB audio stream.  Presenting V1 to a computer or phone as a USB microphone is separate work.

V1 [1.0.15](../firmware/xiao_sd_v1/README.md) passed its local post-flash status check on 2 January.  The clock was known, both recording buffers and the upload slot were available, shadow scoring was ready, priority enforcement was off and no capture hold or storage fault was reported.  The check does not validate a night of operation.  Keep the known working version available for rollback.

V1 currently offers each eligible triggered WAV for immediate transfer after SD verification.  It has one background upload slot.  A busy slot, cooldown, unsuccessful transfer or unavailable worker can leave a file waiting for daylight.  Scheduled recordings normally wait for daylight.  The event POST has a 20-second deadline.  A complete ten-second clip contains 3.84 MB, requiring more than 192 kB/s to include an acknowledgement in that budget.  V1 can listen during a transfer but still stops to save and verify SD audio.  On cold boot, current firmware requires configured Wi-Fi and fresh time for scheduled recording.

## Shared direction

The agreed direction is one maintained source tree for V1, V2 and V3, with independent hardware and recognition profiles.  Use a shared recorder core with small board profiles for pins, microphone acquisition, available memory, USB support, SD, Wi-Fi, Bluetooth and LoRa.  Keep physical capability, operator choice and current availability separate.  A missing optional peripheral on a board sold without it is normal.  An expected card disappearing is a fault.  Compile out unavailable drivers.  Keep detector choice separate from the board profile.

| Operating case | Intended behaviour |
|---|---|
| Phone or computer opens USB audio | Use the existing V3 TinyUSB microphone path with V1's full-rate PCM.  Stream 192 kHz mono PCM16 on supported boards without requiring a card, Wi-Fi, a battery or time sync.  Keep serial controls. |
| USB power supply or battery, no audio host | Preserve V1's existing battery-free monitor operation.  Do not infer microphone mode from USB power or serial connection.  Return to monitoring after host audio closes if power remains. |
| Working SD, no configured or reachable Wi-Fi | Record locally.  Allow time input by USB or a trusted radio source where fitted.  With unknown time, allow continuous capture using boot ID and sample offsets.  Mark UTC unknown and avoid scheduled sleep until time is trustworthy. |
| No SD, usable network | Prioritise delivery of the only audio copy.  Do not defer a RAM-only clip on a low score.  Bound buffering and count losses explicitly. |
| No durable storage and no reachable audio sink | Offer USB microphone operation, local indication or available metadata reporting.  Never claim that audio is archived. |
| Optional LoRa | Use for clock or compact metadata only when fitted, configured and tested.  V1 has no such radio. |

## V1 decisions

1. **Record.**  Keep the existing 512-sample detector at 96 kHz, 20 kHz high-pass, RMS threshold of twice background with a floor of 4, 192 kHz WAV, up to 0.5 s pre-trigger, three-second tail, ten-second limit and scheduled samples.  Neither transfer nor alert policy can veto a recording.  Compare actual listening gaps as well as detector output.
2. **Deliver.**  Default to trying every triggered WAV promptly.  When work accumulates, favour likely bat clips and treat unscored clips as unknown.  Use PulseMix to order a queue only when a choice exists.  Age waiting items so they cannot starve.  Drain the queue during quiet intervals, even before dawn.  Keep the daylight scan to reconcile receipts.  Retain explicit morning-only and optional strict priority-only overnight modes.
3. **Notify.**  Require an opt-in, a fresh trusted capture time, an eligible live event and deduplication.  Exclude tests, routine clips, replay and stale backlog.  Use a separate threshold on the adjusted whole-clip model, initially in shadow.  The current [watcher](../tools/receiver-shadow/README.md) scores only PulseMix priorities and cannot send alerts.  To make live decisions independent of queue order, allow scoring of all timely arrivals.  A delayed WAV cannot support an instant receiver decision.  For a metadata-only path, qualify an onboard prediction separately.

### Queue implementation

Reuse verified SD file identities and receipts.  Queue file references with score, age and byte count.  Keep one SD owner and bounded reads.  Yield to capture and writing.  Avoid an unbounded queue or a third full-size RAM clip.  Let a busy worker finish its current transfer.  Start the next queued file at an eligible idle opportunity, reusing the association during bursts.  On stalls, apply backoff and preserve outstanding receipts.  Test a size-aware transfer budget with separate no-progress, cancellation and shutdown limits before changing the 20-second cap.  Report pending count and bytes, oldest age, effective delivered B/s, timeouts, retries, missing acknowledgements, capture gaps and radio time.

### Replay evidence

For the night starting 1 January, all 741 triggered 192 kHz mono PCM16 receipts were checked against the audio.  The 20 scheduled samples are excluded.  Total event PCM was 1,132.34 MB.  The interval from first to last event start averaged about 32 kB/s.  The largest rolling ten-minute load was 104.21 MB across 35 event starts, about 174 kB/s.  These are production rates, excluding Wi-Fi and receiver overhead.  Actual service capacity varies.  A night-wide noise count cannot predict whether the radio can keep up.

| First-second mix53 priority | 1 January events | 1 January PCM, MB | Prior 12 nights, graded event WAVs | Grade 4–5 prioritised |
|---|---:|---:|---:|---:|
| All | 741 | 1,132.34 | 3,153 | 32/32 |
| Existing cutoff, 38.009174833370665 | 63 | 118.47 | 412 | 32/32 |
| 40 | 43 | 80.95 | 321 | 32/32 |
| 42 | 35 | 64.69 | 231 | 32/32 |
| 45 | 22 | 39.10 | 148 | 30/32 |

Replaying the adjusted whole-clip model on **all 741** event WAVs produced the same three scores at or above 2,000 as the original two-stage replay.  All three cleared 42 in the first stage.  Only one cleared 45.  These are ungraded candidate recordings.  Priority bytes are neither an estimate of actual traffic saved nor a cap on delivery.

The 12 graded nights starting 19–30 December used the existing first-second cutoff followed by the adjusted V3 Trial 01 peak.  Each row counts clips, not distinct bat passes.

| Peak required | Grade 5 of 22 | Grade 4 of 10 | Grades 1–3 of 3,121 |
|---|---:|---:|---:|
| 1,080 | 22 | 7 | 6 |
| 1,404 | 22 | 6 | 6 |
| 2,000 | 22 | 5 | 0 |
| 2,500 | 18 | 2 | 0 |

Use 38.009 as the displayed starting priority and 42 as an optional stricter trial.  Retain full precision in code.  Start notification evaluation at 2,000.  This adjusted score applies to V1 audio, independently of V3's field threshold.  Recheck on independent nights.  These data cannot establish sensitivity to unrecorded calls or future false-alert rates.

## Configuration and rollout

Use one versioned settings model across USB serial, authenticated Wi-Fi check-ins and later Bluetooth LE setup.  Expose upload scheduling, queue priority, alert eligibility, alert threshold and freshness separately.  Preserve the last validated configuration, reject unsupported settings and report the applied revision.  Keep the existing timing protocol compatible with older clients.  Protect the reference capture profile from accidental changes.  The current timing endpoint needs a receiver update and cannot set thresholds.

Reuse V3's queued writer, remount checks and recovery concepts where they fit V1 memory and SD verification.  Bench-test with a real microphone, simultaneous writes, no network, a removed card, a slow receiver, a lost acknowledgement, a power interruption and USB host changes.  Compare listening time, queue age and energy with 1.0.15 before rollout.  Keep V2 and V3 deployments independent until each profile passes.

For later Wi-Fi OTA, the V1 default 8 MB layout already assigns two application slots.  Verify the actual partition table, board identity, image authenticity and bootloader rollback behaviour for each target.  Stage only in a maintenance window with sufficient power, preserve settings and the recording card, then confirm capture and storage after reboot before accepting the update.  Test interrupted and failed updates on a spare unit.  Keep USB recovery available.
