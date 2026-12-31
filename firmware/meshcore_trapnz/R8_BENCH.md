# R1 r8 bench candidate

**31 December 2026.**  This build is for supervised development.  The previous r8 build has passed a supervised legacy delivery check.  Do not install r8 on an unattended repeater.  Keep the antenna fitted, keep the administrator companion independent and preserve a private recovery backup.  The candidate changes no recorder, WAV intake, BatDaily import, pump, Trap.NZ account or live NAS service on its own.

**Identify the build before any change.**  All three candidates report `D5-01-r8`.  The initial build `9d3fffef` failed interruption tests.  The `e49af86` build (`init=2`) can accept an older or unrelated queue file during recovery.  Keep it in legacy mode.  This revision reports `init=3` in `rx line`.  Verify the source commit and application checksum separately.  Start only with a verified legacy installation that has never begun shared storage activation.  If a previous build reports pending, active or fault, preserve the complete flash and investigate the original format offline.  There is no automatic upgrade or downgrade of a shared store.

## What changes

- The r8 overlay uses upstream MeshCore repeater v1.19.0 and its normal private message verification.  It adds full-key sensor candidates separately from the standard admin ACL.  The first byte only narrows a search.  Extra candidates have no login, command or route administration privileges.  Existing admin commands, receiver proof and protected OTA remain available.
- [Shared storage](LINE_STORE_R8.md) has a bench geometry of 256 registrations, 8,192 events, at most 2,048 pending per station and the last 512 slots protected for Sprung and acoustic detections.  These are build parameters in R8Types.h.  The 235,270-byte file (235,238 bytes plus two progress tags) is shared with neither OTA slot.  Changing the layout requires an intentional migration.  Wider desktop simulations do not qualify the D5.
- Register each physical sender and deployment once.  The role, full key and unique ID are linked.  An acoustic station can send BA1 or a status-free TN1 heartbeat.  A trap can send TN1 Set, Sprung, Vibration and Heartbeat.  Bait levels stay disabled.  TankMeter nRF 0.2 uses a separate TM1 latest-value cache and boot sequence.  No additional sensor permissions are required for keys outside the MeshCore ACL.
- The radio accepts eligible messages through the normal private text path.  A direct route arriving with an empty path can return `R8 STORED <id> <sequence>` privately for an accepted durable record or an exact, provable retry.  This means the local store completed its readback.  It is separate from a NAS commit.  Do not rely on that receipt to delete the only source copy until real power-cut recovery has passed.  Receipts are not flooded.  A packet arriving with an empty direct path cannot establish the number of previous hops.  Keep the tank sender on its direct profile.  TM1, unsupported, uncertain, conflicting and unproven old records receive no storage receipt.
- All three direct path hash widths are supported.  Use the normal plain-text transport with attempt flags zero and a fresh transport timestamp on retry.  A storage receipt travels one hop.  A forwarded request may not get a receipt back.
- Retain identical source data across retries.  BA1 and TN1 share a persistent sequence beginning at 1.  No wrap or silent reset.  Gaps up to 512 ahead of the contiguous prefix are supported.  A larger gap needs missing IDs first.  A clock correction can mark an observation historical.  It cannot roll current state backwards.  Never use a radio receipt to clear audio.
- Wi-Fi sessions carry at most eight requests with a 12-second limit on starting more work.  Individual HTTPS requests have separate timeouts.  Reuse Wi-Fi and verify TLS each time.  Retry network failures with shared 30-second to 15-minute backoff.  A permanent rejection of an alarm (400, 403, 409, 422) holds that station for review, including after restart.  Other stations keep moving.
- [Tank history](TANK_HISTORY.md) and [acoustic delivery](MQTT_DELIVERY.md) run on the receiver.  No NAS installation is implied.  Enable only after testing on isolated storage.  Retain discovery, never live state.  The NAS stores every tank sample it accepts.  During an outage R1 can replace or expire readings, leaving gaps.  Probe faults and unavailability are distinct from zero water.

## Cold boot clock check

On r7, a quiet gateway can keep the March fallback until a network job or explicit sync.  Revised r8 arms one time-only job when the configured gateway starts with an implausible ESP32 clock (before December 2026 or from January 2038).  When idle after 30 seconds, allow 12 seconds for association and 9 for SNTP.  Wi-Fi then goes off.  A prior upload or receiver check uses the same time setup and consumes the attempt.  There is no new periodic wake-up.  It does not detect modest drift.  A separate hardware RTC needs independent validation.

Test on a controlled bench with no senders and health disabled.  After a true cold start, leave it alone for about a minute, then read `clock` before `rx check` or `clock sync`.  Compare with current UTC.  A time-only job leaves `check=0` as it makes no HTTP request.  Repeat with Wi-Fi absent and then with NTP blocked.  Verify no repeated connection attempts while idle, recover the network and test an ordinary delivery.  Measure the energy cost on the D5.

## Steps for a disposable bench installation

1. Verify the configured Heltec V3, backup, working admin, clock, empty queues, trial and fresh receiver proof using the r7 procedure.  Stop senders during conversion.  Use a separate device or an approved recovery plan.  Keep the original r7 application and a full matching backup.  Never downgrade a live shared store to older replay counters.
2. Build from a clean pinned upstream checkout with `python prepare_field.py /path/to/MeshCore --r8 --check`, then without `--check`.  Build `site_heltec_v3` with PlatformIO.  The ordinary overlay without `--r8` still targets r7.  The r8 artifact is application-only.  Verify its source and SHA-256 before any separately authorised installation.
3. Before enabling the new store the candidate runs the legacy four-lane profile.  Verify `rx status`, `rx trial`, `rx resources`, clock, normal repeating and the receiver proof.  A transition requires an empty legacy queue and no permanent legacy stations.  Do not guess roles.  It accepts a drained r7 acoustic trial, including the high sequence, seen mask and paused state.  More complex legacy sites need a separate importer.  Keep the trial sender at permission `01`.  An administrator (`03`) cannot act as its own trial sensor.  Use a separate companion for administration.
4. Only on a supervised recovery test unit with `line=legacy` and `init=3`, the local USB command `site line init` creates a new file, verifies it, imports the trial and commits the switch.  It will not overwrite an existing store.  Before writing, it checks the source, access rights, flash headroom and NVS capacity.  It prepares a private draft, verifies complete replay history and seals the draft before renaming.  Only the final committed NVS marker enables traffic.  Never format the shared filesystem or delete identity files to get past a failed check.  Record duration, reboot, compare all bindings and run a real event through a test receiver.
5. Use `rx line` for state and counts.  `rx line show 0` reads the first station.  Check the role, queue, high sequence, contiguous prefix and hold flag.  Use the same commands on USB with `site` in place of `rx`.  In shared mode, these replace trial edits and the old USB provisioning flow.  Test `rx check` separately.  Success proves the listener, not delivery.
6. An authenticated non-shared admin can use `rx line add bat <deployment-id> <64-hex-public-key>`, with `trap` or `tank` for the other roles.  Configure matching receiver permissions first.  Confirm readback before allowing transmissions.  `rx line pause 0 <deployment-id>` pauses new intake while accepted alarms drain.  `resume` reverses it.  For replacement, pause the old station and enrol a new key and ID.  Old entries retain their replay history and consume a registration.  There is no destructive slot reuse.  Investigate held records at both ends before `rx line retry 0 <deployment-id>`.  No skip or delete command is provided.
7. Use the existing authenticated endpoint change flow for receiver IP and CA.  Do not paste passwords over radio.  Wi-Fi credential rotation in shared mode still needs further work.  Standard OTA start is refused with pending work or a storage fault.  Verify a phone update, idle timeout and recovery procedure on the bench.

## Interrupted activation

Keep all senders stopped and preserve a full flash backup.  After a failed creation, restart under supervision and inspect `site line` over USB.  Never run recovery blindly.

- `legacy` with `init=3` means no migration is published.  Check the trial, identity, queue, space and permissions again before starting.
- `pending` freezes delivery, sensor intake, configuration and OTA.  On the same bench with the same source, use USB `site line retry-init` once.  Only an unpublished building draft can be discarded.  A sealed draft or already renamed file must pass full validation.  Confirm active state, the imported station and another restart.  Remote retry is refused.
- `active` is already published.  Verify queues, the trial identity, replay position and any holds.  Never reinitialise.
- `fault`, missing state, a changed source or a failed retry requires investigation using a private offline copy.  Do not force OTA or format storage.  Filesystem faults and damaged NVS may need wired recovery.

## Recovery checks with one gateway

Keep the only working gateway in legacy mode during software tests.  Use the host harness with synthetic identities and a separate receiver database.  Interrupt initialisation, retry, enqueue and drain.  Try a stale queue, unrelated empty file, stale NVS copy, changed pending transaction and lost trial.  Verify failure without accepting events or starting OTA.  Then restore matched components and verify a replay, including the original timestamp, after a lost receiver response.

A spare sender can stay paired throughout.  It cannot validate another board's flash behaviour or partition layout.  Before any physical interruption test, arrange a supervised maintenance window, a verified matching full backup, a tested wired recovery procedure and an isolated destination.  Keep the only copy of every real event off the test unit.  Restore the complete matching set together.  The checks cannot identify an older but internally consistent snapshot of the entire device.  Reconcile with receiver history before accepting traffic after a restore.

## Optional NAS supervision

Use a separate test copy of the latest receiver.  Keep the private broker on loopback.  Add the following keys to the existing JSON, using dedicated test IDs.  Use separate restricted publisher accounts for each workflow.

```json
{
  "trap_sensors": ["trap-test"],
  "gateway": {
    "id": "r1-test",
    "mqtt": {"host": "127.0.0.1", "username": "gateway-test", "password_file": "gateway-test.txt"}
  }
}
```

A mixed configuration defaults to no trap permissions.  The optional gateway publisher needs write access to `homeassistant/sensor/meshcore_gateway_r1-test/config` and `meshcore/gateway/r1-test/state`.  Its state is contact and attributes include queue usage, blocked stations, power and errors.  The watchdog on the NAS checks every minute, independent of bat activity.  It uses the last fresh announced interval, persists through restarts, reports missing after two intervals plus 15 minutes, and escalates after six intervals or six hours, whichever is longer.  A stale or repeated check-in cannot clear an outage.  A fresh contact does not imply backlog clearance.  Configure phone notifications on changes in Home Assistant separately.

After receiver checks use `rx line health r1-test 3600 0 0 -` to enable hourly contact without battery thresholds.  `rx line health` reads back.  Fields are ID, seconds (300 to 86400), low mV, critical mV and optional local NTP IPv4 address or dash.  Use a dash for ID and both thresholds zero to disable contact.  Check the installed battery readings against a meter before setting nonzero thresholds.  Three consecutive minute samples and 100 mV recovery hysteresis apply.  Normal alarms are immediate and ordinary work can wait 30 seconds.  Low charge allows five-minute batches with earlier gauge service.  Critical charge prioritises health then conserves Wi-Fi with 15-minute batches.  Tank readings can expire.  Clock verification remains required.  Check LAN-only time recovery without internet.

## Release checks outstanding

Host tests exercise the exact 256-station pool, deadlines, synthetic mixed workloads, HTTPS, MQTT and storage faults.  They cannot establish power-cut atomicity of SPIFFS, real NVS behaviour, reception during writes or authenticated throughput on a D5.  Test a loaded system, an isolated receiver outage, lost replies, partial writes, reboot with a backlog, queue drain, one disabled station, independent alert and recovery, and community forwarding with a third endpoint.  Measure heap, largest block, radio gaps, write times, whole-unit power, overnight reserve and unaided solar restart.  Do not replay synthetic loads on a public mesh.  Controller deployment and forest range testing follow hardware review.  Live recorder sending, relay custody, compressed health storage and provider submission remain separate work.
