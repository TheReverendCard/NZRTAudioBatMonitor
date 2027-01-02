For 1.0.17 use the [versioned policy adapter](V1_POLICY.md).  The information below describes the earlier timing-only protocol and rollback path.

# Optional upload timing for V1 1.0.15

The recorder can run without this receiver change.  A fresh V1 configuration defaults to near-event delivery.  Morning delivery remains available for the SD backlog.  A failed poll or missing override keeps the stored selection.

## What this adds

The 2 January 2027 inspection found the combined receiver configured to serve SD and RT uploads on TCP 8765 and host Stream on TCP 8769.  Its installed Stream source lacked the timing route.  This optional patch uses exactly the existing V3-UploadTiming GET method from the 1.0.13 experiment.  It leaves WAV handling, V2 joining, BatDaily, models, credentials and other device settings alone.  The V2 GUARD6 command for WAV on or off serves a different purpose.

The Stream route accepts the same receiver bearer credentials as uploads.  Use this only on the trusted private LAN.  The existing HTTP connection carries no transport encryption.  Keep the listener off the public internet.  A reported device ID is a routing key and the receiver uses a shared list of accepted credentials.  A timing receipt records what a client reported.  It cannot prove recording, transfer or field coverage.

## Installation and rollback

Run in this folder using PowerShell and Python 3.12 on the receiver laptop.  The normal configuration supplies the receiver and archive paths.  Keep the script and stream_timing.inc together.  The check reads local files and verifies the patch in memory.

~~~powershell
py -3 -B .\Set-UploadTiming.py check
~~~

For a planned installation, stop the usual combined receiver between transfers.  Apply the patch and then restart the usual combined receiver once.  Do not start a second listener.

~~~powershell
py -3 -B .\Set-UploadTiming.py install
~~~

The installer recognises the original and tested V3 source revisions by SHA-256 after normalising CRLF.  It verifies the complete patched source against the V3 candidate, preserves the original bytes in nzrt_stream_receiver.py.before-upload-timing and refuses a changed source or conflicting backup.  The check reports disk state only.  To restore the original during a maintenance window, stop the combined receiver, run the following and restart it.  If you want morning delivery after rollback, request it and confirm it on the recorder first.  Rolling back the receiver removes polling support for every compatible client.  It leaves stored recorder settings and per-device files alone.

~~~powershell
py -3 -B .\Set-UploadTiming.py rollback
~~~

## Changing one recorder

Choose the 12 lowercase hex digits from V1's own WiFi_Backup\Clips subfolder.  Confirm the ID against the recorder.  The example below prompts for that ID.  Run only the desired timing command.  Changing a desired mode requires no receiver restart.  Check status again after the next successful Wi-Fi polls.

~~~powershell
$device = Read-Host 'V1 ID'
py -3 -B .\Set-UploadTiming.py morning --device $device
py -3 -B .\Set-UploadTiming.py status --device $device
~~~

To restore near-event delivery, use the same ID.

~~~powershell
py -3 -B .\Set-UploadTiming.py near-event --device $device
py -3 -B .\Set-UploadTiming.py status --device $device
~~~

The first poll reports the recorder's previous setting and fetches the desired mode.  A later poll reports what was applied.  Confirmed requires a matching report at or after the latest request.  Check the displayed UTC time, especially after a restart.  A sleeping or offline recorder must reach a Wi-Fi window.  In morning mode, returning to near-event may wait for a clock sync or daylight connection because event-triggered uploads are disabled.  A stale or missing receipt can also mean the updated receiver has not started or that writing the receipt failed.  These controls only change upload timing.  Neither mode changes the trigger, deletes audio, or enables notifications.

## Interface and verification

- GET /stream-upload-timing on TCP 8769 uses the existing host and bearer token, X-Device and X-Upload-Applied.
- A successful response contains exactly 7 ASCII bytes for morning or 10 for near-event, without a newline.  No override gives 404.  A malformed mode gives 422.
- The receiver reads `WiFi_Backup/Stream/UploadTiming/<device>.mode`.  It writes `<device>.applied.json` with mode, desired and checked_utc.  The two recorders can share the route using separate IDs.
- For a separate bench folder, add --receiver with the full nzrt_stream_receiver.py path to check, install or rollback.  Add --stream-root with an existing Stream directory to timing commands.  Alternatively use --bat-root for a separate configured Bat installation.

Offline tests use temporary synthetic controls and fake credentials.  To run the additional round trip, pass the path to an **original, unpatched** Stream module.  The test copies that source to a temporary directory, installs there, calls the handler in memory and verifies byte-for-byte rollback.  No sockets are opened and the original is left alone.

~~~powershell
py -3 -B .\test_remote.py
py -3 -B .\test_remote.py --receiver .\bench\nzrt_stream_receiver.py
~~~

All six tests passed against a temporary copy of the original laptop module on 2 January 2027.  These covered both directions, old and missing reports, invalid requests, two separate device IDs, write failures, version checks and byte-for-byte rollback.  The installed receiver hash was unchanged.  Live Wi-Fi, retained firmware state after power cycling, upload timing and uninterrupted capture still require bench verification.
