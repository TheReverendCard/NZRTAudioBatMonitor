"""Build the stitched field review after BatDaily completes. All writes are report products."""
import argparse
from collections import defaultdict
from datetime import datetime, timezone
import hashlib
from html import escape
import json
import os
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile, TemporaryDirectory

HERE = Path(__file__).resolve().parent
BEGIN = "<!-- stitched-acoustic:start -->"
END = "<!-- stitched-acoustic:end -->"


def publish(path, content):
    data = content.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=path.parent, delete=False) as handle:
        tmp = Path(handle.name)
        try:
            handle.write(data)
        except BaseException:
            handle.close()
            tmp.unlink(missing_ok=True)
            raise
    try:
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def dump(value):
    return json.dumps(value, separators=(",", ":"), sort_keys=True, allow_nan=False)


def read(path, default):
    return json.loads(path.read_bytes()) if path.exists() else default


def stamp(path):
    try:
        info = path.stat()
        return info.st_size, info.st_mtime_ns
    except FileNotFoundError:
        return None


def inputs(root, tool):
    by_day = defaultdict(list)
    reviews = root / "Matched" / "Acoustic_Calibration"
    for name in ("anchor_reviews.json", "rt_pair_reviews.json"):
        for row in read(reviews / name, {}).get("history", []):
            by_day[row["day"]].append(row)
    ledger = root / "Daily_Run_Reports" / "Review_Status" / "ledger.json"
    for key, row in sorted(read(ledger, {}).get("files", {}).items()):
        day = key.replace("\\", "/").split("/")[0]
        by_day[day].append([key, row])
    dependencies = [*tool.glob("acoustic*.py"), tool / "daily_timeline.py",
                    tool / "config.json", root / "bat_config.json",
                    HERE / "stitched_geometry.py", Path(__file__)]
    return by_day, [(p.name, stamp(p)) for p in sorted(dependencies)]


def signature(root, day, seed, reviews):
    h = hashlib.sha256(dump([str(root), seed, reviews]).encode())
    for base, dirs, files in os.walk(root / day):
        dirs.sort()
        for name in sorted(files):
            p = Path(base, name)
            h.update(dump([str(p.relative_to(root)), stamp(p)]).encode())
            if name.lower().endswith(".rt.json"):
                # A transport WAV or receipt can become available after daily import.
                try:
                    raw = Path(read(p, {}).get("wav") or "")
                    if raw.is_absolute():
                        h.update(dump([stamp(raw), stamp(raw.with_suffix(".json"))]).encode())
                except (OSError, ValueError, TypeError):
                    pass
    return h.hexdigest()


def candidates(root, day, review):
    legacy = review.legacy.compute(root, day, scope="confirmed")
    for row in legacy["pairs"]:
        row.update(left_recorder="AR4", right_recorder="XiaoSD")
    rt = review.rt.compute(root, day, candidate_only=True)
    for row in rt["pairs"]:
        row.update(left_recorder=row["left"]["recorder"], right_recorder=row["right"]["recorder"])
    return legacy["pairs"] + rt["pairs"], list(dict.fromkeys(legacy.get("errors", []) + rt.get("issues", [])))


def build_night(root, day, review, ap, cache):
    from stitched_geometry import components, media, names, paired_peaks, place, stitch, tile
    rows, issues = candidates(root, day, review)
    nodes, edges, features, groups = {}, [], {}, []
    pending = unsure = 0
    for p in rows:
        decision = p["decision"]
        shift = p.get("saved_match_shift_seconds")
        if (decision == "unreviewed" or p.get("saved_decision_valid") is False
                or (decision == "match" and shift is None)):
            pending += 1
        elif decision == "unsure":
            unsure += 1
        elif decision == "match":
            a, b = (media(root, p, left) for left in (True, False))
            for item in (a, b):
                nodes[item[0]] = item
            edges.append((a[0], b[0], float(shift)))
    for group in components(edges):
        links = [e for e in edges if e[0] in group]
        try:
            starts, _ = place(group, links)
            origin = min(starts.values())
            ordered = sorted(group, key=lambda f: (starts[f], str(f)))
            anchor = min(ordered, key=lambda f: names.index(nodes[f][1]))
            utc = datetime.fromtimestamp(nodes[anchor][3] + origin - starts[anchor], timezone.utc)
            clips = []
            for path in ordered:
                duration = nodes[path][2]
                bands, _ = ap.get(path, cache)
                features[path] = ap.peaks(bands.sum(axis=0)) * ap.DT
                clips.append(dict(name=path.name, rec=nodes[path][1], d=round(duration, 5),
                                  t=round(starts[path]-origin, 5), img=tile(path, duration)))
            dots = set()
            for a, b, shift in links:
                paired = paired_peaks(features[a], features[b], shift, .020)
                if len(paired) >= 3:
                    dots.update(round((starts[a]+x+starts[b]+y)/2-origin, 5) for x, y in paired)
            dots = sorted(dots)
            run = None
            if dots:
                begin = dots[0]
                run = 0
                for i, t in enumerate(dots):
                    if i and t-dots[i-1] > 1:
                        begin = t
                    run = max(run, t-begin)
            g = dict(day=day, utc=utc.isoformat(timespec="milliseconds"), clips=clips,
                     dur=max(c["t"]+c["d"] for c in clips), dots=dots,
                     span=dots[-1]-dots[0] if dots else None, run=run)
            g["pieces"] = stitch(g)
            groups.append(g)
        except (OSError, ValueError, AssertionError, EOFError) as exc:
            issues.append(f"Could not draw {group[0].name}: {exc}")
    return dict(day=day, total=len(rows), pending=pending, unsure=unsure, groups=groups, issues=issues)


def short_date(day):
    return datetime.strptime(day, "%Y%m%d").strftime("%d %b %Y")


REVIEW_HELP = '<p>Copy the command for your night.  Press <kbd>Win + R</kbd>, paste, then press <kbd>Enter</kbd>.</p>'
REVIEW_SCRIPT = """<script>
document.currentScript.previousElementSibling.addEventListener('click', async (event) => {
    const button = event.target.closest('button[data-copy-review]');
    if (!button) return;
    const action = button.closest('[data-review-action]');
    const field = action.querySelector('input');
    const status = action.querySelector('[role="status"]');
    if (navigator.clipboard && navigator.clipboard.writeText) {
        try {
            await navigator.clipboard.writeText(field.value);
            status.textContent = 'Command copied.';
            return;
        } catch {
            // A local file can be denied clipboard access.
        }
    }
    action.querySelector('details').open = true;
    field.focus();
    field.select();
    status.textContent = 'Press Ctrl + C to copy the selected command.';
});
</script>"""


def review_action(night, launcher):
    day = night["day"]
    if not night["pending"]:
        return ""
    action = "Start review" if night["pending"] == night["total"] else "Resume review"
    date = short_date(day)
    command = escape(f'"{launcher}" --day {day}', quote=True)
    return (f'<div data-review-action>{action} for {date} '
            f'<button type="button" data-copy-review aria-label="Copy review command for {date}">Copy review command</button> '
            '<span role="status"></span><details><summary>Show command</summary>'
            f'<input type="text" readonly aria-label="Review command for {date}" value="{command}" '
            'style="width:100%;max-width:72ch"></details></div>')


def review_queue(nights, launcher):
    rows = []
    for n in nights:
        day = n["day"]
        count = len(n["groups"])
        if n.get("failed"):
            status = "Could not check this night"
        elif n["pending"]:
            status = f'{n["pending"]} of {n["total"]} candidate pairs awaiting review'
        elif n["total"]:
            status = f'All {n["total"]} candidate pairs reviewed'
        else:
            status = "No candidate pairs found"
        if n["unsure"]:
            status += f' ({n["unsure"]} marked unsure)'
        view = f'<a href="?night={day}">{count} aligned observation{"s" if count != 1 else ""}</a>' if count else ""
        issues = ""
        if n["issues"]:
            issues = "<details><summary>Source notes</summary><ul>" + "".join(
                f"<li>{escape(x)}</li>" for x in n["issues"]) + "</ul></details>"
        rows.append(f"<tr><th>{short_date(day)}</th><td>{status}{issues}</td><td>{view}</td><td>{review_action(n, launcher)}</td></tr>")
    return ('<section id="review"><h2>Acoustic review by recording night</h2>'
            '<p>Candidate pairs use the acoustic reviewer’s clock and grading rules.  '
            'Only accepted alignments enter the timeline.  After saving a review, the next daily run updates this page.</p>'
            + (REVIEW_HELP if any(n["pending"] for n in nights) else "")
            + '<table><thead><tr><th>Night starting</th><th>Review status</th><th>Timeline</th><th>Review</th></tr></thead><tbody>'
            + "".join(rows) + '</tbody></table></section>' + REVIEW_SCRIPT)


def dashboard(path, output, nights, launcher):
    if not path.is_file():
        return
    prefix = Path(os.path.relpath(output, path.parent)).as_posix() + "/"
    pending = [n for n in nights if n["pending"]]
    actions = "".join(review_action(n, launcher) for n in pending[:3])
    block = (BEGIN + '<nav aria-label="Acoustic timelines" style="margin:1em 0;padding:.75em;border:1px solid #aaa">'
             + f'<strong><a href="{prefix}index.html">Stitched acoustic timeline</a></strong>'
             + (f' &nbsp; {len(pending)} night(s) with candidate pairs awaiting review' + REVIEW_HELP + actions if actions else "")
             + f' &nbsp; <a href="{prefix}index.html#review">Review all nights</a></nav>' + REVIEW_SCRIPT + END)
    original = path.read_bytes().decode("utf-8")
    if BEGIN in original and END in original:
        result = re.sub(re.escape(BEGIN)+".*?"+re.escape(END), lambda _: block, original, count=1, flags=re.S)
    else:
        at = re.search(r"</h1\s*>|<body\b[^>]*>", original, re.I)
        heading = re.search(r"</h1\s*>", original, re.I)
        at = heading or at
        if not at:
            raise ValueError(f"Dashboard has no insertion point: {path}")
        result = original[:at.end()] + block + original[at.end():]
    publish(path, result)


def refresh(root, reports=None, days=None):
    root = Path(root).resolve()
    tool = root / "BatDailyTool"
    sys.path.insert(0, str(tool))
    import acoustic_review as review
    import acoustic_pairs as ap
    reports = Path(reports or root / "Daily_Run_Reports").resolve()
    output = reports / "Stitched_Acoustic"
    output.mkdir(parents=True, exist_ok=True)
    launcher = tool / "Run Acoustic Match Review.bat"
    if not launcher.is_file():
        raise FileNotFoundError(launcher)
    by_day, seed = inputs(root, tool)
    nights = []
    rebuilt = 0
    for day in sorted(days if days is not None else review.legacy.available_nights(root), reverse=True):
        if not re.fullmatch(r"[0-9]{8}", day):
            raise ValueError("Invalid recording night")
        entry = output / "cache" / (day + ".json")
        try:
            key = signature(root, day, seed, by_day[day])
            try:
                cached = read(entry, {})
            except (ValueError, OSError):
                cached = {}
            if cached.get("key") == key:
                night = cached["night"]
            else:
                print(f"  Acoustic timeline: checking {day}", flush=True)
                with TemporaryDirectory(dir=output) as tmp:
                    night = build_night(root, day, review, ap, Path(tmp))
                publish(entry, dump(dict(key=key, night=night)))
                rebuilt += 1
        except Exception as exc:
            print(f"  Acoustic timeline: {day} could not be checked: {exc}", flush=True)
            night = dict(day=day, total=0, pending=0, unsure=0, groups=[], issues=[str(exc)], failed=True)
        nights.append(night)
    groups = sorted((g for n in nights for g in n["groups"]), key=lambda g: g["utc"])
    template = (HERE / "stitched_view.html").read_text("utf-8")
    page = template.replace("__REVIEW_QUEUE__", review_queue(nights, launcher)).replace(
        "__CLIP_COUNT__", str(sum(len(g["clips"]) for g in groups))).replace(
        "__GROUP_DATA__", dump(groups).replace("<", "\\u003c"))
    publish(output / "index.html", page)
    for path in (reports / "index.html", reports / "Verified_Bat_Activity" / "index.html"):
        dashboard(path, output, nights, launcher)
    print(f"Stitched acoustic timeline: {len(groups)} observations, "
          f"{sum(n['pending'] > 0 for n in nights)} nights awaiting review, {rebuilt} nights rebuilt.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--reports", type=Path)
    parser.add_argument("--days", nargs="+")
    args = parser.parse_args()
    refresh(args.root, args.reports, args.days)
