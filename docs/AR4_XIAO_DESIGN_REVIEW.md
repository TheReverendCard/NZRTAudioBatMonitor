# AR4 firmware and hardware findings for the XIAO recorder

17 December 2026.  Engineering reference and proposed experiments.  The inspection and offline audit are complete.  No deployed firmware, model, thresholds, survey grades or daily pipeline changed.

## Source and automatic detection

DOC's [AR4 design release](https://ftp.doc.govt.nz/public/folder/CpR1cRv_cE_rqb9ua5WRTg/electronics/Acoustic%20Recorders/AR4%20design%20data/AR4%20design%20data%20release.pdf) describes the full DSP and partial ARM source release (the proprietary SD library is excluded).  Use the [public design directory](https://ftp.doc.govt.nz/web/client/pubshares/CTRV7CfxQUJC84LG6jXGuu/browse?path=%2Felectronics%2FAcoustic+Recorders%2FAR4+design+data) for the schematics, parts lists and source archives.  Check reuse terms before incorporating third-party code.

Static inspection of BatSearch 3.11 and 3.23 found an unfinished hidden batch handler that opens and discards each bitmap.  No working automatic classifier or CLI was found in either supplied build.  The useful automatic shortlist is in the recorder DSP.  Candidate detection alone does not establish species or even verified bat presence.

| Parameter | Released AR4 source |
| --- | --- |
| Sample rate | Nominal 176 kHz |
| Listen transform | Blackman window, 1024-point FFT, nonoverlapping checks every 5.818 ms |
| Background | 32 bands of 2.75 kHz, 512-slot rolling history (~3 s) |
| Ultrasound check | 22–55 kHz, either band mean exceeds adaptive multiplier or narrow peak exceeds three times that multiplier against the band background |
| Broadband-noise check | Sudden rises in 2.75–16.5 kHz can cancel/defer a candidate for nine checks (~52 ms) |
| Confirmation | Switch to 16-bit acquisition and wait up to 172 checks (~1 s) for a second eligible frame |
| Recording extension | Further qualifying detections reset a 516-check quiet timer (~3 s) |
| Transfer cap | 2580 checks (~15 s) |

The second qualifying frame need not be a separate biological pulse.  The compressed spectrum ring has about 1.12 s capacity, with a variable backlog at confirmation.  The ARM timestamps the file to whole seconds after waking on confirmation.  Align shared pulses and estimate clock offset/drift before comparing recorded starts.  The timers do not guarantee an exact file length or a fixed pre-trigger span.

## Hardware

The TMS320C5535 DSP can listen while the STM32F103RET6 sleeps.  The listening path uses an ADS7042 12-bit ADC and switches to an AD7685 16-bit ADC for capture.  A dedicated ultrasonic analogue MEMS at M4 (SPU0410HR5H-PB family in the drawings, actual fitted part unverified) feeds switched and filtered power and LMV951 stages U18/U19.  The microphone, amplifier, ADC, enclosure and processing all affect sensitivity.

The U19 input network has 47 µH in parallel with nominal 660 nF, giving an ideal parallel resonance of 28.58 kHz.  An illustrative ideal-amplifier estimate using 1.3 ohm inductor series resistance suggests electrical gain about 12 dB lower there than at 40 kHz.  This is a circuit estimate, sensitive to component losses and excluding microphone response, amplifier bandwidth and enclosure effects.  The schematic and parts list interchange capacitor footprints C66/C68 but show the same nominal total capacitance on the same nodes.  Confirm by sweeping the assembled hardware before implementing compensation.

## BMP and field observations

AR4 captures two overlapping 1024-sample transforms per listening check.  It uses approximate magnitude (larger absolute real/imaginary component plus half the smaller), maximum of eight frequency bins, 64 cells at 1.375 kHz spacing, 512-sample hops (2.909 ms), and fixed clipping to 8-bit intensities.  The ARM writes 125 time rows per completed block (8000 image bytes, ~0.364 s), with 1078 bytes header/palette.  Time is the on-disk height.

An offline field audit found 26,757 nonempty AR4 BMPs all fitting the block-size formula; 4136 were shorter than 2.909 s.  The newer subset contained 5452 distinct BMPs by SHA-256, with 29 extra copies and five conflicting grade groups.  Of 285 distinct files at the longest observed duration (14.909 s), 274 were human grades 1–2.  The median duration was 4.727 s in both the 4986 negative and 242 positive groups.  Long recordings alone have little value as evidence of bat presence.  File counts are not pass counts.  The actual installed AR4 firmware revision has not been verified.

The current WAV adapter uses the same nominal geometry but a Hann window, exact magnitude, mean pooling across eight bins and per-file peak normalisation.  An offline four-arm comparison on 118 graded, receipt-verified 192 kHz two-second XIAO clips reproduced all existing baseline BMPs pixel for pixel.  Floating-point DOC-style processing improved a 33–44 kHz contrast proxy in 27 of 88 grade 4/5 clips, with median paired change −0.69 dB.  The proxy is 20 log10 of the temporal 99th percentile divided by the median of each frame's strongest cell before display scaling.  This is not a sensitivity or classifier benchmark, and the test omitted fixed-point arithmetic and measured analogue response.  Retain the current converter default; evaluate a separate versioned DOC-style option on aligned pairs.  A 96 kHz WAV supplies no measured content above 48 kHz.

Maintain binary bat presence as the model target.  FastReview 1/2 = non-bat, 3 = uncertain, 4/5 = bat.  For owner-requested long-tail BatSearch interchange only, XML values are respectively 1, 5 and 3.  Preserve existing manual assignments when there is no new grade.  Machine triggers and uncertain grades must not become confirmed species evidence.

## Prioritised XIAO experiments

1. Verify the current device build, model digest and extension rule.  The observed V3 receipt has 192 kHz PCM, frame threshold 1404 and 48128 pre-trigger samples (~250.67 ms).  Historical matching model source uses 512-sample Hann frames (2.667 ms), with 16 spectral bands (~7.875–79.875 kHz), four temporal offsets and 12 hidden units.  A pulse-support receipt can reflect evidence after the initial frame trigger.  Full-pass recording was added after that source snapshot; do not infer the deployed stop rule from it.
2. Hold the current launch threshold fixed initially.  Compare strong-only and weaker repeated pulse support for extending capture.  Evaluate quiet holds of 0.75, 1.5 and 3 seconds against full passes and continuous captures.  A two-second review excerpt cannot measure lost tails.
3. Run an independent adaptive per-band mean/peak detector in shadow alongside the existing model.  Log the low-frequency energy change as a feature before making it a veto, because overlapping noise can coincide with genuine calls.  Derive low-frequency features from PCM, outside the existing model bands as needed.
4. Test longer pre-trigger buffering.  Mono PCM16 at 192 kHz consumes 384000 bytes/s; one second needs 287744 bytes more than the observed 48128-sample lead-in.  Experiment with incremental SD writes during scoring and overlapping 15 s segments with shared pass ID (5.76 MB/segment before overhead).  Verify frame continuity, buffer high-water marks, write stall, power and storage; never assume the AR4 timing guarantees fit the XIAO memory budget.
5. Measure acoustic response and noise floor with a repeatable source and reference microphone at 5–16, 25, 35, 40, 45, 55 and 70 kHz and a fine sweep across 24–34 kHz.  Control distance, orientation, mesh moisture, enclosure, PDM clock, radio and SD activity.  Evaluate energy for continuous capture and model inference before redesigning hardware.

Compare against held-out nights using aligned first/last pulse coverage, share of independently reviewed reference passes captured, trigger delay, non-bat saves per monitored hour, sample gaps, power and storage.  Deduplicate by content and correlated event before splitting, and keep unresolved grade 3/conflicting/ungraded examples outside binary evaluation.  Capture continuous or independently scheduled reference audio to estimate missed detections.  No automatic model promotion.

## Source anchors and reproducibility

- `DSP.zip`, `DSP/v1.0/acoustic_recorder_v4/`: `bat_detect.c` lines 15–47, 194–288, 316–469; `func.asm` 238–289, 350–438, 474–497, 579–605; `main.c` 190–232; `dma_routines.c` 298–321; `sysclk.h` 20–21; `hardware.c` 193–201.
- `ARM.zip`, `ARM/Ver 1.5.3/src/`: `record.c` 989–1069, 1106–1121, 1284–1286, 1322–1337, 1599–1712; `record.h`, `spi.c`, `stm32f10x_it.c`.
- `Main PCB.zip` Version3: Amp schem and DSP CPU schem.  `Microphone.zip` V1/V2.  Parts lists: `AR4 BOM Master.xlsx` and `Acoustic&Bat Recorder.xlsx`.
- BatSearch builds: `BatSearch3.exe` SHA-256 dc23a443f53609a5d8ea5d00fae9b8b51dfbd0abaefeeeacb6203faa74174e21; `BatSearch3.23.exe` SHA-256 dd81697fd60db84d11cb3017f5de8dc99131c74a679e7d000349370b68603972.
- DSP archive SHA-256 ee734dd285b0d5908f97fb07a50519f75e438e658fac8eec424446afb45624bd.  ARM archive SHA-256 390a803fe17578fabebeae8b43f3765f38c13af1b7c152ab26fc5aec8b7fb966.
- Owner-side detailed report and audit script: `AR4_XIAO_design_review.md`, `ar4_review_audit.py` (SHA-256 839529871710308146e3202060f398079e3e42e6440594d7dd5d98c711365545).  These remain with the private project materials, with survey-specific paths and conflicts omitted here.  Local project references include `BatDailyTool/V3_TRIGGER_FOLLOWUP_20261213.md` and `avianz_adapter.py`.

Status as of this entry: evidence and recommendations documented, no firmware deployed and no changes to model/review data or capture configuration.
