# V2 GUARD9 firmware candidate

**2 January 2027**  A site-configured build of `NZRT-J6-GUARD-9` is installed on V2.  This source snapshot and its tests use [GUARD8U](../rt_guard8u/) as the reference.  The build uses the same detector sensitivity, score thresholds and 192 kHz USB microphone profile.

## Deployment checks

- The application write and whole-flash readback passed.  Following USB reconnection, startup checks confirmed Wi-Fi time, USB microphone readiness, selective mode, radio forwarding and the existing acoustic station binding.
- A separate maintenance operation rebuilt the damaged SPIFFS volume.  A fresh backup, protected file comparison and full readback verified that identity and preferences were preserved and no bytes outside the filesystem changed.  The receiver subsequently confirmed a fresh journal segment with 14 verified saves and zero journal errors.
- The first post-repair startup check stopped when the local tool reused its pre-repair log filename.  Startup checks now write separate logs.  The follow-up check passed for UTC, USB microphone readiness, forwarding, station binding and a new verified flash save.
- Device timings under sustained capture, a real Wi-Fi outage, BatGizmo recording on this build and end-to-end bat notifications still need field validation.

## What changed

1. On a cold start, failed Wi-Fi clock checks retry after 15, 30, 60, 120 and then 180 seconds.  Once UTC is known the daily refresh resumes.  Audio capture still starts independently.  The five-minute WAV lifetime stays in place.  Expiry logs distinguish disabled delivery, expiry while unsynchronised and expiry with a valid clock.
2. Selective scoring runs V3 first and uses PulseMix only when it can affect the decision.  It can stop after a proven pass.  The worker still honours the original two-second deadline, defers to audio capture and sends no alert for an incomplete decision.  [Scoring notes](tests/SCORING.md) explain the timing fields and partial scores.
3. The flash journal now writes at most 8 KiB per call.  After closing the file it reopens it and compares the header and entire batch with the original bytes before releasing the RAM record.  Space, rotation and tail checks protect existing segments.  An ambiguous or damaged file stops flash appends while RAM and receiver delivery continue.

**An application update leaves existing filesystem damage in place.**  See [testing and recovery](DIAGNOSTICS.md) before handling a damaged unit.  No filesystem image or repair operation is part of this public source.

## What remains the same

The XIAO ESP32-S3 and Wio-SX1262 use the same detector, USB serial and 192 kHz mono 16-bit UAC1 microphone, repeater forwarding, acoustic station protocol and grouped alert thresholds.  The daytime microphone path remains separate from field triggering.  See [USB notes](USB-Notes.md).  Full shadow and broad modes retain both scorers.

### Selective mode

| Decision for a completed original clip | Rule |
| --- | --- |
| Wi-Fi WAV eligible | V3 peak ≥ 600, or PulseMix ≥ 35 with V3 peak ≥ −900 |
| Acoustic notification eligible | V3 peak ≥ 1,404, subject to grouping, station and delivery checks |
| Incomplete scoring | Keep eligible for WAV delivery and suppress the acoustic notification |

These scores are model outputs.  They do not establish species or certainty.  [DeliveryPolicy.h](overlay/nzrt/DeliveryPolicy.h) defines the thresholds.  Eligibility alone does not guarantee delivery.

## Build a private copy

Use Python 3.10 or newer, Git and PlatformIO Core.  The upstream project is [MeshCore at 81dbae5](https://github.com/meshcore-dev/MeshCore/tree/81dbae592ffad40b4212bc0b37e82b38da08f4bc).  The USB controller code targets the Arduino ESP32 2.0.17 framework.  Keep the pinned upstream version and verify dependencies if rebuilding later.

1. Clone the upstream repository with history.  Copy [V2Local.example.h](V2Local.example.h) to a private directory outside both checkouts.  Name the copy `V2Local.h`.
2. Set a first-boot admin password of 1 to 15 bytes and supply local solar coordinates.  Time calculations assume New Zealand daylight saving rules.  Supply the receiver base URL and token together for field use.  Leaving both empty provides no usable upload destination.  Wi-Fi credentials, mesh identity and acoustic enrolment are provisioned separately.
3. From this directory run the following commands with paths appropriate to the local machine.  The destination must be new and outside both repositories.

```sh
git clone https://github.com/meshcore-dev/MeshCore.git /private/MeshCore
python prepare.py /private/MeshCore /private/V2Local.h /private/v2-build
cd /private/v2-build
pio run -e NZRT_Xiao_S3_WIO_wildlife_repeater
```

`prepare.py` checks [sources.json](sources.json), extracts the pinned Git archive and adds the overlay and local configuration.  Review radio settings for the intended network before use.  Build output and the entire generated project can contain secrets.  Keep them private.  This package contains no automatic flash or enrolment operation.

The public version uses a local header for receiver settings, coordinates and the admin password.  It omits the site name and coordinates from day-status messages.  The public target carries the USB and radio overrides in its local PlatformIO file.  This is a source release.  The configured device image, private updater, credentials, device identities, field recordings, logs and flash backups are excluded.

## Verification

Run from this directory in a Visual Studio Developer Command Prompt with MSVC and Python.  Use `--compiler c++` for a compatible C++17 compiler.

```sh
python tests/host.py --compiler cl
python tests/host.py --compiler cl --recordings /private/two-second-wavs
```

Keep the sibling [GUARD8U reference](../rt_guard8u/) present.  The first command checks the source manifest and assembly, exercises USB with mocked endpoints, runs the clock and journal regressions and compares the scorers on synthetic input.  The second also allows local two-second 192 kHz mono PCM16 WAVs for scoring.  Use original clips.  No recordings are distributed.  [Aggregate replay results](tests/aggregate.json) cover a separate archive run.

The site-configured ESP32-S3 application compiled successfully with PlatformIO on the original Windows PC.  Its image size, appended digest, marker strings, USB driver linkage and partition map were checked.  The desktop suite passed on the sanitised source.  A separate rebuild with operator-provided settings and target checks are still needed before deploying this public copy.

## Attribution

The overlay includes changes to the upstream MeshCore repeater example, ESP32 USB descriptor code and a TinyUSB controller adaptation.  Keep the original file notices and [licence texts](licenses/) with the code.  See [USB notes](USB-Notes.md) for the controller revision and local modifications.
