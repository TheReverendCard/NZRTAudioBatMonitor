# V2 GUARD7T | Selective audio and MeshCore activity

**2 January 2027 NZDT · Source candidate for the existing V2 XIAO ESP32-S3 with Wio SX1262.**  The detector, 250 ms of pre-trigger audio, two-second 192 kHz mono recordings, schedule, existing preferences, lossless transport, receiver and BatDaily joins stay in place.  No device, R1 station, receiver or repository was updated.  No firmware binary or private configuration is included.

**Start with `Build-V2.cmd` on the original PC.**  It needs no board.  Windows returned error 623 (Illegal System DLL Relocation) at Xtensa compiler startup during preparation.  The desktop checks below passed.  A successful ESP32 build, board tests and a separate R1 enrolment are outstanding.

## Decisions after capture

| Stage | Default action |
| --- | --- |
| Capture | Use the existing GUARD6 first pass.  Keep the deployed evolved detector with legacy assist.  Neither new recogniser can prevent a trigger. |
| Wi-Fi WAV | Upload if V3 reaches 600, or if both PulseMix reaches 35 and V3 reaches −900 on that original clip.  Otherwise release the clip and log FILTERED. |
| MeshCore | Require V3 at 1,404 or higher.  Count only the first hit per continuous set of overlapping recordings.  The pulse-train rule stays in shadow, as on V3.  Sending requires a bound and enabled peer. |
| Unscored | A complete WAV with a missing, interrupted, invalid or timed-out score stays eligible for Wi-Fi.  It cannot qualify for an alert.  The two-second scoring budget runs from admission to the scoring queue. |
| Diagnostics | Preserve the manual, synthetic, load-test and raw bench paths.  They do not create BA1 messages. |

The new Wi-Fi rule would have uploaded **3,154 of 10,637** archived V2 clips.  It preserved every component of all 253 grade 4 or 5 reviews.  Of 73 grade 3 reviews, 56 retained audio.  Of 10,080 grade 1 or 2 reviews, 2,764 retained audio.  The weak 1 January 22:40:36 example scores 735 on V3 and uploads without a notification.

The broader option would upload 7,266 clips and retain 71 of the 73 grade 3 reviews.  Both choices kept all confirmed recordings.  PulseMix 38 with the same V3 floor also kept all confirmed recordings but had less headroom above the 39.54 weakest confirmed example below the V3 override.  Raising the V3 support floor from −900 to −700 lost a confirmed recording.  These are retrospective results and several nights informed development.  See [replay details](tests/replay/REPLAY.md).

For December and the night of 1–2 January only, 183 high-scoring clips grouped into 148 proposed alerts.  The highest grades in those groups were 133 confirmed, 12 possible and three low.  Of the 176 confirmed groups, 43 would upload without alerting.  A group represents overlapping audio and can contain more than one pass.  No radio delivery is implied.

## Local build and checked application update

1. Extract the entire folder on the original Windows PC.  Keep the existing GUARD6 archive in Documents/Bat/Firmware/GUARD6/20261119T042916Z, GUARD4_Tools, the V2-next-shadow PlatformIO cache, and the installed Python 3.12 environment.  The package reuses them.  Run `Build-V2.cmd`.  It verifies the GUARD6 receipt, source files and original image, then stages a fresh project in a timestamped directory under `C:\workspace\V2-G7T`.  It checks the newly compiled application ID, size and partition table before registering a successful build.  Private settings, serial logs, flash backups and binaries stay on this PC.  Keep them private.  A failed build never enables a new image.
2. For the existing V2, keep the Wio SX1262 and antenna attached.  The original radio initialisation is required even when bat notifications are off.  Close other serial programs.  Use daytime standby after outstanding WAVs have drained.  Run `Update-V2.cmd` only for a supervised bench check after a successful build.  The helper uses the original USB identity from the GUARD6 deployment report, even if the COM number changes.  It checks the running build, detector selection, WAV setting, guard state, idle status and standby.  It backs up all 8 MiB and checks the installed application and partition bytes.  It stops before writing unless the displayed build ID is typed.  The only write is the application at 0x10000.  It verifies image readback and requests fresh startup status.  The USB procedures were simulated on the desktop.  A reset or disconnected port can interrupt verification after writing.  Inspect the private transition log and actual running version before retrying.
3. With a terminal at 115200 baud, use `nzrt status`, `nzrt tiers status`, `nzrt ba1 status` and `nzrt time`.  Check for NZRT-J6-GUARD-7T, available=1, evolved with assist=1, wav=on, no guard fault, a valid clock, and BA1 disabled until provisioned.  Keep the existing WAV receiver active.  A supervised `nzrt record now` checks the diagnostic path only.  Verify microphone continuity, busy counts, peak memory, transfer times, acknowledgements, battery use and real decisions in a controlled recording session.  Compare shadow and selective runs on the same inputs.  Do not treat a synthetic signal as a field observation.
4. See [BA1.md](BA1.md) for R1 enrolment and testing.  The PR2100 notification service needs its own entry for V2.  The direct, authenticated storage receipt supports the shared R1 r12 path.  The recorder does not impersonate the existing spare.  Run a separate radio-on comparison to measure any interference or flash stalls before deployment.
5. To resume the original upload behaviour immediately when idle, use `nzrt tiers legacy`.  To restore the archived application on a responsive V2, first drain pending alerts and turn BA1 off.  Use `Restore-GUARD6.cmd` in standby.  This checks the installed 7T image against the saved build and performs another backup before restoring only the original application.  Preserve NVS and SPIFFS, including identity, sequence and pending state.  The rollback helper requires the application to respond over USB and the matching build record to remain current.  Avoid replacing that record with a new build while testing this one.

## Persistent local USB controls

| Command | Behaviour |
| --- | --- |
| `nzrt tiers status` | Show thresholds, counts and BA1 status. |
| `nzrt tiers selective` | Default.  Apply the full rule above.  BA1 can dispatch only after separate enrolment and activation. |
| `nzrt tiers broad` | Upload when PulseMix reaches 32.04293 or V3 reaches 600.  Identical alert threshold. |
| `nzrt tiers shadow` | Upload every complete eligible clip and log selective decisions.  No acoustic dispatch. |
| `nzrt tiers legacy` | Restore the original GUARD6 analysis and upload choices.  No acoustic dispatch. |
| `nzrt ba1 off` | Pause the sender independently of WAV settings.  Check pending and dirty state before a power cycle or mode change. |

Choose modes while idle.  The existing WAV enable switch still applies.  The Wi-Fi command allowlist and other MeshCore functions have not changed.  Small health, event and decision logs remain available even when audio is filtered.  The projected reduction refers to WAV counts, not all network bytes.

## Implementation notes for maintainers

The overlay is based on the archived GUARD6 field source with the V2-next-shadow clip leases, the existing full-clip PulseMix port, the Trial 01 scorer and model from V3-DaySleep-02 and the site's BA1 encoder.  The G7B signal generator and simulated radio are excluded.  The original first-pass detector stays byte-identical.  The five original clip buffers, 300-second expiry and six-attempt HTTP limit remain.  New events still share a filling buffer.  No adaptive eviction was added.  Receiver and acquisition faults must be measured separately from decisions.

The DSP assigns one admission order and overlap group from sample positions.  Adjacent intervals, input gaps and run changes start new groups.  The worker reads a completed PCM lease.  In selective, broad and shadow modes it replaces only the slow legacy shadow score for ordinary complete clips.  An explicitly promoted legacy model and diagnostic inference are preserved.  The main loop consumes results in admission order, withholds only an undecided first POST, and releases its buffer only after both readers and delivery are finished.  No failed POST can later become a score-based discard.  A qualifying group uses the first recording's timestamp.  That time can precede the highest-scoring component.  The group count is independent of enrolment, receipt and actual RF delivery.

A quiet dispatch opportunity requires 7.5 seconds since the main loop saw the latest completed capture, fewer than two queued DSP blocks, no active capture, pending score, test or audio pressure, and at least two free slots.  The bounded sender stages observations in RAM and commits them to NVS before first send.  A reset before commit can lose staged notifications.  Queue, clock and storage limits are described in BA1.md.  The original recording service continues even if notification storage is full.

## Checks performed

- Source staging verified against the original private GUARD6 archive.  The four changed C++ translation units passed a GNU++11 syntax check with the installed ESP32 headers using a 32-bit Clang parser.  This does not link Xtensa code.
- `tests\host.cmd` exercised the integrated worker and original lease tests with mocked board interfaces.  Checks covered score boundaries, reordered completions, shared recording spans, gaps, late results, pressure, retries, modes, unavailable scorers and diagnostic isolation.  Nine real PCM components were also run through the integrated logic.  To repeat, run `py -3.12 -B tests\make_fixtures.py "%TEMP%\v2-fixture.bin"` with a new output name, followed by `tests\host.cmd "%USERPROFILE%\Documents\Bat\Firmware\GUARD6\20261119T042916Z\Source" "%TEMP%\v2-fixture.bin"`.
- `tests\check_policy.cpp` checked the actual C++ decision function across all 10,637 archived score pairs, including 269 constituent clips in confirmed reviews.  See the replay directory for the reproducible score sweep and aggregate CSV files.
- `tests\radio\check.cmd` exercised persistence, restarts, duplicate receipts, retry identity, queue limits and error handling using test doubles.  `tests\test_receiver.py` checked synthetic raw and packed uploads, response hashes and a skipped sequence with the installed receiver and joiner.  The joined samples matched exactly.
- `py -3.12 -B tests\test_prepare.py` simulated the USB update, cancellation, rollback and mismatch checks with no device.  There is no ESP32 timing, energy, field sensitivity or real radio result for this build yet.

