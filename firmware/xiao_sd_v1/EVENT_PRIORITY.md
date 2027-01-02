# V1 first-second upload priority

This optional rule ranks recorded audio for transfer.  All WAVs still need durable storage and delivery.  A low score cannot establish bat absence or justify deleting, clipping or withholding audio.  A high score alone cannot establish a bat detection.

## Integration

Call `EventPriority::begin()` once on startup after reserving the recorder’s essential buffers, before starting the worker.  It returns false if its 40,036-byte scratch allocation fails on the ESP32-S3.  The scratch lives in PSRAM for the lifetime of the application.  The scorer makes no network or storage calls.

A single worker calls `EventPriority::priority(pcm, samples, score)`.  The caller must retain the unmodified 192 kHz mono PCM16 buffer until this returns.  Supply the sample count before detector decimation.  Only the first 192,000 samples are scored.  A missing buffer, a short clip, an unavailable scorer or a non-finite result receives priority as a precaution.  Treat that case as unknown.  Keep unavailable results separate from real positive scores.  The caller owns any upload rate limits and fallback policy.

The rule reuses the V2-PulseBench implementation of the first second of PulseMix mix53, including the GUARD6 FFT kernel.  Its MIT notice is preserved in `EventPriority.h`.  It uses 1 ms spectra, two 500 ms blocks and cross-block pairing.  It resets for each recording.  The V1 cutoff of 38.009174833370665 came from the earlier full-recording study, with no margin.  It was kept fixed here to compare the shorter input.

## Reproduce

Use Python 3.12 and a C++17 compiler.  On Windows run from a Visual Studio x64 Developer PowerShell.  On Linux use g++.  Keep the host driver outside the Arduino sketch directory.

```text
python -B test_event_priority.py
```

The test generates silence, deterministic noise and a synthetic pulse train.  It checks the short and missing signal paths, the uninitialised case, repeat initialisation, reset between clips and exclusion of later samples.

The optional local replay requires NumPy, the original PulseMix `blocks.py` and `features.py`, daily timelines, original WAVs and the recovery manifest.  Supply local paths to those existing inputs.  The script checks both study source hashes, every PCM hash and each timeline match.  It sends PCM to the local test program through a pipe, prints only aggregate counts and removes its temporary build.  No recordings, private manifests or site configuration accompany the test.

```text
python -B test_event_priority.py --root "<BatDaily archive>" --study "<PulseMix directory>" --manifest "<recovery directory>/clips.csv"
```

## Host results on 31 December 2026

The MSVC C++17 test passed the synthetic checks.  On all 2,449 distinct V1 WAVs from local nights starting 27–30 December the first-second C++ and frozen Python decisions agreed.  The maximum absolute score difference was 0.00001748.  No recording was shorter than one second.

| Selection | WAVs | Assigned priority | Grade 4–5 | Grade 3 | Grade 1–2 | Priority PCM bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Triggered only | 2,366 | 302 | 13/13 | 1/4 | 288/2,349 | 954,141,696 |
| Scheduled only | 83 | 2 | 0/0 | 0/0 | 2/83 | 7,680,000 |
| All | 2,449 | 304 | 13/13 | 1/4 | 290/2,432 | 961,821,696 |

The byte counts cover the entire selected PCM, before any rate limit or transport overhead.  The first second determines priority only.  In the companion Python replay at that same cutoff, scoring the complete recording flagged 708 WAVs including 13 high grades, two uncertain grades and 693 low grades.

Only 13 recordings received a high human grade.  These four nights cannot establish 99% sensitivity, and the results say nothing about unrecorded calls.  Treat this as a retrospective prioritisation experiment.  Hardware tests still need to measure CPU time, interference with sampling and storage, battery use, upload latency and behaviour during network outages.  Confirm results on independent nights before relying on this rule.

