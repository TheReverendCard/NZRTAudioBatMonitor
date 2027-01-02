# V2 GUARD8U • USB bat microphone and field monitor

**2 January 2027**  The site-configured build of `NZRT-J6-GUARD-8U` was installed on a XIAO ESP32-S3 with PSRAM and a Wio-SX1262.  The application readback, UTC, saved detector settings, repeater forwarding and acoustic station state were verified.  The operator confirmed live audio and recording in BatGizmo on Android.  This check did not exercise a live end-to-end bat alert.

This directory contains the sanitised firmware source, its upstream revision, build overlay and desktop tests.  See [diagnostics and proposed fixes](DIAGNOSTICS.md) for the known issues.  The clock and scorer experiments are confined to `tests/`.  The firmware still has the deployed timing behaviour.

## Changes since GUARD7T

- The USB device offers a serial console and a UAC1 microphone at **192,000 samples/s, mono, 16-bit**.  The host can assign a new serial port.  See [USB design and bench checks](USB-Notes.md).
- In daytime standby an active USB stream can run the microphone and decoder without enabling field detection.  When the clock is unknown the normal field monitor remains enabled, even during daylight.  When monitoring, the field detector and USB audio share the capture path.
- The GUARD6 trigger sensitivity, GUARD7T post-capture policy, Wi-Fi delivery, acoustic notification protocol and MeshCore repeater role continue.  Saved device settings can override defaults.  Acoustic station enrolment is separate from the public build.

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

The first command checks the manifest, exercises assembly with a synthetic archive, tests a mock USB device, models initial clock retries and compares the scorers using two generated signals.  The second replaces those signals with local two-second 192 kHz mono PCM16 WAVs.  It reads WAVs recursively.  Use original clips and exclude copied and joined versions.  No recordings are distributed.

The MSVC smoke tests passed.  PlatformIO produced a compilation database using a reconstructed local project with placeholder settings.  The USB and radio flags matched the configured build across eight inspected sources.  The ESP32 cross-compiler was blocked in the review environment, so the sanitised target still needs a clean hardware build.  The successful device checks above apply to the original configured build.

## Attribution

The overlay includes changes to the upstream MeshCore repeater example, ESP32 USB descriptor code and a TinyUSB controller adaptation.  Keep the original file notices and [licence texts](licenses/) with the code.  See [USB notes](USB-Notes.md) for the controller revision and local modifications.
