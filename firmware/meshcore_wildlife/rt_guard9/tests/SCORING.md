# GUARD9 clip scoring

GUARD9 keeps the GUARD8U field trigger and completed selective decisions.  It only reduces work after the detector has finished a clip.  The firmware retains the full-size work buffers in PSRAM and the original two-second budget from queue admission.  No new per-clip allocation is required.

## Changes

- The V3 packed FFT uses constant stage widths.  Feature normalisation iterates bands within each history tap.  The packed FFT still processes every frame in the original order.
- Selective mode runs V3 first.  Below a peak of -900, PulseMix cannot change the outcome.  At a peak of 600 or above the WAV qualifies without PulseMix.  In between, consecutive 500 ms blocks run until the maximum reaches 35 or all four blocks finish.  The alert cutoff remains 1,404.
- Broad and shadow modes still run both full scorers in the original order.  The scoring worker receives an immutable copy of the mode and never controls upload or alert dispatch.  Lease completion, in-order grouping and the normal pressure and timeout fallback remain in place.
- The firmware accepts an omitted PulseMix pass only for fully scored, decisive V3 peaks in selective mode.  An interrupted score cannot reject a WAV or trigger an alert.

## Reading the log

| Field | Meaning |
| --- | --- |
| `valid` | Final eligibility decision is known.  Always check this before interpreting a score. |
| `pulse_kind` | `full`, `lower_bound`, `skipped` or `missing` |
| `pulse` | Complete PulseMix score only.  Otherwise NaN. |
| `pulse_lb` | Proven lower bound if stopped before block four.  Otherwise NaN. |
| `pm_blocks` | Number of completed selective blocks, or four for a completed full pass |
| `queue_us` | Admission to worker start |
| `v3_us`, `pm_us` | Elapsed time in each scorer including scheduler waits |
| `elapsed_us` | Worker elapsed time, as in GUARD8U |
| `decision_us` | Admission to the main loop decision, including in-order wait |
| `worker_reason` | Worker outcome, kept even when the main loop ends the hold first |

An incomplete score may contain a partial peak.  A main-loop release can supersede a later worker result.  The `valid`, `wav`, `reason` and `hit` fields describe the actual decision.

## Offline comparison

From a Visual Studio Developer Command Prompt, use Python 3.10 or newer with local copies of the two releases.  The wrapper verifies the reference headers and the unchanged policy and model, builds a comparison binary in a temporary folder and runs synthetic checks.  Use the compiler default of `c++` for a compatible C++11 toolchain.

```sh
python run_scoring.py /path/to/guard8u/overlay/nzrt /path/to/guard9/overlay/nzrt --compiler cl
python run_scoring.py /path/to/guard8u/overlay/nzrt /path/to/guard9/overlay/nzrt --compiler cl --recordings /path/to/original-wavs
```

The optional folder must contain original two-second 192 kHz PCM16 mono WAVs.  The local archive study additionally extracted the original samples from joined files using stored offsets and verified each original PCM digest.  Those recordings and their metadata are private.

The archive comparison covered 10,637 clips and 7,977,750 V3 frame positions.  No peak, frame, onset, completed upload or threshold-based notification mismatches occurred.  It skipped 19,920 of 42,548 PulseMix blocks (46.82%).  Counts by archive period are in `aggregate.json`.  The comparison also checked both full-score modes on every 64th input per worker, exact threshold edges, pressure or timeout cancellation at injected checkpoints, and fallback after invalid results.

These are desktop equivalence checks.  They do not establish field recall, on-device latency or a proportional speedup.  Bench validation should measure queue, worker and end-to-end timing, DSP pressure, USB continuity, and the deadline fallback rate with real Wi-Fi and radio activity.
