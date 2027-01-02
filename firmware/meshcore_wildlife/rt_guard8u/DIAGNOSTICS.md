# V2 delivery and storage investigation

**2 January 2027**  These are offline findings and proposed changes.  No diagnostic below modifies the deployed firmware, receiver, station or original backups.  The underlying recordings and images stay private.

## 1. Clock acquisition can outlast the WAV queue

A GUARD7T session logged five complete, upload-approved clips as `disabled_or_expired`.  WAV delivery was enabled.  UTC was unavailable and the first successful clock correction came about 17 minutes into the session.  The evidence points to expiry.  There is no retained audio for determining whether those clips held bat calls.  These were delivery failures and should be counted separately from recogniser decisions.

[WildlifeTime.cpp](overlay/nzrt/WildlifeTime.cpp) schedules the next Wi-Fi time check a day later even after a failed first check.  [WildlifeML.cpp](overlay/nzrt/WildlifeML.cpp) requires valid time for delivery and limits pending audio to five minutes.  An unsynchronised device also keeps field detection active until the daylight schedule can be calculated.  The configured USB build retains this behaviour.

**First fix to trial**  Retry initial time synchronisation after 15, 30, 60 and 120 seconds, then back off to five and fifteen minutes.  Keep the daily refresh after valid time is acquired.  Record distinct expiry and disabled reasons.  Keep original capture timing and never fabricate UTC.

[The clock model](tests/clock_retry.py) assumes up to 24 seconds per attempt.  Starts in that example occur at 5, 44, 98, 182 and 326 seconds after boot.  If service is continuously available from second 60, the example obtains UTC by second 122.  A day-long outage could cause 98 attempts with this schedule.  Bench-test queue-aware backoff, current draw, clock recovery over other transports and radio coexistence before choosing a field schedule.

## 2. An unfinished score can release a WAV

The two-second decision budget includes queue wait.  The worker reports its own execution time.  The delivery loop can hit `release_deadline` with a worker time just under two seconds.  The fallback lets a WAV through without issuing an acoustic alert.  A deadline alone says nothing about the sound.  Concurrent USB use has not been established as its cause.

A review of 29 unique decisions across GUARD7T and GUARD8U found 15 filtered, 11 approved and three deadline fallbacks.  Nine uploads were acknowledged.  The five remaining approvals belong to the clock incident above.  Of the 29 decisions, 28 were on GUARD7T and one on GUARD8U.  These counts are too small to estimate a field timeout rate.

| Offline replay of the three acknowledged fallbacks | PulseMix | V3 peak | Normal selective decision |
| --- | ---: | ---: | --- |
| GUARD8U during phone startup | 35.69 | −701 | Upload only |
| GUARD7T, earlier clip A | 30.44 | −623 | Filter |
| GUARD7T, earlier clip B | 29.01 | −433 | Filter |

The complete scorer agreed with the six available ordinary approvals.  None of the three fallback replays qualified for an alert.  No species labels were inferred from scores.

### Prototype and limits

The desktop prototype uses the full V3 peak to decide when PulseMix can affect selective delivery.  Below −900 it cannot rescue the clip.  At 600 or higher the clip already qualifies.  Between those limits it evaluates 500 ms blocks in order until the running maximum reaches 35 or all four blocks have run.  A second experiment specialises fixed-size FFT operations and compares every V3 frame with the original.  See [test generation](tests/derive.py), [comparison](tests/decision.cpp) and [aggregate counts](tests/aggregate.json).

- 10,637 original two-second WAVs across three archive periods.  No upload or alert decisions differed from **completed** reference scoring.
- 7,977,750 V3 frame positions including warm-up.  Zero differences on the desktop build.
- 19,920 of 42,548 PulseMix blocks skipped (46.8%).  This measures work avoided inside one scorer.  It gives no measurement of whole-device speed, sensitivity or missed bat calls.

Before adopting it, instrument queue wait, worker execution and wall time separately.  Compare worst-case latency, stalls, RAM, USB continuity, Wi-Fi and mesh traffic on the S3.  Preserve the deadline fallback, broad and shadow modes, grouping and capture sensitivity.  Report skipped or lower-bound scores explicitly.

## 3. The on-flash diagnostic journal has a damaged index

The flash file backs up diagnostic records.  WAVs wait in a separate RAM queue.  Both the GUARD6 and GUARD7T snapshots already contained conflicting live index pages before GUARD8U was installed.  On the later snapshot the active file's advertised length extends to a data page that cannot be located reliably.  The initiating cause is unknown.

An offline mount of a RAM copy using the [SPIFFS implementation](https://github.com/pellepl/spiffs/tree/0dbb3f71c5f6fae3747a9d935372773762baf852) reproduced a successful tail seek and a failed one-byte read with `SPIFFS_ERR_INDEX_REF_FREE` (−10015).  [WildlifeJournal.h](overlay/nzrt/WildlifeJournal.h) then stops flash appends for that boot.  RAM logging and acknowledged Wi-Fi export continued.  A reset or full buffer can lose unacknowledged diagnostics.  The evidence does not establish a defective flash chip.

A successful filesystem check on a disposable copy left the fault present.  A rename alone did not restore safe write headroom.  On a clean synthetic volume with the same geometry and stand-in settings, a single 64 KiB write failed during rotation.  Splitting logical batches of 32 or 64 KiB into 8 KiB writes passed 128 rotations of 256 KiB per case with remount and retained-file checks.  These tests exercised the filesystem directly.  They do not demonstrate a repair on the real board or prove what initiated the original damage.

**Recovery plan**  Drain delivery queues and confirm the receiver has fresh logs.  Take and verify a fresh full backup in standby.  Export intact journal records separately, preserve uncertain bytes for investigation and verify every non-journal file, especially mesh identity and settings.  Rehearse reconstruction on a copy and verify remounts and rollback before considering any device write.  If anything is ambiguous, stop.  Do not format the live volume.  Test smaller writes with whole-batch readback, rotation and power-loss checks before deployment.
