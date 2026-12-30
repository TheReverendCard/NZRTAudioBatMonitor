# D5-01-r7 for a configured Heltec V3 repeater

**Optional acoustic notifications.**  Read [the bat activity guide](BAT_ACTIVITY.md) before using BA1.  The ordinary receiver.py instructions below cover TN1 only.  A working r5 deployment can keep its settings and remain on r5 for TN1.  For BA1 on r6 or r7 use the separate BatActivity-tools archive and its extended receiver, which also accepts TN1.  Drain all BA1 queues before any downgrade.  A firmware upgrade alone does not enrol a sensor.

**Experimental upgrade only.**  This r7 build is for an existing configured repeater, including r3, r4, r5 and r6 installations.  Avoid r1 and r2 because the admin password check changed in r3.  Hardware validation is outstanding.  Keep the working repeater and phone companion unchanged until the checks below are possible.  This is a separate target from the v1.18 bench profiles.  The firmware adds a local store-and-forward service to [MeshCore repeater v1.19.0](https://github.com/meshcore-dev/MeshCore/tree/a2921870ce519bc05db29e1a8aa6d717ba19624c).  It leaves the upstream forwarding, radio preferences, identity, ACL and administrator commands in place.  It refuses to format SPIFFS or generate a replacement identity if loading fails.  A missing or stock default admin password requires local attention.  Existing ACL permissions still matter.

**Preferred receiver changes.**  For a configured r5, r6 or r7 gateway use the [local Bluetooth setup page](browser/README.md) with the administrator companion.  Check status first.  Browser testing so far uses simulated Bluetooth.  The manual app procedure below remains available.  Use USB for initial provisioning and permanent bindings.

## R7 bench upgrade from r6

R7 measures resources and lets a spare borrow one unused lane.  It retains the exact r6 site configuration, journal formats, radio identity, ACL, CA, token and OTA access.  It has at most four active senders and 32 pending events each.  [Large-line storage](SCALE.md), [delayed handoffs and adaptive retention](../../docs/meshcore-line-resilience.md) remain future work.  This build does not change normal packet forwarding or the receiver protocol.

1. Before upgrading verify the backup, full key, radio, clock, empty queues, zero I/O faults and idle state.  Record the active receiver and certificate fingerprint privately.  Use the application-only update below.  Never erase or repeat provisioning on a working r6.
2. After reboot verify identity, radio, UTC, admin login and `rx status`.  Send `rx resources`, then `rx check` once.  Wait for active `rx status` with `check=200`.  Compare endpoint, CA, peers and queue.  Repeat `rx resources` and check `rx trial` for `RX trial=none` on first upgrade.
3. Compare heap now (`heap`), minimum since boot (`min`), largest available heap block (`block`), SPIFFS total minus used (`fs`) and uploader stack low-water mark (`stack`) in bytes.  `nvs` counts free partition entries, not bytes.  A negative storage reading indicates unavailable statistics.  `io` counts write errors.  Preserve operating margin.  USB offers `site resources` and `site trial`.

### Optional temporary sender

Use the non-shared administrator account.  The equivalent USB prefix for trial commands is `site` instead of `rx`.  Keep the test on a separate key.  Never use a shortened key, an administrator key or private material.

1. Reserve a unique synthetic receiver ID starting with `bench-` and 7–24 characters total.  BA1 requires the extended receiver and matching `bat_sensors` entry.  Keep test data separate from real recordings and external providers.
2. Send `rx trial on <full-public-key> bench-bat01` using 64 hex characters for the spare.  Check `rx trial` for the correct ID and `high=0` on a new trial.  Check the increased peer count with `rx status`.  This does not change MeshCore permissions.
3. After verifying the spare identity, grant only that key read-only access with `setperm <full-public-key> 1`.  Wait for the ACL to save, reboot and verify via USB `get acl`.  Recheck trial status.  Send a private synthetic BA1 or TN1 observation from the spare with real UTC and a fresh sequence.  Check delivery once, duplicate rejection, Wi-Fi loss and restart.  R7 still has no durable radio receipt to the sender.
4. Stop the sender, drain the queue and reconcile the receiver before `rx trial off bench-bat01`.  This releases the runtime lane and preserves replay history.  Remove only the spare's permission with `setperm <full-public-key> 0` if no longer needed.  Verify after save and restart.  Never downgrade with an active trial or outstanding records.
5. After a lost reply check `rx trial` before retrying.  Resume using the original key and ID with a sequence above the saved high value.  The separate `trial7` record cannot be reassigned after accepting an event.  An unused, paused entry may be corrected.  Permanent provisioning is still append-only.  It blocks during active trials and rejects collisions with the paused identity.  Investigate storage faults before continuing.

## R5 compatibility fix

A field trial reported a working `clock` command and silence for `rx status`.  The r4 handler dropped CLI data frames (type 1), even though the [MeshCore payload specification](https://github.com/meshcore-dev/MeshCore/blob/a2921870ce519bc05db29e1a8aa6d717ba19624c/docs/payloads.md) permits this type for both commands and replies.  R5 accepts it through the same authenticated repeater path as the upstream CLI.  It retains the stock echo, padding, timestamp and retry filters, the administrator and non-shared login requirements, and the optional companion command prefix.  USB settings and key reads remain local.  The r4 receiver proof and storage formats are unchanged.  For r7 USB setup, use provision_r7.py from the matching workflow archive.  The source provision.py remains pinned to r5.  The workflow generates the r7 copy with the version check changed.

After the update, log back into the existing administrator account.  Send `clock`, wait a few seconds, then send `rx status` as a new command.  Before configuration expect `D5-01-r7 USB setup required`.  If no response arrives, use the USB console at 115200 baud with carriage return and send `site version` and `site status`.  Confirm the running build before retrying any upload.  The standard MeshCore version alone cannot distinguish these revisions.

## Before the first update

1. Confirm the board is running the Heltec WiFi LoRa 32 V3 repeater build and that its flash layout and free OTA slot match the build.  Verify a unique admin password and successful phone login.  Record the public key, radio settings, clock, route and forwarding state.  Make a private backup of the device and settings, including identity.  Keep USB recovery and the exact original firmware available.  No automatic rollback is promised.
2. For a Wi-Fi and HTTPS check, use receiver-only setup.  For actual event tests, arrange a separate sender identity with its own key pair for synthetic events.  Keep the working administrator identity intact.  Do not grant a sensor admin rights or change your administrator to read-only.  The phone companion stays on its normal firmware.
3. Use the D5-01-r7-Heltec-V3-OTA archive from a successful workflow.  Check SOURCE.txt against the intended commit and compare SHA256SUMS with the build log.  Use only D5-01-r7-Heltec-V3-OTA.bin for an application update.  Never feed a merged image to OTA.  This is unsuitable for a blank board.
4. On r3, r4, r5 or r6 use the protected hotspot procedure in the bench section below after recording both USB keys privately.  An unconfigured r3 already supports this.  The installed firmware controls the first update.  Follow the [upstream ESP32 OTA guide](https://blog.meshcore.io/2026/04/01/esp-ota-update) in a controlled location.  Treat stock Wi-Fi as potentially open.  Use stable power and verify the device identity before uploading.  Preserve the existing partition table, NVS and SPIFFS.  Do not erase the board.  After reboot, verify the original public key, saved radio settings, forwarding, admin access and clock before provisioning.  Stop if anything changed unexpectedly.

## Prepare the local receiver

Use Python 3.12.  Use the receiver computer’s current private IPv4 address.  A DHCP reservation is helpful but optional.  If its address changes, follow the migration procedure below.  Place its files in a new directory under a private, non-synced parent outside the repository.  Only allow TCP 8771 on a trusted LAN from the gateway.  The gateway needs a compatible 2.4 GHz Wi-Fi network, routing to the receiver and the correct system time for TLS.  Check the MeshCore clock after power loss.  The uploader attempts network time if the clock predates 1 December 2026, including the March 2026 fallback.  If network time is unavailable, sync the clock from the administrator app.

In PowerShell, from the extracted archive, substitute your own receiver address and verified USB port.  Set up the receiver once and leave the server running.

```powershell
python -m pip install cryptography pyserial
$root = Join-Path $env:LOCALAPPDATA 'D5-receiver'
$ip = '192.168.1.20'
python receiver.py setup --dir $root --host $ip
python receiver.py serve --dir $root --host $ip
```

Setup creates a private CA certificate, a three-year server certificate, server key and bearer token.  Keep this directory private and backed up.  No CA signing key is saved.  The gateway receives only the CA and token from these files.  The database is local SQLite.  No provider endpoint or Trap.NZ credential is used.

## Initial configuration over local USB

Use a trusted terminal at 115200 baud, carriage return, with logging and local echo off.  Confirm `site version` returns `SITE OK D5-01-r7`.  Privately record the two independent keys from `site ota-key` (Wi-Fi) and `site upload-key` (web login).  Keep them out of logs.  Close the serial terminal.  The USB tool will prompt privately for SSID and Wi-Fi password.  Alternatively supply `--wifi-file` with a path to an existing private UTF-8 file containing exactly two lines, SSID then password, optionally labelled SSID= and Password=.  Never supply the MeshCore admin password to this tool.

In another PowerShell window in the same directory use the same root and IP values.  This first check authorises zero senders.  If already provisioned with peers on r3, r4, r5 or r6, keep them and run the new receiver software in the existing directory.  The configuration and queue formats have not changed.

```powershell
$root = Join-Path $env:LOCALAPPDATA 'D5-receiver'
$ip = '192.168.1.20'
$port = Read-Host 'Verified gateway COM port'
python provision_r7.py --serial $port --config-dir $root --host $ip --receiver-only
```

After a confirmed save, reboot manually.  Verify `site status` says ready.  In the app, log into the repeater as administrator.  In Remote Administration → Command Line send `rx check`, wait for the reply, then send `rx status` until the test completes.  Expect `D5-01-r7 active`, the intended address, `peers=0 q=0 check=200`.  This tests the configured connection without submitting an event.  Reboot and repeat.  A check result resets on boot.  Before initial setup, `rx status` should return `D5-01-r7 USB setup required`.

When a separate sensor is available, close the serial console and use the same configuration with the sensor binding.  Re-supply all existing bindings in their original order before appending another.

```powershell
$key = Read-Host 'Full 64-hex public key of the separate sensor'
python provision_r7.py --serial $port --config-dir $root --host $ip --peer "$key=trial-01"
```

After confirmed save, reboot manually.  Expect `site status` to show ready.  As an administrator use `setperm <full-sensor-public-key> 1` in MeshCore for that same key.  Wait for the ACL to save, then verify with USB `get acl` after a reboot.  Only explicitly bound read-only peers can submit private plain-text TN1 or BA1 messages.  Group posts, shared logins, admin commands and unmapped identities are excluded.  The USB tool can rotate Wi-Fi and token or append bindings.  Keep the existing order, key and ID pairs, address, port and CA.  Use the following procedure for receiver changes.  Keep secrets off GitHub.  NVS and USB require physical protection.

## Change the receiver address, port or certificate from the app

Use the same private receiver directory and bearer token throughout.  A different machine needs a secure transfer of that directory, including the SQLite database, with both servers stopped.  Verify the database and keep a private backup before proceeding.  Only run one copy.  A fresh setup with a different token cannot prove continuity.  Never put the token, password, private key or database in a radio message or a repository.

1. Confirm the new address belongs to the receiver.  Allow the gateway through the local firewall at that address.  Stop the receiver with Ctrl+C.  Run the following in the archive directory.  Substitute the destination address.  Use the same address for a certificate renewal.  For a port-only change skip rotation, and supply the same new `--port` to both `serve` and `--admin-plan`.

```powershell
$next = '192.168.1.30'
python receiver.py rotate --dir $root --host $next
python provision_r7.py --admin-plan --config-dir $root --host $next
python receiver.py serve --dir $root --host $next
```

2. **Preferred.**  Open the [browser page](browser/README.md) and select the public plan.  Check the receiver console fingerprint before testing.  The page handles certificate lines, verification and an explicitly approved save for an empty queue.  After success, reboot and repeat the active check.  Stop here.  Steps 2a through 5 describe the manual alternative.

2a. **Manual fallback.**  Keep the expected 16-character CA fingerprint visible.  The plan reads the public CA only and sends nothing.  In the MeshCore app use your own administrator login.  Send the generated lines individually in order, waiting for a reply after each.  Use a different timestamp for each command.  Start with `rx begin <address> <port>`.  Upload numbered `rx ca` lines exactly, preserving case and punctuation.  An identical line can be repeated if its reply was lost.  If retaining the current CA you may omit **all** CA lines.  Partial certificates will fail verification.
3. Send `rx test`, then `rx status`.  If testing is still in progress, wait and repeat the status command.  The gateway checks HTTPS against the proposed CA, then sends only a random challenge to `/mesh-check`.  It verifies a response bound to the existing token, CA and actual listening address and port.  No bearer header or event goes to the candidate.  The old receiver software lacks this endpoint.  Upgrade the Python tools together.
4. Compare the address, port and fingerprint with the computer before using the one-time confirmation from `rx status`.  With an empty queue, send `rx apply <code>`.  With pending records, **only** send `rx move <code>` if you intend to forward all pending records to this same receiver at its new address.  If the queue changed from empty to nonempty, ask for status again.  A successful reply says `RX saved`.  Confirm with `rx status`, reboot and run `rx check` again.  A lost reply is a reason to read status before retrying.
5. To abandon a staged change, send `rx cancel` after any running probe returns.  A restart or ten-minute deadline from `rx begin` also discards an uncommitted change.  To retry a failed connection use `rx test` again, or cancel and begin again to correct the address or certificate.  Only the initiating admin can finish a transaction.  Uploads pause during staging.  Repeating and sensor intake continue up to the usual queue limits.  USB writes and OTA must wait.  A single configuration write changes only the receiver fields.  No journal or peer entry is rewritten.
6. To undo a certificate rotation, stop the Python receiver, run `python receiver.py rollback --dir $root` and restart it on the previous address if still available.  If the gateway already saved the change, generate a new plan for the restored address and repeat the verified switch.  A server rollback alone cannot restore the gateway.  If the previous IP is unavailable, rotate again for a reachable private address.

In `rx status`, `check=200` indicates a successful active check or verified switch since boot.  `check=0` means no completed check yet.  During migration a failed test reports `result`.  Check the network and clock first.  Code -106 indicates a local digest error and -107 indicates an invalid receiver proof.  A save failure requires checking the active address after reboot.  Neither a CA nor an address can be overridden by an ordinary USB reconfiguration.

## Bench test, then range test

1. Send `TN1,1,1798700000,H,U,3850,0` privately from the authorised test sensor using a MeshCore client that can send plain peer text to a repeater.  This is a synthetic heartbeat.  Use a fresh ID for a new trial, strictly increasing sequences and nondecreasing UTC seconds for new messages.  The phone's repeater admin console cannot simulate the sensor.  Run `python receiver.py list --dir $root`.  Expect one row.  Re-send the same event and verify it still appears once.
2. Stop the receiver.  Send two more distinct events.  Check the first count in `site status` is two, restart the gateway, and confirm both are retained.  Restart the receiver with the same directory and wait for retries.  Require three unique rows total, zero queued and no write failures.  Repeat with Wi-Fi unavailable.  Verify another authorised sensor can progress when one is failing.  Check that an unregistered key cannot add rows.
3. Repeat the app admin and forwarding checks during uploads.  For subsequent updates issue `start ota` through administration while idle.  Join MeshCore-OTA with the 24-character `site ota-key`.  Open the returned URL.  The upload login is `update` with the separate `site upload-key`.  Verify the displayed identity.  Choose the firmware application, never a filesystem image.  The authenticated page uses HTTP inside the protected hotspot.  Images are unsigned.  Delivery pauses until reboot.  The gateway restarts after ten minutes without an authenticated upload chunk.  Test idle expiry without uploading and verify delivery resumes.  If cancelling early, reboot only after confirming no upload is in progress.
4. Leave the gateway at its base.  At the most obstructed point, test five reachability probes then twenty unique synthetic messages at sensible intervals.  Record attempts, distinct receipts, delay, duplicate count and battery.  Repeat at the proposed Wi-Fi site with a different sequence range.  Record the two links separately.  Only advance after checking all twenty arrive once per run, including after a controlled outage.

## Scope and diagnostics

Four peers each have a persistent 32-record queue and a 64-sequence replay window.  The firmware rejects a full queue, invalid time ordering, duplicates and stale sequences.  A local receipt requires a verified HTTPS connection, a successful SQLite transaction and an exact sensor and sequence match.  A retry of an identical record gets 200, a new record gets 201 and conflicting content gets 409.  The gateway retains an unconfirmed head and backs off per peer from 30 seconds to 15 minutes.  This acknowledgement covers gateway to receiver only.  No end-to-end confirmation travels back to the sender.

`site status` shows four queue depths and counters since boot for accepted, delivered, duplicate, rejected and failed flash writes.  Last result codes include -102 for Wi-Fi, -103 for time, -105 for an invalid receipt or local removal failure, and HTTP status or client errors.  Keep the device on the bench if it reports fault.  There is no destructive reset command.  The receiver accepts Set, Sprung, Vibration and Heartbeat.  Bait units, bat and tank messages, production provider delivery, solar scheduling and fault notifications remain future work.

## Reproduce the build

From this source directory, use a new upstream checkout and PlatformIO 6.1.18.  The script checks the exact source revision and patch locations.  Build only the dedicated environment in that checkout.  The workflow runs host tests, compiles firmware without credentials and packages only the application image with the tools and these notes.

```sh
git clone --branch repeater-v1.19.0 --depth 1 https://github.com/meshcore-dev/MeshCore.git ../meshcore-site
python prepare_field.py ../meshcore-site --check
python prepare_field.py ../meshcore-site
pio run -d ../meshcore-site -e site_heltec_v3
```
