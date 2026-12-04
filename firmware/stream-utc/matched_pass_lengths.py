"""Summarise recording windows and coincident pulses in accepted BatDaily alignments."""
import argparse
import csv
import hashlib
import json
from collections import defaultdict
from datetime import datetime, timezone
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

import numpy as np


def media(root, pair, left):
    side = pair.get("left" if left else "right", {})
    source = pair["bmp" if left else "wav"]
    path = Path(side.get("media", root / source))
    return (path, pair["left_recorder" if left else "right_recorder"],
            float(pair["bmp_seconds" if left else "wav_seconds"]),
            float(pair["bmp_start" if left else "wav_start"]), side.get("media_sha256"))


def components(edges):
    adj = defaultdict(set)
    for a, b, _ in edges:
        adj[a].add(b)
        adj[b].add(a)
    todo = set(adj)
    while todo:
        stack = [min(todo)]
        group = set(stack)
        while stack:
            new = adj[stack.pop()] - group
            group.update(new)
            stack.extend(new)
        todo -= group
        yield sorted(group)


def place(nodes, edges):
    # Right clip zero is 'shift' seconds from left clip zero in the review UI.
    ids = {path: i for i, path in enumerate(nodes)}
    matrix = np.zeros((len(edges) + 1, len(nodes)))
    target = np.zeros(len(edges) + 1)
    matrix[0, 0] = 1
    for i, (a, b, shift) in enumerate(edges, 1):
        matrix[i, ids[b]], matrix[i, ids[a]], target[i] = 1, -1, shift
    starts = np.linalg.lstsq(matrix, target, rcond=None)[0]
    residual = np.abs(matrix @ starts - target).max()
    return dict(zip(nodes, starts)), residual


def paired_peaks(a, b, shift, tolerance):
    # The peak detector separates onsets by >=44 ms in each recording.
    # Below half that spacing each eligible nearest neighbour is unique.
    result = []
    for x in a:
        j = np.searchsorted(b, x - shift)
        choices = b[max(0, j - 1):j + 1]
        if len(choices):
            y = min(choices, key=lambda v: abs(v + shift - x))
            if abs(y + shift - x) <= tolerance:
                result.append((x, y))
    return result


def summarise(root, reports, cache, pairs_module):
    rows = []
    for report in reports:
        data = json.loads(report.read_text(encoding="utf-8-sig"))
        clips, edges, pulse_cache, hashes = {}, [], {}, {}
        for p in data["pairs"]:
            if p["decision"] != "match" or p.get("saved_decision_valid") is False:
                continue
            left, right = (media(root, p, side) for side in (True, False))
            for entry in (left, right):
                path = entry[0]
                if path not in pulse_cache:
                    bands, _ = pairs_module.get(path, cache)
                    pulse_cache[path] = pairs_module.peaks(bands.sum(axis=0)) * pairs_module.DT
                if entry[4]:
                    if path not in hashes:
                        hashes[path] = hashlib.sha256(path.read_bytes()).hexdigest()
                    if hashes[path] != entry[4]:
                        raise ValueError(f"Reviewed media changed: {path}")
                clips[path] = entry
            edges.append((left[0], right[0], float(p["saved_match_shift_seconds"])))
        for group in components(edges):
            links = [e for e in edges if e[0] in group]
            starts, residual = place(group, links)
            first = min(starts.values())
            last = max(starts[k] + clips[k][2] for k in group)
            ref = min(group, key=lambda k: (["V3", "RT", "XiaoSD", "AR4"].index(clips[k][1]), starts[k]))
            epoch = clips[ref][3] + first - starts[ref]
            stamp = datetime.fromtimestamp(epoch, timezone.utc)
            row = dict(night=data["day"], approximate_start_utc=stamp.isoformat(timespec="milliseconds"),
                       time_reference=clips[ref][1], accepted_pairs=len(links), recordings=len(group),
                       recorders=" / ".join(sorted({clips[k][1] for k in group})),
                       recording_span_s=round(last-first, 3), max_alignment_residual_s=round(residual, 3))
            v3 = [starts[k] for k in group if clips[k][1] == "V3"]
            for tol in (.008, .020):
                times = []
                for a, b, shift in links:
                    joint = paired_peaks(pulse_cache[a], pulse_cache[b], shift, tol)
                    if len(joint) >= 3:
                        times.extend((starts[a] + x + starts[b] + y) / 2 for x, y in joint)
                suffix = str(round(tol * 1000)) + "ms"
                row["pulse_span_s_" + suffix] = round(max(times)-min(times), 3) if times else ""
                if tol == .020:
                    ordered = np.sort(times)
                    gaps = np.diff(ordered)
                    row["largest_gap_between_matched_peaks_s"] = round(max(gaps), 3) if times else ""
                    runs = np.split(ordered, np.where(gaps > 1.0)[0] + 1) if times else []
                    row["longest_pulse_run_with_1s_gap_rule_s"] = round(max(run[-1]-run[0] for run in runs), 3) if runs else ""
                    row["earliest_pulse_from_first_v3_start_s"] = round(min(times)-min(v3), 3) if times and v3 else ""
                    row["latest_pulse_from_first_v3_start_s"] = round(max(times)-min(v3), 3) if times and v3 else ""
            row["files"] = " | ".join(k.name for k in sorted(group,key=starts.get))
            rows.append(row)
    return sorted(rows, key=lambda r: (r["night"], r["approximate_start_utc"]))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("bat_root", type=Path)
    p.add_argument("output_csv", type=Path)
    args = p.parse_args()
    root = args.bat_root.resolve()
    sys.path.insert(0, str(root / "BatDailyTool"))
    import acoustic_pairs
    reports = sorted((root / "Matched/Acoustic_Calibration").glob("*_all_recorders_suggestions.json"))
    with TemporaryDirectory() as tmp:
        rows = summarise(root, reports, Path(tmp), acoustic_pairs)
    if not rows:
        p.error("No accepted matches in the available nightly reports")
    with args.output_csv.open("w", newline="", encoding="utf-8-sig") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(f"{len(rows)} matched groups from {len(reports)} night reports.")


if __name__ == "__main__":
    main()
