# GUARD9 validation and recovery notes

See the [earlier investigation](../rt_guard8u/DIAGNOSTICS.md) for the evidence that motivated these changes.  These results describe software tests.  No recordings, private configuration, device identifiers, flash contents or credentials are included.

## Clock and upload delivery

The previous controller could wait a day after a failed first attempt.  Five approved clips on an earlier build expired without UTC.  All five were below the acoustic notification cutoff.  Without UTC a first hit is counted as unsynchronised and never enters the notification queue.  Already queued alerts wait for a valid clock.

The new initial retry delay is measured from the end of each failed attempt.  The 180-second limit leaves time inside a fresh five-minute WAV lease for association and NTP.  A prolonged outage or a full RAM queue can still cause losses.  A new clock can date a retained clip from its boot-relative timestamp.  GUARD9 does not invent timestamps or send a backlog of previously suppressed alerts.

The host test exercises the actual clock code with mocked Wi-Fi and NTP.  It checks repeated failures, recovery by NTP and authenticated remote correction, upload ownership of Wi-Fi, reprovisioning, day-long refresh and timer rollover.  A simulated third attempt obtained UTC at 121.996 seconds.  The retry limit is intended for mains-powered V2.

## Scoring and USB

The new scorer matched completed GUARD8U reference results on 10,637 original clips.  All 7,977,750 V3 frame positions, onset results, selective upload decisions and alert decisions agreed.  The shortcut avoided 19,920 of 42,548 PulseMix blocks.  This measures work inside one scorer.  It cannot predict the reduction in elapsed time on an ESP32 or biological sensitivity.

Mock tests covered cancellation, deadline fallback and duplicate group suppression.  An independent stream check compared 512,000 detector and WAV samples, checked the USB payload and simulated 100 transitions across daytime standby and nighttime monitoring.  The USB endpoint tests include 100 reopens and three clock drift conditions.  On hardware, check USB recording and compare queue, worker and total decision times while uploads and radio traffic are active.

## Journal safety

A known damaged index predates GUARD8U.  A consistency check on a disposable copy did not fix it.  The application preserves such a volume and continues its RAM and Wi-Fi fallback.  A new small write cannot repair a broken index.

The regression tests inject short writes, readback corruption, space pressure, interrupted rotation and audio pressure.  A separate SPIFFS simulation used the original geometry and synthetic settings.  It rotated 128 segments per case with 32 and 64 KiB logical batches split into 8 KiB calls.  Neither simulation covers physical interruptions or real flash timing.

Recovery is a separate maintenance operation for the affected unit.  Confirm automatic standby, UTC, empty audio and alert queues, and receiver acknowledgement.  Keep stable power.  Make and verify a fresh full backup.  Retain the old journal in that private backup.  Validate the partition map and identify the specific index conflict.  Verify every protected file, name, size, content and metadata both before and after reconstructing an isolated volume in memory.  Stop on unexplained data.  Never load a different unit's settings or an old image over newer enrolment.

If the operator separately authorises recovery, verify the exact volume and the rest of flash against the backup after writing.  Confirm identity, preferences, alert station, USB, UTC and a new verified journal append after restart.  Do not report a repaired journal from application readback alone.
