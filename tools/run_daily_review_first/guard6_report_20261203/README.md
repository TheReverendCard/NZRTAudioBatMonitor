# V2 / GUARD-6 recogniser evaluation: 3 December 2026 NZDT

Installed in the Windows review-first workflow. The previous PASS-1 stage pinned the firmware to NZRT-J4-PASS-1 and silently excluded the deployed NZRT-J6-GUARD-6. Its old trial, history and rules are retained as historical evidence. Do not loosen their promotion gates to make newer records qualify. Daily now calls this separate **report-only** evaluation; it does not send recorder commands or enable filtering. Its normal invocation reuses the existing aggregate-only GitHub issue #45 reporting, with the same offline outbox. The initial local report was run without publishing.

Cohort: canonical XiaoRT receipts from 30 November onward, verified against GUARD-6 receiver receipts and the decoded original PCM digest; deduplicate saved recordings and preserve unknown/excluded counts. Read current human grades, with 1/2 noise, 3 possible, 4/5 bat. The pinned Audible Check rule runs on saved WAVs and caches by rule hash and PCM digest. The existing evolved-assist trigger controls which audio is available, so this cannot measure field recall or say how many clips would actually have been saved under another active rule.

| NZ evening | Confirmed clips kept | Noise rejected | Possible clips kept |
|---|---:|---:|---:|
| 30 November | 1/1 | 86/256 | 2/2 |
| 1 December | 9/9 | 84/163 | 1/1 |
| 2 December | 14/14 | 14/27 | 0/0 |
| Total | 24/24 | 184/446 (41.3%) | 3/3 |

Cold and warm isolated replays, then an installed local replay, agreed on all 473 unique graded recordings. No full Run Daily replay, live counterfactual, or recorder changes were made. Next check: on-device shadow evidence if supported by the deployed build, acoustic matches with AR4 during verified overlap and performance under comparable load before considering promotion.

## Source and rollback

Copy `guard6_report.py` into `BatDailyTool/RT_First_Pass/` and apply `daily-entry.patch` against the **post-V3 field source** in an isolated workspace, not the original 23 November ZIP. Requires the existing `rt_trial.py`, `audible.py` and Daily Python installation. From the parent of BatDailyTool, use `git apply --check daily-entry.patch` (normalise a scratch copy to LF if needed). Pre-update runner byte SHA-256 is `7cf64abcb00da1b7cef7182d3fb0de16cb324654bbcecbc25601bcafed828bc9`. Installed runner SHA-256 is `78b6a2b234c3c849429f2ae46e95d6613d95b8b0383e4be8e2ebd1d6728ea5f3`. Restore the backed-up runner and report pages from the matching Guard6_report local backup if rollback is needed; do not change source audio, grades or the recorder. The current local report is `Daily_Run_Reports/RT_First_Pass/index.html`.
