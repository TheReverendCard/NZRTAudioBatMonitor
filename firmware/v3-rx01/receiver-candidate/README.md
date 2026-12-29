# V3 optional upload timing (bench candidate)
The installed recorder and receiver have not been changed. Candidate defaults to
near-event for a fresh configuration; an authenticated receiver override persists
on V3. Use Set-V3UploadTiming.py with the bench receiver's Stream path and morning
or near-event. This sets desired state, not applied state: compare mode and desired
in the receiver's per-device applied receipt, including its last check timestamp.
A sleeping unit cannot accept a command until its next Wi-Fi window. Use only
the existing trusted LAN and bearer-token configuration. Never expose this
existing plain HTTP interface to the internet.

Near-event queues finalized, CRC-verified full passes only, after the SD rename.
Capture and the SD writer are independent from the HTTP loop. Existing urgent
event metadata is processed first; no full scan is added at night. Uploads use the
existing stream-pass receipt and .sent marker. Failed/overflowed passes remain
on SD for normal morning collection; failed near-event sends get a two-minute
backoff plus boot-dependent spread. Ordinary short-WAV and pass morning queues
are unchanged. Test clips are not sent by the near-event queue.
Morning mode disables immediate pass sends and retains the existing morning batch.

Before field validation, compile the Arduino sketch, compare capture gaps while
recording and streaming USB audio, measure finalized WAV to validated receiver ACK
latency, and repeat on Wi-Fi failure, reboot, morning fallback, and an update in
each direction. Check complete pass plus ordinary short clip appears only once in
review for the same event. No firmware was flashed.
