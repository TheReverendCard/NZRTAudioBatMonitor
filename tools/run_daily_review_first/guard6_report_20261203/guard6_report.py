"""Read-only Audible Check replay for deployed V2/GUARD-6 recordings."""
import argparse
import hashlib
import json
import re
import sqlite3
import wave
from collections import Counter, defaultdict
from datetime import datetime, timedelta
from pathlib import Path

import rt_trial as legacy
from audible import replay

BUILD = 'NZRT-J6-GUARD-6'
FIRST_NIGHT = '20261130'
LABELS = {1: 'noise', 2: 'noise', 3: 'possible', 4: 'bat', 5: 'bat'}


def objects(path):
    value = legacy.read(path, {})
    if not isinstance(value, dict):
        raise ValueError('expected metadata object')
    return value


def checked_recording(receipt, backup, night):
    info = objects(receipt)
    if info.get('device', '').lower() != legacy.DEVICE:
        return None, 'different_device'
    name = receipt.name[:-8]
    raw = Path(info['wav']).with_suffix('.json')
    if not raw.is_file():
        raw = backup / 'RT_Clips' / legacy.DEVICE / name[:8] / (name + '.json')
    meta = objects(raw)
    if meta.get('firmware') != BUILD:
        return None, 'other_build' if meta.get('firmware') else 'unknown_build'
    eid = info['rt_event_id'].upper()
    actual_id = f"{str(meta.get('session')).upper()}:{meta.get('run')}:{meta.get('seq')}"
    digest = info.get('pcm_sha256', '')
    if (not re.fullmatch('[0-9a-f]{64}', digest) or actual_id != eid
            or meta.get('device_id', '').lower() != legacy.DEVICE
            or meta.get('capture_valid') is not True
            or meta.get('samples') != 384000 or meta.get('sample_rate') != 192000
            or meta.get('pcm_sha256') != digest or meta.get('utc_start') != info['utc_start']):
        return None, 'receipt_conflict'
    local = datetime.fromtimestamp(info['utc_start'], legacy.NZ)
    if (local - timedelta(hours=12)).strftime('%Y%m%d') != night:
        return None, 'night_conflict'
    if 8 <= local.hour < 18 or meta.get('label') == 'equipment_test':
        return None, 'daytime_or_test'
    return (eid, digest, name, meta.get('first_pass', 'unknown')), None


def verified_audio(wav, digest):
    with wave.open(str(wav), 'rb') as stream:
        if (stream.getnchannels(), stream.getsampwidth(), stream.getframerate(),
                stream.getnframes(), stream.getcomptype()) != (1, 2, 192000, 384000, 'NONE'):
            raise ValueError('unexpected WAV format')
        pcm = stream.readframes(384000)
    if len(pcm) != 768000 or hashlib.sha256(pcm).hexdigest() != digest:
        raise ValueError('WAV PCM does not match the receiver receipt')


def evaluate(root, db, grade_of):
    cfg = objects(root / 'bat_config.json').get('receiver', {})
    backup = root / Path(cfg.get('backup_root') or 'WiFi_Backup')
    fingerprint = hashlib.sha256(Path(replay.__code__.co_filename).read_bytes()).hexdigest()
    db.execute('CREATE TABLE IF NOT EXISTS audible (rule TEXT, pcm TEXT, hit INTEGER, PRIMARY KEY(rule, pcm))')
    exclusions, totals, modes = Counter(), Counter(), Counter()
    nights = defaultdict(Counter)
    decisions, seen_ids, seen_pcm = {}, {}, set()
    for receipt in sorted(root.glob('[0-9]' * 8 + '/XiaoRT*/*.rt.json')):
        night = receipt.parent.parent.name
        if night < FIRST_NIGHT:
            continue
        try:
            record, reason = checked_recording(receipt, backup, night)
        except (ValueError, TypeError, KeyError, AttributeError, OSError, OverflowError):
            record, reason = None, 'unreadable_receipt'
        if reason:
            exclusions[reason] += 1
            continue
        eid, digest, name, mode = record
        grade = grade_of(receipt.with_name(name + '.bmp.data'))
        wav = receipt.with_name(name + '.wav')
        identity = (digest, grade, night, mode)
        if eid in seen_ids:
            if seen_ids[eid] != identity:
                raise ValueError('Conflicting canonical receipts for ' + eid)
            exclusions['duplicate_event'] += 1
            continue
        seen_ids[eid] = identity
        entry = dict(night=night, grade=grade, active_first_pass=mode, pcm_sha256=digest,
                     wav=str(wav.relative_to(root)), audible=None)
        label = LABELS.get(grade)
        if not label:
            exclusions['ungraded'] += 1
            continue
        try:
            verified_audio(wav, digest)
            if digest in seen_pcm:
                exclusions['duplicate_pcm'] += 1
                continue
            rec = db.execute('SELECT hit FROM audible WHERE rule=? AND pcm=?', (fingerprint, digest)).fetchone()
            hit = bool(rec[0]) if rec else bool(replay(wav)['audible_check'])
        except (OSError, ValueError, wave.Error, EOFError):
            exclusions['unverified_or_unreadable_wav'] += 1
            continue
        if rec is None:
            db.execute('INSERT INTO audible VALUES (?, ?, ?)', (fingerprint, digest, int(hit)))
        seen_pcm.add(digest)
        entry['audible'] = hit
        decisions[eid] = entry
        key = label + ('_kept' if hit else '_suppressed')
        totals[key] += 1
        nights[night][key] += 1
        modes[mode] += 1
    return dict(firmware=BUILD, first_night=FIRST_NIGHT, rule='audible', rule_sha256=fingerprint,
                promotion='report only; no recorder changes', modes=dict(modes), totals=dict(totals),
                nights={night: dict(counts) for night, counts in sorted(nights.items())},
                excluded=dict(exclusions)), decisions


def summary(report):
    def line(c):
        def pair(label):
            return c.get(label + '_kept', 0), c.get(label + '_suppressed', 0)
        b, bm = pair('bat')
        n, nr = pair('noise')
        p, pm = pair('possible')
        rate = f' ({nr/(n+nr):.1%})' if n+nr else ''
        return f'Bat clips kept: {b}/{b+bm}; noise clips rejected: {nr}/{n+nr}{rate}; possible clips kept: {p}/{p+pm}.'
    return '\n'.join([
        f"V2 GUARD-6 Audible Check | {report['date']} NZ",
        'Mode: saved-WAV replay only. No recorder controls sent; no promotion.',
        f"Firmware: {BUILD}; cohort starts {FIRST_NIGHT}.",
        line(report['totals']), 'By NZ evening:',
        *(f"- {n}: {line(c)}" for n, c in report['nights'].items()),
        'Recording profiles: ' + json.dumps(report['modes'], sort_keys=True),
        'Not scored: ' + json.dumps(report['excluded'], sort_keys=True),
        'Grades 1/2 are noise, 3 possible, 4/5 bat. Each verified WAV is counted once.',
        'Only clips saved by the deployed trigger are available. This is not live shadow evidence, AR4 pass recall or a measured reduction in field triggers.',
    ])


def run(root, home, publish=False, add_daily_link=False):
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from review_unreviewed_queue import human_grade
    home.mkdir(parents=True, exist_ok=True)
    with sqlite3.connect(home / 'guard6_cache.sqlite') as db:
        report, decisions = evaluate(root, db, human_grade)
    date = datetime.now(legacy.NZ).date().isoformat()
    report['date'] = date
    body = summary(report)
    encoded = json.dumps(report, indent=2, sort_keys=True)
    revision = hashlib.sha256(encoded.encode('utf8')).hexdigest()[:20]
    legacy.atomic(home / 'guard6_history' / date / (revision + '.json'), encoded)
    legacy.atomic(home / 'guard6_latest.json', encoded)
    legacy.atomic(home / 'guard6_recordings.json', json.dumps(decisions, indent=2))
    legacy.atomic(home / 'latest.md', body + '\n')
    status = 'Local report only.'
    if publish:
        public = '<!-- bat-daily-pass1 ' + legacy.DEVICE + ' ' + date + ' -->\n' + body
        pending = home / 'outbox' / (date + '.md')
        previous = home / 'published' / (date + '.md')
        if not previous.exists() or previous.read_text(encoding='utf8') != public:
            legacy.atomic(pending, public)
        elif pending.exists():
            pending.unlink()
        try:
            legacy.sync(home)
            status = 'GitHub daily reports synchronized to issue #45.'
        except (OSError, ValueError, KeyError, legacy.subprocess.SubprocessError):
            status = 'GitHub pending; Bat Daily will retry.'
        legacy.atomic(home / 'github_status.txt', status + '\n')
    links = '<p><a href="guard6_latest.json">Summary data</a> | <a href="guard6_recordings.json">Recording decisions</a> | <a href="https://github.com/' + legacy.REPO + '/issues/45">Firmware tracker</a></p>'
    legacy.atomic(home / 'index.html', '<!doctype html><meta charset="utf-8"><title>V2 GUARD-6 trial</title><h1>V2 GUARD-6 trial</h1>' + links + '<pre style="white-space:pre-wrap">' + legacy.html.escape(body+'\n'+status) + '</pre>')
    if add_daily_link:
        page = home.parent / 'index.html'
        anchor = '<h1>Daily processing status</h1>'
        if page.is_file():
            source = page.read_text(encoding='utf-8-sig')
            if anchor in source and 'href="RT_First_Pass/index.html"' not in source:
                legacy.atomic(page, source.replace(anchor, anchor + '<p><a href="RT_First_Pass/index.html">V2 GUARD-6 recogniser evaluation</a></p>', 1))
    print(body, flush=True)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--publish', action='store_true')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if args.publish and args.output:
        parser.error('--publish requires the normal Daily report directory')
    root = args.root.resolve()
    home = args.output or root / 'Daily_Run_Reports' / 'RT_First_Pass'
    try:
        run(root, home, args.publish, add_daily_link=args.output is None)
    except Exception:
        import traceback
        legacy.atomic(home / 'guard6_last_error.txt', traceback.format_exc())
        raise
