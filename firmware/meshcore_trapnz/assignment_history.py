#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline, append-only station assignments.  Run beside bat_receiver.py.

Use a new private SQLite file on local storage on the NAS.  Never use the
notification database or a network share.  Keep this file backed up.  Examples
(use your own confirmed identifiers and UTC observation boundaries):

  python assignment_history.py line.db init
  python assignment_history.py line.db add A01 trap trap1 2027-01-01T00:00:00Z
  python assignment_history.py line.db replace A01 trap trap1 2027-01-02T00:00:00Z trap2
  python assignment_history.py line.db move A01 trap trap2 2027-01-03T00:00:00Z B01
  python assignment_history.py line.db retire B01 trap trap2 2027-01-04T00:00:00Z
  python assignment_history.py line.db history --place A01
  python assignment_history.py line.db history --station trap1 --at 2027-01-01T11:00:00Z

Use replace after confirming an R1 replacement and receiver approval.  This
ledger never enrols equipment, changes permissions or edits notifications.
Moves assume an instantaneous handover at a known time.  Hold uncertain or
in-transit observations for review.  Match delayed events by station AND
capture UTC.  Intervals include the start and exclude the end.  An empty
lookup is unassigned.  A retired or replaced station ID cannot be reused.
"""
import argparse
from contextlib import closing
from datetime import datetime
import json
import os
from pathlib import Path
import sqlite3
import sys

from bat_receiver import ID

APP = 0x52314131
ROLES = ('bat', 'trap', 'tank')


def init(path):
    os.close(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600))
    with closing(sqlite3.connect(path)) as db:
        db.executescript(f"""
        BEGIN IMMEDIATE;
        CREATE TABLE changes(
            place TEXT NOT NULL COLLATE NOCASE, stamp TEXT NOT NULL, role TEXT NOT NULL,
            station TEXT COLLATE NOCASE, previous TEXT, action TEXT NOT NULL, peer TEXT,
            PRIMARY KEY(place, stamp));
        CREATE INDEX station_history ON changes(station, stamp);
        CREATE TRIGGER no_edits BEFORE UPDATE ON changes
            BEGIN SELECT RAISE(ABORT, 'Append only'); END;
        CREATE TRIGGER no_deletes BEFORE DELETE ON changes
            BEGIN SELECT RAISE(ABORT, 'Append only'); END;
        PRAGMA application_id={APP};
        COMMIT;
        """)


def _open(path, mode):
    db = sqlite3.connect(Path(path).resolve().as_uri() + '?mode=' + mode, uri=True)
    if db.execute('PRAGMA application_id').fetchone()[0] != APP:
        db.close()
        raise ValueError('Expected an R1 assignment ledger')
    return db


def _utc(value):
    parsed = datetime.strptime(value, '%Y-%m-%dT%H:%M:%SZ')
    if parsed.isoformat() + 'Z' != value:
        raise ValueError('Use YYYY-MM-DDTHH:MM:SSZ')


def change(path, action, place, role, station, stamp, other=None):
    """Append one assignment change.  An exact replay returns False."""
    _utc(stamp)
    if role not in ROLES or action not in ('add', 'replace', 'move', 'retire'):
        raise ValueError('Invalid role or action')
    if (action in ('move', 'replace')) != (other is not None):
        raise ValueError('Specify a destination only for move or a new ID for replace')
    labels = (place, station) if other is None else (place, station, other)
    for label in labels:
        if not isinstance(label, str) or not ID.fullmatch(label):
            raise ValueError('Invalid location or station identifier')
    if action == 'move' and place.lower() == other.lower():
        raise ValueError('Choose a different destination')
    previous = None if action == 'add' else station
    current = station if action == 'add' else other if action == 'replace' else None
    rows = [(place, stamp, role, current, previous, action, other)]
    if action == 'move':
        rows.append((other, stamp, role, station, None, 'arrival', place))
    with closing(_open(path, 'rw')) as db, db:
        db.execute('PRAGMA synchronous=FULL')
        db.execute('BEGIN IMMEDIATE')
        if all(db.execute('SELECT * FROM changes WHERE place=? AND stamp=?', row[:2]).fetchone()
               == row for row in rows):
            return False
        for location, _, _, _, expected, _, _ in rows:
            last = db.execute('SELECT place,stamp,role,station FROM changes WHERE place=? '
                              'ORDER BY stamp DESC LIMIT 1', (location,)).fetchone()
            if last and (location != last[0] or stamp <= last[1] or role != last[2]):
                raise ValueError('Location spelling, role or effective time conflicts with history')
            if (last[3] if last else None) != expected:
                raise ValueError('Check the current station and destination availability')
        if current and db.execute('SELECT 1 FROM changes WHERE station=?', (current,)).fetchone():
            raise ValueError('Station already used.  Move active equipment or use a new ID')
        db.executemany('INSERT INTO changes VALUES (?,?,?,?,?,?,?)', rows)
    return True


def history(path, *, place=None, station=None, at=None):
    if at is not None:
        _utc(at)
    for label in (place, station):
        if label is not None and not ID.fullmatch(label):
            raise ValueError('Invalid location or station identifier')
    # Include vacancy markers before calculating the next boundary.
    sql = """
        WITH periods AS (
            SELECT place,role,station,stamp AS start_utc,
                   LEAD(stamp) OVER (PARTITION BY place ORDER BY stamp) AS end_utc
            FROM changes
        )
        SELECT * FROM periods WHERE station IS NOT NULL
          AND (:place IS NULL OR place COLLATE BINARY=:place)
          AND (:station IS NULL OR station COLLATE BINARY=:station)
          AND (:at IS NULL OR (start_utc<=:at AND (end_utc IS NULL OR :at<end_utc)))
        ORDER BY start_utc,place
    """
    with closing(_open(path, 'ro')) as db:
        db.row_factory = sqlite3.Row
        return [dict(row) for row in db.execute(sql, dict(place=place, station=station, at=at))]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('database', type=Path)
    commands = parser.add_subparsers(dest='action', required=True)
    commands.add_parser('init')
    for op in ('add', 'replace', 'move', 'retire'):
        command = commands.add_parser(op)
        command.add_argument('place')
        command.add_argument('role', choices=ROLES)
        command.add_argument('station')
        command.add_argument('stamp', metavar='UTC')
        if op in ('replace', 'move'):
            command.add_argument('other', metavar='NEW_ID' if op == 'replace' else 'DESTINATION')
    query = commands.add_parser('history')
    for name in ('place', 'station', 'at'):
        query.add_argument('--' + name)
    args = vars(parser.parse_args())
    path = args.pop('database')
    if args['action'] == 'init':
        init(path)
        print('Created empty assignment ledger')
    elif args['action'] == 'history':
        args.pop('action')
        print(json.dumps(history(path, **args), indent=2))
    else:
        print('Recorded' if change(path, **args) else 'Already recorded')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, sqlite3.Error) as exc:
        sys.exit(str(exc))
