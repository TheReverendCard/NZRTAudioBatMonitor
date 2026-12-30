# V1 recording recovery and acoustic notification trial

**31 December 2026 · next service visit.**  Recover the recordings and diagnose the reported delivery gap first.  Add a separately switchable MeshCore alert trial to the V1 update if the hardware and bench checks permit it.  This is a work plan.  The current recorder firmware has no validated BA1 transmitter.

## Protect the data

1. Record the time, observed power state, installed boards, wiring and receiver logs.  Preserve the card before booting experimental firmware.  With power off, remove it and keep the original offline.  Copy the whole card read-only, including journals, sidecars, pending and completion markers.  Verify the copy.  For a failing card, image it first and work on the image.
2. Reconcile night and startup folders with receiver records by stable name, length, rate and audio hash.  Keep matching, missing, conflicting and incomplete records separate.  Stage missing WAVs outside normal imports until validated.  Preserve the originals and the original receipt history.  Never promote partial recordings on the strength of filenames alone.
3. Identify the running build and preserve a rollback path.  Separate a recording gap from a delivery backlog.  Inspect SD faults, clock validity, pending files, acknowledgement failures, sleep and retry deadlines.  A reset alone does not establish the cause.  Record equipment downtime separately from recogniser misses.
4. On a spare card, test the repair with a multi-session backlog, an unreachable receiver, a restart and recovery.  Confirm continuous acquisition and normal WAV ingestion before enabling radio tests.

## Optional V1 update

The historical V1 design reserved a LoRa chip-select pin.  Confirm the actual radio, antenna, supply, SPI sharing, chip selects, interrupt, reset and BUSY wiring.  A V3 receive-only trial does not establish V1 transmit capability.  If the hardware differs, keep the recorder repair independent and develop the sender on a spare compatible board.

- Keep alerts off by default.  First log a shadow record per new trigger, excluding routine clips and historical backlog.  Link the durable clip ID, capture UTC and sender sequence locally.  Queue radio work away from microphone sampling and SD writes.  Measure additional gaps, storage errors and power against a radio-off baseline.
- Reuse [BatActivity.h](../firmware/meshcore_trapnz/BatActivity.h) and [the acoustic station protocol](../firmware/meshcore_trapnz/BAT_ACTIVITY.md).  Send a private plain MeshCore message containing `BA1,sequence,utc_seconds,battery_mV`.  A trigger reports unreviewed activity.  Send no WAV, species inference or trap state.  Use zero for unknown voltage and wait for valid capture time.
- Use a separate non-admin identity.  Preserve the shared BA1/TN1 sequence across reboots, retry identical bytes in order and limit airtime.  Track pending notifications separately from WAV receipts.  The gateway holds 32 records per peer including health and has a 64-sequence replay window.  Log deferrals and overflow.  No LoRa or MQTT response may mark a WAV delivered or permit its deletion.
- Follow [the gateway guide](../firmware/meshcore_trapnz/FIELD.md).  Confirm the gateway runs r6 or another compatible build, bind the full peer key locally, set permission 1 and allow the matching sensor ID in the extended receiver.  Keep the administrator companion separate.  Retain the existing audio receiver, BatDaily and deployment mapping.

## Acceptance criteria

A synthetic receiver demo tests storage and publishing only.  Separately prove a real transmission with a dedicated test sender.  Compare the same sensor ID and sequence on the sender, receiver, Home Assistant event and separate morning export.  Check gateway queue and delivery counters.  Pull again and require zero new records.  Repeat after an outage and restart.  Reconcile the SD and received WAVs independently.  Test field coverage after the bench run.  Do not count alerts as additional verified bat observations.
