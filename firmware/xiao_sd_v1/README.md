# V1 SD recorder 1.0.16

2 January 2027 NZDT.  This maintenance update retains the [1.0.15](https://github.com/TheReverendCard/NZRTAudioBatMonitor/tree/71282c07869ad5d292a017ee8c98e0ed7a7314e1/firmware/xiao_sd_v1) recording, recognition, hybrid delivery and battery-free USB power behaviour.  Keep that revision for rollback.

## Daytime operation with the card out

* After two failed mount attempts 100 ms apart, V1 ends the daytime pass, releases any retained dawn Wi-Fi connection and schedules **no wake solely for delivery**.  It leaves files, receipts and the weekly audit untouched.  It does not count a failed mount as a Wi-Fi failure or a completed upload.  A first failed mount followed by a successful mount continues normally.
* `DAY_DELIVERY_MOUNT_FAILED bench=0 wait_card=1 retry_wake=0` is stored locally.  USB status shows `DAY_DELIVERY ... next_epoch=0 ... wait_card=1`.  The board cannot distinguish an absent card from one it cannot mount.  The flag is deliberately in ordinary RAM.  It prevents repeated probes while the board remains awake.  There is no hot-insertion interrupt.
* The next independent power-up or timer wake can check again inside the daytime delivery window.  The normal clock, six-hour sleep limit, pre-night guard and sunrise schedule remain.  The next sunrise also clears the wait.  A bench-only `u` request never changes the automatic retry state.  Without a configured receiver, automatic delivery also stays off.
* Once a card mounts, an incomplete productive pass retries after two minutes.  Passes with no network progress still use 2, 5, 10, 15 and 30 minutes.  Existing field write faults, nighttime Wi-Fi fallback and the persistent SD safety latch have separate handling.
* Four flashes per two seconds indicate Wi-Fi clock synchronisation.  A cold boot without valid time can flash rapidly for 30 seconds after a failed sync before trying again.  That is independent of storage retries.  Three quick flashes precede deep sleep.  Close the serial monitor to allow sleep.
* After flashing with the card out, disconnect power before reinstalling the field card.  Reconnect power and let the recorder check it.  Do this before night recording.  A successful USB status check by itself is not a card or upload test.

The host simulation runs the actual scheduler and transfer functions against a mock card and radio.  It exercises double mount failure during a retained dawn association, repeated idle loops, rechecking after a separate wake, a transient failed mount, a failed bench test, the evening cutoff and mounted network retries.

## Retained listening behaviour

* Keep the existing detector, pre-trigger buffer, tail, 10-second cap, scheduled samples and SD verification.  After both SD checks and metadata publication, swap a completed trigger buffer into one worker on core 0.  The recorder on core 1 can resume listening while the worker scores and transmits.  SD writes still interrupt capture.  A busy worker leaves new events for the daylight scan.
* [PulseMix mix53](EVENT_PRIORITY.md) scores the first second of accepted triggers.  The default `PRIORITISE_PULSEMIX=false` records scores without acting on them.  Low scores never suppress recording, transmission or archival.  A busy worker or unavailable memory can leave some events unscored.  A missing score is unknown.  No new live alert is enabled.
* A fresh configuration uses near-event delivery.  Join using signal-ranked scanning for up to 12 seconds and use the same revision, payload, ACK parser and receiver filename as daylight delivery.  Limit the event POST to 20 seconds.  The recorder checks the file size and metadata before writing the ordinary receipt during a microphone-off interval.  A reset before this can repeat a transfer.  Independent activity records, scheduled clips and unfinished WAVs go through the daylight scan.
* Three consecutive failed event transfers start a two-minute pause.  Further failures increase that to 5, 10, 15 and 30 minutes.  This sets when the next trigger can try, without waking solely to retry overnight.  Success clears the streak.  Morning mode and cooldown allow scoring with the radio off.  Audio read failure during a queued or active job holds the worker until restart.  A completed result awaiting collection does not trigger that hold.
* Only the main task owns the SD card.  The emergency path requests worker cancellation before using the radio.  Session closure drains the worker before journal upload and sleep.  ESP32 scheduling, memory headroom, driver latency, energy and actual listening gaps need field measurements.
* The optional [receiver timing route](remote/README.md) reuses the V3 protocol.  Poll at eligible syncs, at daylight close with enough time, and at night on actual event connections at most once per 15 minutes.  A missing route preserves the stored choice.  Remote switching requires the receiver patch and one restart.  WAV delivery works with the existing receiver.

## What to verify

On USB use `s`.  Look for `V1_HYBRID mode=near-event slot=1`, `shadow_ready=1`, `priority_enabled=0` and `capture_hold=0`.  Without the spare buffer the recorder retains SD and daylight delivery.  Check `V1_EVENT` in the session log and `V1_HYBRID` in the journal for scores, eligible transfers, receipts, busy deferrals, failures and capture holds.  A missing receipt should be retried.  Compare counts with the receiver and inspect recording coverage separately.

## Why this changed

The night starting 1 January produced a large morning queue.  By 09:08 only 43 WAVs had arrived, all in the sixth 128-clip folder.  A later transfer in the same folder improved from about 38 to 291 kB/s between receipts.  The restart, change of power and move to another Wi-Fi location coincided.  The old firmware did not report which access point it used.  A slow morning transfer cannot establish an acoustic miss.  These times measure end-to-end delivery, including both storage systems.

## Daytime delivery retained from 1.0.14

* The installed Arduino core defaults to the first eligible Wi-Fi match.  Use all-channel scanning ordered by signal for dawn time sync and new delivery associations.  Reuse the dawn connection while eligible for delivery.  Allow up to 20 seconds to join.  Disable modem sleep during bulk transfers, restore the previous setting afterwards and power the radio down before sleep or listening.  Faster delivery and energy savings still need measurement in the field.
* A daytime request uses one monotonic budget for connection, body and receipt, capped by the solar cutoff.  Each clip gets 15 seconds plus one millisecond per 20 bytes, up to 210 seconds.  A full 3.84 MB clip gets 207 seconds.  Journals and activity each get 12 seconds.  Connection setup gets at most three seconds, a stalled write 12 seconds and the ACK phase 10 seconds.  OS cleanup and SD calls are outside the request deadline.  Keep the 45-second drain and five-minute pre-night guard.
* Use the existing local HTTP receiver with its configured numeric IPv4 address, port and exact length-delimited reply.  The daytime path never follows redirects.  It uses the Arduino WiFiClient connect routine and adapts GUARD6's nonblocking send pattern to include the ACK read.  See [licence](GUARD6-LICENSE.txt).  A timeout or mismatched receipt leaves the file eligible for retry.  A server conflict cannot authorise a local receipt.
* After a failed join, disconnection or three consecutive transport or transient service errors, scan and join again once if more than 25 seconds remain.  Restart from durable receipts.  The next interruption returns to the daylight schedule.  Successful progress on an incomplete pass resets the delay to two minutes.  Consecutive no-progress delays are 2, 5, 10, 15 and 30 minutes, capped at 30.  These delays begin when each pass ends.  A complete pass defers work until next dawn.  More frequent attempts during long outages can increase daytime battery use.  Do not reset the recorder to force a retry.
* WAVs are retained on the card.  Keep the original dual verification, 192 kHz mono PCM16 capture, 96 kHz detector, 128-clip rotation, newest-folder event priority, later scheduled clips and independent activity receipts.  An interrupted delivery may have reached the receiver before V1 received its ACK.  Let the installed version finish outstanding work before updating because the existing receiver also checks the uploader revision in the JSON sidecar.

## Reading the journal

The first successfully posted journal contains the previous boot, time and transfer records still in the 32-entry ring.  A progress checkpoint follows every 64 accepted WAVs or five minutes, whichever comes first, between scan operations.  During disconnection, records survive in NVS for the next working connection.  The journal is diagnostic.  It cannot acknowledge a WAV.

| Record | Meaning |
|---|---|
| DAY_LINK | Association time in ms, reuse flag, connection state, disconnect reason, RSSI in dBm and channel.  A zero RSSI while disconnected is unavailable. |
| DAY_START, DAY_PROGRESS, DAY_REJOIN | Local AP tag, signal, channel, power save mode, WAV ACKs and effective payload bytes per second since the start of the pass.  Tags are short identifiers for comparisons and may collide. |
| DAY_REJOIN_PENDING | Stop reason and last failed transfer before the immediate reconnect. |
| DAY_RESULT | Last network error, bytes submitted in the failed request, elapsed time and effective rate.  A subsequent successful retry can leave a nonzero historical error. |
| DAY_DELIVERY_DONE | Completion, durable WAV count and any work still pending.  Use this together with the receiver files. |

Negative transport codes indicate budget exhausted (-10), no progress (-11), connect (-12), send (-13), read (-14), invalid reply (-15), endpoint (-16), or disconnected (-17).  Positive failures are HTTP status codes.  A dropped link can postpone posting the final journal.  The existing serial command `l` displays the retained journal when the device is idle.

## Validation and installation

1. On the host run `python -B test_delivery_source.py` and `python -B test_day.py`.  The second command includes transport, reconnect, hybrid scheduling, PulseMix and offline timing tests.  Use a Visual Studio x64 developer shell on Windows, or g++ on Linux.  Tests run on synthetic data.  The 761-clip case uses a simulated mix of event and periodic clips with 43 existing receipts.
2. Compile the portable sketch on Arduino ESP32 4.0.0 with `esp32:esp32:XIAO_ESP32S3:PSRAM=opi,CDCOnBoot=default`.  A portable build only checks compatibility.  Only configure a private local copy using Configure_V1_Local.py.  Confirm site, timezone, receiver and device identity.  Never publish credentials, device identifiers or configured binaries.  Keep erase-all disabled.
3. Finish and verify active transfers first.  Preserve the field card and receipts.  Use a spare FAT32 card for disruptive checks.  Run `s` to check status and `b` then `u` twice in daylight.  Verify all bench clips are marked as tests, the second pass sends no confirmed WAV, and the activity path stays separate.  Keep the original card out of the flash operation.
4. Test one failure at a time.  Keep recorder position and power fixed while comparing AP tag, signal and transfer rate.  At the same position compare USB and field power.  On an isolated receiver interrupt a large upload, drop an ACK and disconnect a second time.  Verify one immediate reconnect, timed retries, no duplicate recordings, correct delayed receipts, return to sleep and the evening guard.  Observe deep sleep without a serial monitor.  Keep original session logs and compare actual coverage, time and battery drain.

## Baseline

The [deployed 1.0.12 source and background](https://github.com/TheReverendCard/NZRTAudioBatMonitor/tree/60d46ca6660960642ab4933a5e7073aebdf8cc80/firmware/xiao_sd_v1) document the original recovery and the folder rotation policy.
