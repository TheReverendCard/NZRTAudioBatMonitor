# 3 December 2026 field update: V3 + Acoustic Review

**Status:** Installed on the Windows field copy. This folder records the exact source changes against the pre-update field installation, which is newer than the 23 November base package. The patch is not a fresh installer. Do not apply it to an older release or to the already-updated field copy.

## Daily Run and timeline

- **Run Daily with Final Review.bat** imports staged Stream 04 SD events from `V3_SD_Import/STREAM03/<boot>` into `YYYYMMDD/XiaoV3YYYYMMDD`. The date is the local Auckland evening (noon-to-noon). Import requires the V3 boot marker, valid event metadata and WAV checks, and a same-boot clock anchor. Originals are left alone. Imported grades seed missing canonical sidecars only; canonical grades then take precedence. Repeat imports are idempotent.
- The recorder timeline shows AR4, V1 (XiaoSD), V2 (XiaoRT) and V3 separately. Previous/Next controls on the right go to the adjacent **rendered** night, not the adjacent calendar date. The installed archive was migrated as well as the generator; generated HTML, dates and manifests should not be checked into Git.
- Existing human-verified AR4/V1 dotted connectors are unchanged. This change does not draw connectors for V3 matches.

## Acoustic Match Review

- **Run Acoustic Match Review.bat** now offers AR4/V3, V1/V3 and V2/V3. The three families fit clocks separately; decisions are stored in the extended ledger. The legacy AR4/V1 calibration ledger is unchanged. V3 grade 3 remains eligible for manual comparison, not a verified detection; grades 1–2 can appear on the timeline without entering the acoustic candidate queue. Automatic timing and ranking never save a match.
- The date picker contains only nights with candidates under the existing pairing rules. The date list is discovered progressively from newest to oldest; older dates may appear after the page opens. Previous is on the left of the spectrograms, Next is on the right. Controls stop at the oldest/newest available dates. The recorder-pair filter narrows candidates within the chosen date, not the night list.
- Both spectrograms have time-aligned vertical guides at 0.25 s, with a stronger line each second. Restart the launcher to load the updated page if the old review server is still running.

## Pilot results and interpretation

- The initial field intake imported 26 V3 clips with their existing grades across four nights. A second pass on an isolated copy made no writes; previously graded clips did not re-enter review. The live update rebuilt the four affected nights, not the whole Daily Run.
- On co-located nights starting 30 November, V3 had 20 positive clips and AR4 had 14. Those are recording counts, not distinct calls or passes, and are not evidence that V3 outperforms AR4. The candidate sets (27 AR4/V3, 20 V1/V3 and 51 V2/V3 in the field check) overlap and are **possible** pairings, not accepted matches.
- A test-only match persisted in the extended ledger without changing the legacy ledger. The field date scan found 30 eligible nights. Browser JavaScript syntax and navigation bounds/gaps were checked. The cumulative patch replays to the exact installed contents for all 11 files after normalising line endings; changed Python sources compile.
- Next evaluation: isolate confirmed co-located coverage and use human-verified acoustic matches to group calls and compare V3 against AR4. Report clip-level precision separately from AR4-relative missed calls. Exclude off-site recordings and unknown recorder coverage from that comparison. AR4 is the comparison standard, not ground truth.
- Not included: automatic intake from the Stream Wi-Fi receiver, model training, verified site heatmaps, firmware changes or field configuration controls.

## Maintaining or reproducing the update

1. Use [the source patch](field-v3-and-review.patch) with a **scratch copy** of the operator's pre-update source; the patch paths are relative to the parent of `BatDailyTool`. The two new files must be absent. The fingerprint file defines the exact expected pre- and post-update source, with CRLF normalised to LF.
2. From that parent, run `git apply --check --whitespace=nowarn <patch>` before applying. If Windows line endings cause context mismatches, normalise only the scratch sources to LF and recheck. If fingerprints still differ, reconcile the diff against that specific installation; do not force it or overwrite newer work.
3. Exercise the standard launchers on fixtures: import twice, confirm copied grades and unchanged originals, check all four timeline lanes and navigation across a date gap, then test pair display, aligned guides and a test-only save/reload. Back up changed program files before future deployment and leave the live review and run locks alone while in use. Roll back program files from the matching local backup as needed; do not roll back or delete recordings or decision ledgers.
