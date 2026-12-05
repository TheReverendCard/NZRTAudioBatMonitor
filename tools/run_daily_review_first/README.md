# Bat Daily review-first update

## 5 December 2026 dashboard update

The [stitched acoustic timeline installer and notes](stitched_acoustic/README.md) add aligned recorder tracks and dated Acoustic Review commands to the daily summary and verified activity pages.  Select **Copy review command** beside the night, press **Win + R**, paste, and press **Enter**.  Use the standalone installer on the monitoring PC to preserve later field updates to its installed runner.

## 3 December 2026: V2 recogniser evaluation

The [GUARD-6 replay handoff](guard6_report_20261203/README.md) documents the installed report-only evaluation and initial Audible Check results. The old PASS-1 promotion report does not evaluate GUARD-6.

## 3 December 2026 field update

See the [V3 and Acoustic Review handoff](field_v3_review_20261203/README.md) for the installed source patch, verification results and follow-up evaluation. The 23 November installer below does not contain this field update.

## 23 November 2026 cumulative Windows installer

Use [BatDaily_Full_Session_Review.zip](rt_import_update/BatDaily_Full_Session_Review.zip) for the field installation.  Extract the ZIP and run `Install_Full_Daily_Review.bat` after the current daily run finishes.  The installer supports the inspected installation both before and after the earlier RT update.

| Change | Installer behaviour |
| --- | --- |
| RT receiver intake | Reuses the archive receipt index, verifies duplicate content and builds a lossless log pack per device and NZ date. |
| Daily FastAviaNZ review | Opens all eligible recordings in one session.  Closing early saves reconciled grades and leaves the rest queued.  Standalone catch-up defaults to 150. |
| WAV and shared-band BMP feature caching | Planned.  These training stages still extract features when they retrain. |

The cumulative ZIP has SHA-256 `3e0ccdf24306b363f677b2e137cc30a73c58b2b0d3ce36a8e27c67c2110b1fd1`.  See the [RT intake replay measurements](rt_import_update/README.md) and [625-recording review and resume checks](rt_import_update/FULL_SESSION_REVIEW.md).

Version 2.0.4 adds daily BMP and WAV recall and false alarm plots to the v2 field performance page. All available scored nights display by default. Select the most recent 14 or 30 nights to narrow the view. Nightly metrics with too few labeled files remain blank, and hover points for exact metrics and reviewed counts. The weekly charts and nightly comparison table remain available. Run Daily refreshes these plots from saved model predictions and current review labels.

Version 2.0.3 fixes the stop after “Experimental AviaNZ review ... issues.”  Individual experimental discrepancies remain in Experimental_Review/issues.csv and appear as a warning on the daily status page.  A completed grade-to-plot audit, experimental reconciliation, and receipt publication now have separate checkpoints.  An RT log or manual clock change queues timeline work without regenerating recorder workbooks or experimental results.  On Windows the daily status and verified activity pages open after publication.  A reporting exception still exits with an error and opens the available reports with a failure notice on the daily status page.

When upgrading a stopped v2.0.2 run, the runner checks the failed timeline run, zero-mismatch audit and output timestamps before accepting existing timeline, acoustic and experimental products.  Dates without matching evidence are rebuilt.  Existing pending model work continues through the normal scoring checks.  A regression run reproduced the v2.0.2 traceback with eight experimental input errors, upgraded the failed installation, and published both reports without replaying its audited timeline or recorder summaries.  The errors remained visible on the status page and in issues.csv.  The test substituted the GUI and model predictions.

Version 2.0.2 upgrades v2 and v2.0.1 directly.  Finish the active run before installing.  Both Run Daily windows pause after success or failure so the results can be copied.  Unattended callers can set BAT_DAILY_NO_PAUSE=1.

This release includes the v2.0.1 Windows startup repair for the optional v1.2 checkpoint.  If the old checkpoint cannot be read, the runner reports it and continues with existing task state and per-day receipts.  The first inventory of previously uncatalogued folders may take longer.

Release candidate for the BatDailyTool installation supplied on 11 November 2026.  Both Run Daily launchers use the same Python entry point.

## Install and run

1. Extract this package into a separate folder and close any running Daily or FastAviaNZ session.
2. Run **Install Review First.bat**.  It uses the existing Python in Documents/Bat/BatDailyTool.  The installer checks the local source before it writes and keeps the original program files under Program_Backups/review_first_v1.
3. Run **Run Daily with Final Review.bat** in BatDailyTool.  Operator defaults to **Auto** and Reviewer to **Jesse Card - Untrained**.  The original recording is updated through the existing grade reconciliation and conflict checks.
4. **Daily Timing and Quarantine.bat** in the extracted folder shows the last five runs.  Time to first review launch ends when Bat Daily calls the GUI launcher.  Qt and AviaNZ startup occur inside the review stage.  Nested timings overlap.  Total elapsed includes the time spent grading.
5. **Restore Previous Daily.bat** restores the original program files.  The source-only rollback leaves recordings, grades, machine snapshots and reports in place.

## Daily sequence

- Check the recorder folders, known External Data sites and the receiver's Clips, RT_Clips and RT inputs.  Store directory membership in SQLite.  On ordinary repeats the discovery step checks directory timestamps and lists members only for changed directories.  The old global plan, seal and duplicate review walkthrough are out of the daily path.
- Reuse the v1.2 recording inventory when it has a successful seal for this installation.  Without it, completed per-day receipts can seed known inputs.  Uncatalogued inputs need an initial inventory.  On the first run current recordings get a review window before historical initialization when there is current work to review.
- Prepare changed WAVs and BMPs, classify through the installed isolated control CLI, retain machine snapshots, then open the bounded FastAviaNZ queue.  A missing historical comparison needed for a queued recording is reconstructed from a separate BMP copy.  Its origin is recorded as reconstructed.  Reviewed originals and immutable existing snapshots keep their provenance.
- Run archive exports, affected nightly summaries, acoustic matching, recorder timelines, review-to-plot audit, cumulative reports, verified activity exports and model work after review.  Only today's Auckland collection folders are provisioned, including on repeat runs.  The verified Shed calendar advances daily and shows the most recent evening first.  Blank dates have unknown coverage.  Model input selection uses changed canonical nights and the saved eligible file list.  The latest prior night containing indexed Shed recordings is checked even when discovery reports no new files.  Scoring succeeds only after the prediction CSV covers every eligible unique recording with the applicable BMP or WAV models.  A same-input rerun reuses the recorded result.  A grade-only change refreshes labels and reports.
- Both sides of an automatic AR4/XiaoSD comparison need human grade 4 or 5.  Existing per-recording features and per-pair scores remain reusable.  Independent eligible AR4 comparisons can use two workers.  Saved manual pairs take precedence at every grade.  The report displays their saved shifts, flags changed source bytes, and excludes rejected or undecided pairs from automatic ranking.  Ledger dates are republished on upgrade.  Daily processing skips the legacy harmonic workflow.
- Successful new control batches release their temporary input copies.  Failed batch diagnostics remain available.  The dashboard, model runner and reviewer use separate source identities for Shed, South and Other.  Quarantine records identify the source path, input signature and failure reason.  A changed recording or sidecar can become eligible again.  The original media stays at its existing path.

## Checkpoints and historical edits

State and timings live in Daily_Run_Reports/Daily_Integration/daily_tasks.sqlite.  Directory membership and pending work commit together.  Completed preparation, receiver imports, review sync, per-night processing and successful model stages are recorded progressively.  A changed date can rebuild its timeline as a unit to preserve within-night event relationships.  The workbook and dashboard still assemble whole-project summaries.  Cached facts supply historical rows and media hashes.

For an in-place edit by another program that preserves a historical folder's directory timestamp, run `Run Daily with Final Review.bat --day YYYYMMDD`.  Normal FastAviaNZ grading through the daily queue schedules reconciliation directly.  `--full-rescan` checks all expected input memberships explicitly.  Existing inspection, deep-verification and recovery tools remain available independently.  An already active Daily lock still takes precedence.

## Verification and limits

The patch was applied to an extracted copy of the supplied installation and rolled back against the original files.  Tests exercised a late historical arrival, nested external intake, unchanged directory checks, quarantine, saved work across reopen, and stable queue-generated sidecars.  Integration fixtures exercised canonical AR4 and XiaoSD media, a late historical Wi-Fi SD recording, receipt-validated 192 kHz RT audio, a separate Other-site AR4 recording, an unreadable BMP, grade sync, FLAC, timelines, grade-to-plot auditing, report inventory, dashboard generation and an unchanged repeat.  The tests used stand-ins at the model inference and interactive GUI boundaries.  Windows Qt rendering, the installed recogniser runtimes and real field timings require the owner's machine.

The delivered ZIP contains update code and documentation only.  The supplied ZIP's virtual environment is approximately 282 MB uncompressed.  The program backups also contain duplicate example images and the old diagnostic run contains a copy of the sample BMP.  Those directories are outside routine discovery.  Existing backups, diagnostics, evidence archives and historical harmonic files are retained.
