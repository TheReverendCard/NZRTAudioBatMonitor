# D5-01-r3 for a configured Heltec V3 repeater

**Experimental upgrade only.**  Use r3.  Discard earlier D5-01 builds because the admin password check has changed.  Hardware validation is outstanding.  Keep the working repeater and phone companion unchanged until the checks below are possible.  This is a separate target from the v1.18 bench profiles.  The firmware adds a local store-and-forward service to [MeshCore repeater v1.19.0](https://github.com/meshcore-dev/MeshCore/tree/a2921870ce519bc05db29e1a8aa6d717ba19624c).  It leaves the upstream forwarding, radio preferences, identity, ACL and administrator commands in place.  It refuses to format SPIFFS or generate a replacement identity if loading fails.  A missing or stock default admin password requires local attention.  Existing ACL permissions still matter.

## Before the first update

1. Confirm the board is running the Heltec WiFi LoRa 32 V3 repeater build and that its flash layout and free OTA slot match the build.  Verify a unique admin password and successful phone login.  Record the public key, radio settings, clock, route and forwarding state.  Make a private backup of the device and settings, including identity.  Keep USB recovery and the exact original firmware available.  No automatic rollback is promised.
2. Arrange a second sender identity with its own key pair for synthetic events.  Keep the working administrator identity intact.  Do not grant a sensor admin rights or change your administrator to read-only.  The phone companion stays on its normal firmware.
3. Use the D5-01-r3-Heltec-V3-OTA archive from a successful workflow.  Check SOURCE.txt against the intended commit and compare SHA256SUMS with the build log.  Use only D5-01-r3-Heltec-V3-OTA.bin for an application update.  Never feed a merged image to OTA.  This is unsuitable for a blank board.
4. The installed firmware controls the first update.  Follow the [upstream ESP32 OTA guide](https://blog.meshcore.io/2026/04/01/esp-ota-update) in a controlled location.  Treat stock Wi-Fi as potentially open.  Use stable power and verify the device identity before uploading.  Preserve the existing partition table, NVS and SPIFFS.  Do not erase the board.  After reboot, verify the original public key, saved radio settings, forwarding, admin access and clock before provisioning.  Stop if anything changed unexpectedly.

## Prepare the local receiver

Use Python 3.12.  Reserve a stable private IPv4 address for the receiver.  Place its files in a new directory under a private, non-synced parent outside the repository.  Only allow TCP 8771 on a trusted LAN from the gateway.  The gateway needs a compatible 2.4 GHz Wi-Fi network, routing to the receiver and the correct system time for TLS.  Check the MeshCore clock after power loss.  The uploader attempts network time if the clock predates 2024.

In PowerShell, from the extracted archive, substitute your own receiver address and verified USB port.  Set up the receiver once and leave the server running.

```powershell
python -m pip install cryptography pyserial
$root = Join-Path $env:LOCALAPPDATA 'D5-receiver'
$ip = '192.168.1.20'
python receiver.py setup --dir $root --host $ip
python receiver.py serve --dir $root --host $ip
```

Setup creates a private CA certificate, a three-year server certificate, server key and bearer token.  Keep this directory private and backed up.  No CA signing key is saved.  The gateway receives only the CA and token from these files.  The database is local SQLite.  No provider endpoint or Trap.NZ credential is used.

## Configure once over local USB

Use a trusted terminal at 115200 baud, carriage return, with logging and local echo off.  Confirm `site version` returns `SITE OK D5-01-r3`.  Privately record the two independent keys from `site ota-key` (Wi-Fi) and `site upload-key` (web login).  Keep them out of logs.  Close the serial terminal.  The USB tool will prompt privately for SSID and Wi-Fi password.  Alternatively supply `--wifi-file` with a path to an existing private UTF-8 file containing exactly two lines, SSID then password, optionally labelled SSID= and Password=.  Never supply the MeshCore admin password to this tool.

In another PowerShell window in the same directory use the same root and IP values.

```powershell
$root = Join-Path $env:LOCALAPPDATA 'D5-receiver'
$ip = '192.168.1.20'
$port = Read-Host 'Verified gateway COM port'
$key = Read-Host 'Full 64-hex public key of the separate sensor'
python provision.py --serial $port --config-dir $root --host $ip --peer "$key=trial-01"
```

After confirmed save, reboot manually.  Expect `site status` to show ready.  As an administrator use `setperm <full-sensor-public-key> 1` in MeshCore for that same key.  Wait for the ACL to save, then verify with USB `get acl` after a reboot.  Only explicitly bound read-only peers can submit private plain-text TN1 messages.  Group posts, shared logins, admin commands and unmapped identities are excluded.  The USB tool can rotate Wi-Fi and token or append bindings.  Keep the existing order, key and ID pairs, address, port and CA.  Receiver migration or certificate replacement needs separate planning.  Keep secrets off GitHub.  NVS and USB require physical protection.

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
