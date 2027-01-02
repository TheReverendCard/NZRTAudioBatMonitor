# V1.0.17 settings and receiver upgrade

This is an optional source upgrade for the existing combined receiver.  Shipping the firmware or copying this folder does not install it, start a watcher or enable notifications.  The original SD recording, transfer and receipt paths remain in place.  The receiver accepts the original timing requests from V1.0.15, V1.0.16 and V3.

## Activate and verify

Use the existing receiver PC and run these commands from the firmware's remote directory.  The examples use a dummy device ID.  Replace it with the recorder's 12 lowercase hexadecimal digits.

```powershell
python -B Set-V1Policy.py check
python -B Set-V1Policy.py install
```

The installer locates the usual combined receiver through the receiver entry in Documents/Bat/bat_config.json.  To specify a different installation, add `--receiver PATH` pointing at receiver.py.  Both receiver.py and the adjacent nzrt_stream_receiver.py must match the tested original or upgraded versions.  A Stream module with the prior timing adapter is accepted.  The check step builds and verifies the changes in memory.  The installer checks both modules before writing either, saves matching originals with the .before-v1-policy suffix, replaces each file atomically and verifies the result.  It neither reads nor changes receiver credentials.  Keep the backups.

Restart the usual combined receiver once during a quiet period.  A source check alone cannot prove that the running process has reloaded.  No extra port, scheduled task or internet service is required.  Keep the existing plain HTTP service on the trusted LAN.  It uses the same bearer credential as uploads and provides no transport encryption.

```powershell
$device = "a1b2c3d4e5f6"
python -B Set-V1Policy.py status --device $device
python -B Set-V1Policy.py set --device $device --mode near-event --pulse-milli 38009 --alerts off --v3-threshold 2000 --freshness-seconds 120
python -B Set-V1Policy.py status --device $device
```

A successful check-in reports the policy already applied, then returns the desired policy.  The following check-in can confirm it.  Status shows the UTC check-in, desired settings and reported settings separately.  A missing override still allows check-in.  A cold or unreachable recorder cannot acknowledge anything.  Check-in requires one of the firmware's existing Wi-Fi opportunities.  There is no independently scheduled Wi-Fi wake in this adapter.  Morning mode may delay a change until the next connected session.

To change one setting, repeat the set command with only the relevant option.  To address another backup tree, add `--stream-root PATH` pointing to the existing WiFi_Backup/Stream directory.  The command takes its other values from the highest revision of the last valid check-in and request, then issues a new revision.  With neither available, partial updates use the factory defaults.  Use one operator at a time and check status following USB changes.  If USB and LAN issue the same revision with different contents, status reports the conflict and a new set command can resolve it.

| Option | Default | Accepted values |
| --- | --- | --- |
| `--mode` | near-event | near-event, strict-night, morning |
| `--pulse-milli` | 38009 | Integer 1 to 1000000 in thousandths.  38009 preserves the original exact 38.009174833370665 cutoff. |
| `--alerts` | off | off or on |
| `--v3-threshold` | 2000 | Integer 1 to 10000 |
| `--freshness-seconds` | 120 | Integer 1 to 300 |

Near-event selects adaptive upload priority.  Strict-night selects the strict overnight policy.  Morning defers delivery to daytime.  PulseMix controls transfer priority.  The independent V3 threshold and freshness gate belong to the local alert watcher.  The device persists and reports them for visibility.  The watcher reads the receiver's desired policy independently, so a receiver-side change can take effect before a subsequent device acknowledgment.  The watcher must be configured and running for alerts.  Only explicit live receipts can qualify.

## Interfaces and persistence

The existing GET /stream-upload-timing on port 8769 validates the bearer and X-Device first.  A request without X-V1-Policy follows the old .mode route unchanged.  Continue using Set-UploadTiming.py for legacy timing requests and status.  Use Set-V1Policy.py for module maintenance once this adapter is installed.

V1.0.17 sends X-V1-Policy with value 1 and X-V1-Applied with the canonical ASCII string.  The response has a fixed field order and no trailing newline.

```text
P1,1,near-event,38009,0,2000,120
```

The fields are protocol tag, revision, mode, PulseMix thousandths, alert enable bit, V3 threshold and maximum alert age in seconds.  Revision zero is reserved for unconfigured devices.  Requests use revisions 1 through 2147483647.  Malformed, incomplete, stale, equal or unsupported responses leave the current policy unchanged.  No URL, commands, firmware or executable settings are accepted.

Desired settings live in Stream/UploadTiming/DEVICE.policy.json.  The receipt is DEVICE.policy.applied.json in the same directory.  Use the CLI to validate and atomically write the requested settings.  An example follows.

```json
{
  "version": 1,
  "revision": 1,
  "mode": "near-event",
  "pulse_milli": 38009,
  "notifications_enabled": false,
  "v3_threshold": 2000,
  "freshness_seconds": 120
}
```

Settings.h reads the previous v1delivery/timing value at startup when no valid v1delivery/policy1 value is available.  It preserves the former key and writes one validated policy string with readback before changing the active configuration.  Applying an unchanged policy causes no write.  The I/O owner applies changes between transfers.  Capture never reads or writes this policy.

The existing /clip handler records a boolean live field when X-Live is supplied.  Only the exact value 1 is true.  The original source field and schema are unchanged.  Missing headers preserve legacy receipt shape.  An identical retry after a lost acknowledgment retains the first receipt's live flag and firmware, so replay cannot turn an old clip into a new live observation.  Differences in PCM or other receipt metadata remain conflicts.

## Restore defaults or roll back

```powershell
python -B Set-V1Policy.py defaults --device $device
python -B Set-V1Policy.py status --device $device
```

Defaults issues a higher revision with alerts off.  Wait for confirmation before removing the adapter if those defaults should persist on V1.  To restore a previous custom profile, use set with all of its values.  Deleting the desired file, restoring an old revision or removing the adapter does not reset NVS.  Stop the independent watcher if retiring alerts.

```powershell
python -B Set-V1Policy.py rollback
```

Restart the combined receiver once.  Rollback verifies the backups against the installed adapter and restores the original modules, including any previous legacy timing support.  Existing receipts, policy files and recorder storage remain intact.

## Offline checks

Run `python -B test_v1_policy.py --receiver PATH` with PATH set to the original combined receiver.py.  Only copies inside a temporary directory are modified.  This exercises the authenticated GET and POST handlers without binding a port or using live credentials.  Supplying no path skips the two original-module integration tests.  Runners that prohibit hard links can explicitly add `--simulate-links` to substitute exclusive file creation in the clip test only.  This leaves native hard-link publication untested on that runner.

Run `python -B test_settings.py` from the firmware root in a Visual Studio developer shell or with a C++ compiler on PATH on Unix.  It compiles the same device parser and persistence code against a RAM Preferences test double and consumes the Python-generated policy strings.  Physical flash writes, radio timing and field operation require device verification.
