# V1 recorder 1.0.19

2 January 2027 NZDT.  **Bench candidate** on the experimental branch.  Preserve the 1.0.18 installation and original field card.  Firmware installation, USB streaming, SD recording, delivery and overnight qualification each need independent evidence.

## Waiting for the SD writer

The 1.0.18 Windows mic and post-sync status tests passed.  Its 90-second bench run stopped before delivery with 3.882342 seconds of conservative gap accounting despite zero audio read errors.  The old loop could stop the microphone when a short event reached its preferred end and the previous save had yet to finish.  Bench recordings skip live event uploads and scoring.

1.0.19 keeps listening past a three-second tail while the writer is occupied and the active buffer has room.  A quiet wait is trimmed back to the original endpoint.  A new trigger during that wait retains the intervening samples and starts a fresh tail in the same event.  This can merge closely spaced detections, so file and downstream score counts may differ.  No additional full audio buffer is allocated.  The detector, default upload policy, SD verification, 10-second file cap and zero-gap bench requirement remain unchanged.

The session log and bench summary count these waits (`wait_count`), samples accepted during them (`wait_samples` at 96 kHz), triggers during a wait (`retriggers`) and full-buffer pressure stops (`cap_pauses`).  A wait does not imply lost audio.  Inspect `GAP_BEGIN` and `GAP_END` for actual pauses.  Very slow cards or prolonged stalls can still exhaust both buffers.  No zero-gap guarantee is implied.  Bench folders left over from a previous test can transfer during the first manual upload.

## USB and daytime checks

On 1.0.17 two cold starts each took 296 seconds to audit 1,870 receipts in 26 folders with zero uploads.  Both Windows input tests stalled while the foreground audit held the loop.  Opening the same endpoint immediately after reset delivered frames at 192 kHz exclusive and 48 kHz shared.  The host-side count verifies timing only.  Phone behaviour and the ultrasonic signal still require checking.

* A configured USB data host keeps V1 awake even with the management port closed.  A simple USB power supply still allows autonomous sleep.  An idle host can run the automatic audit after a 30-second startup window.  Serial input and release of a dedicated mic stream renew that window.
* During automatic checks, incoming serial data or an open mic requests a pause.  Association, socket I/O, directory traversal, receipt reconciliation and PCM reads check for it.  The current driver operation must return before the main loop can service USB.  V1 releases SD and Wi-Fi, logs `stop=usb_requested` when interrupted, retains confirmed receipts and leaves the retry and weekly audit state intact.  A later pass scans again.  Prolonged USB activity can defer completion.  Close mic apps and the serial console for unattended delivery.
* The explicit bench commands run to completion.  Close audio clients before starting.  The installer now expects a complete post-sync status with `Clock_known=1`.  An NTP message alone leaves status unverified.
* After flashing, test the mic with the card fitted both immediately after boot and after the audit starts.  Check for a moving frame counter and non-flat input.  Close the input before the daylight recording and repeat-upload tests.  Check the phone independently.  Use the power-only supply for the field run.

## Recording

V1 keeps the existing 96 kHz detector, 512-sample windows, 20 kHz high-pass, twice-background RMS with a floor of 4, and 192 kHz mono PCM16 recordings.  It keeps the half-second pre-trigger, three-second tail, ten-second files, start sample and half-hourly samples.  Recording is independent of transfer and notification scores.  A sustained candidate can continue across ten-second boundaries.  The new file starts with the unconsumed samples from the boundary block, including when an event extends beyond a scheduled file.  There is no repeated pre-trigger on a continuation.

After calibration, core 1 hands off a completed clip and an immutable snapshot of its timing and detector statistics.  Core 0 saves the first buffer, verifies it before and after remount, publishes metadata, scores it and handles eligible transfers.  Core 1 can acquire the next clip into the other buffer.  The two full buffers require 7.68 MB together.  No third full clip is allocated.  The startup recording and manual capture test retain the synchronous path.

An approaching second completion requests cancellation of an outstanding transfer.  If the second buffer reaches capacity before the writer is free, V1 pauses, preserves the completed audio and logs a writer_pressure gap.  Missing worker memory uses the older synchronous path.  An audio read failure preserves a partial file as invalid and suspends background night transfers for the boot.  Real SD and USB interference, timing, temperature and power still need measurement.

## Transfer and recognition

| Choice | Effect on verified night events |
| --- | --- |
| near-event, default on a fresh device | Try each event promptly.  Prioritise likely bats and unknown scores during contention.  Promote older work after five minutes and retry during quiet intervals. |
| strict-night | Defer known below-cutoff events to the daylight scan.  Keep unknown scores eligible. |
| morning | Keep events for daylight.  Record the scores locally. |

* A previous stored morning selection is respected.  The [PulseMix](EVENT_PRIORITY.md) cutoff starts at 38.009174833370665.  A trial of 42 uses 42000 in the settings.  Scheduled files and unfinished work remain on SD.  A maximum of 32 references can wait in RAM.  Overflow, a restart, an unverifiable file or lack of a durable ACK leaves the WAV for the daylight scan.  The RAM count covers this session only.
* Use a 12-second association limit.  The night POST budget ranges from 20 to 50 seconds depending on size, including 48.4 seconds at 3.84 MB.  The transport also checks write progress, cancellation and the ACK deadline.  A failure delays that item for 15 seconds.  Three consecutive failures start the shared backoff ladder.  A queued retry rechecks the sidecar, file length, format and audio hash.  The connection can be reused while work is pending.
* The [receiver watcher](../../tools/receiver-shadow/README.md) can evaluate all eligible arrivals with the adjusted V3 whole-clip model independently of PulseMix.  Local Windows alerts default off.  An enabled receiver policy and a watcher explicitly armed for one device are both required.  The initial threshold is 2000 with a 120-second freshness window.  Only a valid, explicitly live, first-attempt night event can qualify.  Tests, scheduled audio, replay, stale items and unknown clocks cannot notify.  No MeshCore alerts originate from this V1.
* Use the [receiver upgrade](remote/V1_POLICY.md) to set these options on the LAN and retain the original live flag across retries.  It requires two receiver modules and a restart.  The device polls on existing connections and reports the applied revision on a subsequent check-in.  There are no extra configuration wakes.  Without the adapter existing WAV delivery and local policy remain available.  Complete any older outstanding transfers before a firmware change or use the upgraded receiver to handle cross-version retries.

## Hardware profiles and USB

Select RECORDER_PROFILE in [RecorderProfile.h](xiao_bat_overnight/RecorderProfile.h).  The four targets use V1 PDM pins D2 and D3 on the same ESP32-S3.  V1 uses SD and configured Wi-Fi.  LocalSD disables network use.  Network skips the SD mount and uses the RAM backup route.  Microphone waits for a USB audio host.  These are initial capability profiles for this board.  V2 and V3 still have separate acquisition and recognition implementations.  Wi-Fi and SD libraries remain build dependencies.  There is no radio on V1 for LoRa.  Bluetooth provisioning and Wi-Fi OTA await separate integration and validation.

Ordinary USB power continues to run the autonomous monitor without a battery.  A host opening USB audio selects 192 kHz microphone service.  During active monitoring it receives copies from the recorder.  A dedicated stream opened while idle holds the scheduler until the host releases it.  USB enumeration, real host sample rates and long recordings need hardware tests.  See [USB operation](USB.md).

Use the CDC console at 115200.  Single letters work while idle.  End extended commands with Enter.

| Command | Purpose |
| --- | --- |
| `s`, `l`, `w` | Status, NVS journal, send journal.  A dedicated microphone stream only supports a short USB status response to `s`. |
| `!utc <13-digit Unix milliseconds>` | Supply UTC from a trusted phone or computer.  Never add the local offset. |
| `!policy P1,1,near-event,38009,0,2000,120` | Example for a new device.  Use a revision higher than the applied value.  The local alert watcher reads the receiver policy independently. |
| `!export` | When idle with microphone closed, expose the entire card read-only for one exclusive USB session.  Eject to return or wait up to five minutes. |
| `t`, `c`, `b`, `u` | Storage test, synchronous startup sample, 90-second background capture test and bench upload.  Use a spare card. |
| `R` | Manual SD latch recovery after inspection.  It does not verify the card. |

Without trusted time V1 uses separate offline folders and boot-relative timing with UTC marked unknown.  It returns to clock acquisition at 15-minute boundaries and accepts an extended serial command at a recording boundary.  Offline WAVs require manual recovery and time alignment.  They are excluded from the automatic dated scan.  The network-only emergency route never withholds the sole copy based on score.  Unconfirmed audio is counted and NO_AUDIO metadata goes into the bounded NVS journal when available.  That journal cannot restore a WAV.

After a night storage failure the writer can test a card again, at most once every five minutes during monitoring.  It uses an exclusive scratch file, sync, close, remount and readback before clearing the latch and creating a new session folder.  Existing recordings are never used for this probe.  A failed check can leave a small probe file.  Refit hardware with the power disconnected.

## Health and operation

The status wake field is 0 for a fresh or unverified boot, 1 for pre-night preparation, 2 for clock maintenance, 3 for delivery and 4 for the six-hour bound.  NIGHT_QUEUE reports queued bytes, oldest age, spill/defer count, retries, timeouts, preemption, radio time and effective payload B/s.  Its counters accumulate during the boot.  Read it with LISTEN_COVERAGE, GAP_BEGIN, FILE, V1_EVENT and SESSION_END.  A verified SD file, a receiver acknowledgement and a local receipt are different outcomes.

## Daytime operation with the card out

* After two failed mount attempts 100 ms apart, V1 ends the daytime pass, releases any retained dawn Wi-Fi connection and schedules **no wake solely for delivery**.  It leaves files, receipts and the weekly audit untouched.  It does not count a failed mount as a Wi-Fi failure or a completed upload.  A first failed mount followed by a successful mount continues normally.
* `DAY_DELIVERY_MOUNT_FAILED bench=0 wait_card=1 retry_wake=0` is stored locally.  USB status shows `DAY_DELIVERY ... next_epoch=0 ... wait_card=1`.  The board cannot distinguish an absent card from one it cannot mount.  The flag is deliberately in ordinary RAM.  It prevents repeated probes while the board remains awake.  There is no hot-insertion interrupt.
* The next independent power-up or timer wake can check again inside the daytime delivery window.  The normal clock, six-hour sleep limit, pre-night guard and sunrise schedule remain.  The next sunrise also clears the wait.  A bench-only `u` request never changes the automatic retry state.  Without a configured receiver, automatic delivery also stays off.
* Once a card mounts, an incomplete productive pass retries after two minutes.  Passes with no network progress still use 2, 5, 10, 15 and 30 minutes.  Field fault logging and the emergency Wi-Fi fallback have separate handling.
* Four flashes per two seconds indicate Wi-Fi clock synchronisation.  A cold boot without valid time can flash rapidly for 30 seconds after a failed sync before trying again.  That is independent of storage retries.  Three quick flashes precede deep sleep.  Close the serial monitor to allow sleep.
* After flashing with the card out, disconnect power before reinstalling the field card.  Reconnect power and let the recorder check it.  Do this before night recording.  A successful USB status check by itself is not a card or upload test.

The host simulation runs the actual scheduler and transfer functions against a mock card and radio.  It exercises double mount failure during a retained dawn association, repeated idle loops, rechecking after a separate wake, a transient failed mount, a failed bench test, the evening cutoff and mounted network retries.

## Daytime delivery retained from 1.0.14

* The installed Arduino core defaults to the first eligible Wi-Fi match.  Use all-channel scanning ordered by signal for dawn time sync and new delivery associations.  Reuse the dawn connection while eligible for delivery.  Allow up to 20 seconds to join.  Disable modem sleep during bulk transfers, restore the previous setting afterwards and release the daylight association before sleep or listening.  Faster delivery and energy savings still need measurement in the field.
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

## Build and qualification

1. Run Test-Host.cmd in the Windows toolchain or run `python3 -B test_delivery_source.py` and `python3 -B test_day.py` on Linux.  The tests run the production capture loop, writer, settings parser, delivery and USB glue with synthetic boundaries.  Run the external receiver checks in the linked guides for handler and model coverage.
2. Compile the portable source with Arduino ESP32 4.0.0, XIAO ESP32-S3, OPI PSRAM, default 8 MB layout, 240 MHz, TinyUSB and CDC, MSC and DFU disabled on boot.  Build-V1.cmd specifies the FQBN.  Use Configure_V1_Local.py only on a private V1 copy.  Keep site, credentials, device IDs and configured binaries private.  Confirm the correct board and keep erase-all disabled.
3. Preserve the field card.  Flash during daylight with the card out.  Check `s` for the new version, correct clock, buffers, profile, USB readiness, writer, policy, and fault flags.  The USB port can change.  Power down before fitting a spare FAT32 card.
4. Test `t`, `b`, then `u` twice.  Verify bench-only receipts, no repeated confirmed WAVs, no unreported recording gaps and correct audio across a long event.  The bench pass requires a worker, a verified periodic sample, zero capture errors and zero pauses.  Check the microphone and read-only export separately.  Test no network, missing or damaged media, an interrupted upload, lost ACK, morning recovery and deep sleep without holding serial open.
5. Compare actual listening coverage, gaps, battery use and backlog with 1.0.16 before field adoption.  The [project note](../../docs/2027-01-02-shared-recorder.md) records the underlying decisions and replay limitations.
