# V1 recording recovery and a separate V2 acoustic trial

**31 December 2026 · revised hardware plan.**  The deployed V1 has no LoRa radio.  Recover its recordings, investigate the reported delivery gap and test the repair independently.  V2 (XIAO RT) is the next candidate for a recogniser trial and, once hardware is verified, private acoustic activity alerts.  No live BA1 sender has been qualified on either recorder.

## V1 update on 31 December 2026

The deployed 1.0.9 recorder retained 2,449 distinct night WAVs during the four nights beginning 27–30 December.  All passed the WAV, session, metadata and PCM checks.  Of these, 997 already had daily copies, 14 had genuine Wi-Fi receipts only, and 1,438 were still on SD.  Separate bench and startup clips stay outside daily inputs.  The 27 December main session had about 49.8% logged listening coverage.  Recovered recordings cannot fill microphone pauses during SD saves.  The short additional sessions at dawn follow a clock correction.  Keep both sessions and their original timing information.  These are recordings, not counts of bat passes.

[1.0.11 candidate](../firmware/xiao_sd_v1/README.md) gives pending files priority over slow receipt audits and rotates night folders during existing save pauses.  It keeps the 192 kHz audio path, the detector, SD retention and both readbacks.  See [tested commit](https://github.com/TheReverendCard/NZRTAudioBatMonitor/commit/a4702a6197b9f6bbfced5523be1daf1fd8f905ff) and [successful XIAO ESP32-S3 build and simulation](https://github.com/TheReverendCard/NZRTAudioBatMonitor/actions/runs/52843178586).  The unconfigured image used 1,126,659 bytes of flash and 76,252 bytes of global RAM.  No hardware was flashed.  Retain 1.0.9 for rollback.  Test with a spare card and isolated receiver, including long-folder rollover, a failed upload, reboot, recovery and clock drift before deployment.  Do not use the recovery card for this test.  No LoRa work on V1.

## Protect the data

1. Record the time, observed power state, installed boards, wiring and receiver logs.  Preserve the card before booting experimental firmware.  With power off, remove it and keep the original offline.  Copy the whole card read-only, including journals, sidecars, pending and completion markers.  Verify the copy.  For a failing card, image it first and work on the image.
2. Reconcile night and startup folders with receiver records by stable name, length, rate and audio hash.  Keep matching, missing, conflicting and incomplete records separate.  Stage missing WAVs outside normal imports until validated.  Preserve the originals and the original receipt history.  Never promote partial recordings on the strength of filenames alone.
3. Identify the running build and preserve a rollback path.  Separate a recording gap from a delivery backlog.  Inspect SD faults, clock validity, pending files, acknowledgement failures, sleep and retry deadlines.  A reset alone does not establish the cause.  Record equipment downtime separately from recogniser misses.
4. On a spare card, test the repair with a multi-session backlog, an unreachable receiver, a restart and recovery.  Confirm normal capture, backlog recovery and WAV ingestion before redeploying V1.  Leave radio code out of this repair.

## V2 recogniser trial

1. Keep V2's current detector, capture, Wi-Fi delivery, WAV joining and BatDaily review unchanged.  Compare a fixed candidate offline on later, independently reviewed recording nights.  Record the version, fixed threshold, original clip ID, grade, and both decisions.  Separate uncertain grades, missing audio and service interruptions.  Count each reviewed source once.  Do not count a joined file again alongside its parts.  Results on saved clips cannot reveal activity never recorded.
2. The GUARD6 build already has an optional shadow model slot.  Check the running firmware and configuration against the backed-up build.  This slot accepts compatible NZRTMLP1 weights.  The experimental 500 ms PulseMix spectral rule uses a different computation and needs a separate implementation and timing checks.  Neither candidate may suppress capture, change uploads or generate live alerts in shadow mode.
3. On the bench, enable just the proposed scorer alongside the current trigger.  Compare capture gaps, busy buffers, processing time, upload acknowledgements and energy against the same workload with scoring off.  Keep the live audio receiver available.  Measure changes one at a time and keep a rollback build.

## Separate MeshCore bench trial

The V2 reference build targets XIAO ESP32-S3 with Wio SX1262.  Check the fitted board, antenna, supply, active firmware, radio profile and identity before transmitting.  Use an independent compatible bench sender if V2 is needed for baseline recordings.  A working MeshCore radio or a V3 receive test alone does not demonstrate BA1 delivery.

- Keep alerts off by default.  First log a shadow record per new trigger, excluding routine clips and historical backlog.  Link the durable clip ID, capture UTC and sender sequence locally.  Queue radio work away from microphone sampling, recording buffers and audio transfers.  Measure additional gaps, storage errors and power against a radio-off baseline.
- Reuse [BatActivity.h](../firmware/meshcore_trapnz/BatActivity.h) and [the acoustic station protocol](../firmware/meshcore_trapnz/BAT_ACTIVITY.md).  Send a private plain MeshCore message containing `BA1,sequence,utc_seconds,battery_mV`.  A trigger reports unreviewed activity.  Send no WAV, species inference or trap state.  Use zero for unknown voltage and wait for valid capture time.
- Use a separate non-admin identity.  Preserve the shared BA1/TN1 sequence across reboots, retry identical bytes in order and limit airtime.  Track pending notifications separately from WAV receipts.  The gateway holds 32 records per peer including health and has a 64-sequence replay window.  Log deferrals and overflow.  No LoRa or MQTT response may mark a WAV delivered or permit its deletion.
- Follow [the gateway guide](../firmware/meshcore_trapnz/FIELD.md).  Confirm the gateway runs r6 or another compatible build, bind the full peer key locally, set permission 1 and allow the matching sensor ID in the extended receiver.  Keep the administrator companion separate.  Retain the existing audio receiver, BatDaily and deployment mapping.

## Acceptance criteria

A synthetic receiver demo tests storage and publishing only.  Separately prove a real transmission with a dedicated test sender.  Compare the same sensor ID and sequence on the sender, receiver, Home Assistant event and separate morning export.  Check gateway queue and delivery counters.  Pull again and require zero new records.  Repeat after an outage and restart.  Reconcile actual captures and received WAVs independently.  Test field coverage after the bench run.  Do not count alerts as additional verified bat observations.
