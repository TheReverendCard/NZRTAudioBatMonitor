# Stitched acoustic timeline in BatDaily

Extract the ZIP and open **Install Stitched Timeline.cmd**.  The installer uses the existing BatDaily environment and Acoustic Match Review installation.  It adds one reporting step to the installed daily runner and builds the report immediately.  The first build works through the recording archive.  Subsequent runs reuse the report data for unchanged nights.

After **Run Daily with Final Review**, open **Stitched acoustic timeline** on the daily summary or the verified bat activity dashboard.  The newest matched night opens first.  Select an observation to inspect its source tracks.  **Review all nights** opens the dated queue.  A recording night is labelled by its start date, even when the displayed observation occurred after midnight Auckland time.

The summary shows up to three pending nights, newest first.  **Run Acoustic Review** means the reviewer has candidate pairs with no current decisions.  **Continue Acoustic Review** means some candidates already have saved decisions.  Both actions open the existing interactive Windows reviewer for that night.  If the browser downloads the launcher, open the downloaded file on the monitoring PC.  Opening the reviewer alone does not clear the prompt.  Rejected pairs count as reviewed and a saved unsure decision is shown separately.  A changed match that fails source verification goes back to the pending count.  A night with no eligible candidate pairs gets no prompt.  Save decisions in Acoustic Review and rerun the daily to refresh the timeline.

Only human-accepted, source-validated alignments contribute clips.  Each pass has separate recorder tracks and a combined coverage track.  Shared peak markers represent timing coincidences in the available sources.  The media and review decisions stay intact.  Report generation and visual playback take place on the PC.  The reporting step runs independently of overnight recording, clip uploads and receiver startup.

## Interpreting early calls

In the 4 December comparison around 04:24, the AR4 captured earlier activity than the DIY units.  Extending V3 pre-trigger history would move the retained file boundary if V3 had already sampled those calls.  The existing clips cannot establish that it did, or distinguish microphone response, placement and trigger sensitivity.  Treat the earlier pulses as a detection comparison.  Simultaneous continuous reference audio from the DIY input would allow its recogniser to be replayed on the lead-in.

## Installation and outputs

The standalone installer preserves the installed daily runner and its other integrations.  It adds a hook immediately before the normal report-opening call and saves the previous runner as `review_first_daily.py.before-stitched`.  Reinstalling the same version is safe.  The reporting files live in `BatDailyTool/stitched_acoustic`.  The timeline, launchers and per-night cache live in `Daily_Run_Reports/Stitched_Acoustic`.  The report reuses the installed acoustic pairing engines and their default confirmed scope, including their retained saved pairs.  Input signatures cover nightly files, human grading and acoustic decision ledgers, RT media receipts and relevant code and configuration.

For a nonstandard recording root, run `"Install Stitched Timeline.cmd" --root "D:\Bat"`.  Use `--install-only` to defer the first build until the next daily.  A failed night is labelled on the report so that other nights remain accessible.  The local report worker has no network requirement.
