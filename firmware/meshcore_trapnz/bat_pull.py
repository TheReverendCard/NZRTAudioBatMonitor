#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Download MeshCore bat notifications to a separate local staging directory.

Run python bat_pull.py --config pull.json when the laptop wakes or reconnects.
Python 3.10+ needs Pacific/Auckland time zone data (pip install tzdata on Windows).
Use a private JSON file like this, with paths relative to the file or absolute.

    {"host":"192.168.1.6","port":8771,"ca_file":"ca.pem",
     "token_file":"bat-read.txt","output_dir":"bat-notification-staging"}

Use the receiver's separate read token.  Choose a new or empty directory.
bat_activity.sqlite3 is the durable record.  bat_activity_notifications.csv
is a reproducible snapshot in cursor order.  Neither file contains audio or
confirms species or activity.  No BatDaily import or scheduling is performed.

Keep the directory intact across restarts and address changes.  If a receiver
was replaced or restored to an earlier state, review the old records and pick
a new staging directory for the new stream.  Never reset the cursor by hand.
"""
import argparse
import csv
import datetime as dt
import http.client
import ipaddress
import json
import os
from contextlib import closing
from pathlib import Path
import re
import sqlite3
import ssl
import sys
import tempfile
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError


DATABASE = "bat_activity.sqlite3"
CSV = "bat_activity_notifications.csv"
HEADER = ("stream_id", "cursor", "event_id", "sensor_id", "sequence", "event",
          "classification", "event_utc", "event_auckland", "received_utc",
          "received_auckland", "battery_voltage")
LIMIT = 100
MAX_PAGE = 256 * 1024
MAX_CURSOR = 2**63 - 1
APP_ID = 0x42415431  # BAT1


class PullError(Exception):
    """Only use fixed, public messages here."""


def unique_keys(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError
    return result


def settings(path):
    config = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_keys)
    paths = {"ca_file", "token_file", "output_dir"}
    if (not isinstance(config, dict) or set(config) != paths | {"host", "port"}
            or any(not isinstance(config[k], str) or not config[k].strip() for k in paths)
            or not isinstance(config["host"], str) or type(config["port"]) is not int
            or not 1 <= config["port"] <= 65535):
        raise ValueError
    ip = ipaddress.IPv4Address(config["host"])
    if not any(ip in ipaddress.ip_network(net)
               for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
        raise PullError("Use the private LAN IPv4 address on the receiver certificate.")
    for key in paths:
        config[key] = path.parent / config[key]
    return config


def downloader(config):
    """Use only the specified CA, verify the IP, and never follow redirects."""
    token = config["token_file"].read_text(encoding="ascii").removesuffix("\n")
    if not re.fullmatch("[0-9a-f]{64}", token) or not int(token, 16):
        raise PullError("Check the private bat download token file.")
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    tls.load_verify_locations(cafile=str(config["ca_file"]))

    def fetch(after):
        connection = http.client.HTTPSConnection(config["host"], config["port"],
                                                 timeout=15, context=tls)
        with closing(connection):
            connection.request("GET", f"/bat-activity?after={after}&limit={LIMIT}",
                               headers={"Authorization": "Bearer " + token})
            with connection.getresponse() as response:
                if response.status in (401, 403):
                    raise PullError("Receiver refused the bat download token.")
                if response.status != 200 or response.headers.get_content_type() != "application/json":
                    raise PullError("Expected a successful JSON response from the receiver.")
                data = response.read(MAX_PAGE + 1)
                if len(data) > MAX_PAGE or response.length:
                    raise PullError("Oversized or incomplete response.")
        return json.loads(data.decode("utf-8"), object_pairs_hook=unique_keys)

    return fetch


def utc(value):
    if not isinstance(value, str) or not re.fullmatch(
            r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(?:\.[0-9]{1,6})?(?:Z|\+00:00)", value):
        raise ValueError
    value = value.removesuffix("Z").removesuffix("+00:00")
    stamp = dt.datetime.strptime(value, "%Y-%m-%dT%H:%M:%S.%f" if "." in value else "%Y-%m-%dT%H:%M:%S")
    return stamp.replace(tzinfo=dt.timezone.utc)


def row(event, after, high):
    if not isinstance(event, dict) or set(event) != {
            "cursor", "event_id", "sensor_id", "sequence", "event", "date", "received_at",
            "battery_voltage"}:
        raise ValueError
    cursor, sensor, seq = event["cursor"], event["sensor_id"], event["sequence"]
    voltage = event["battery_voltage"]
    stamp = utc(event["date"])
    received = utc(event["received_at"])
    if (type(cursor) is not int or not after < cursor <= high
            or not isinstance(sensor, str) or not re.fullmatch(r"[A-Za-z0-9_.-]{1,48}", sensor)
            or type(seq) is not int or not 1 <= seq <= 4294967295
            or event["event_id"] != f"{sensor}:{seq}" or event["event"] != "BatActivity"
            or stamp.strftime("%Y-%m-%dT%H:%M:%SZ") != event["date"]
            or (voltage is not None and (type(voltage) not in (int, float)
                                         or not 1 <= voltage <= 6 or round(voltage, 3) != voltage))):
        raise ValueError
    return (cursor, event["event_id"], sensor, seq, event["date"],
            received.isoformat().replace("+00:00", "Z"), voltage)


def store_page(db, page, previous, after, seen):
    if not isinstance(page, dict) or set(page) != {"stream_id", "high_water", "events", "more"}:
        raise ValueError
    stream, high, events = page["stream_id"], page["high_water"], page["events"]
    if (not isinstance(stream, str) or not re.fullmatch("[0-9a-f]{32}", stream)
            or type(high) is not int or not 0 <= high <= MAX_CURSOR
            or not isinstance(events, list) or len(events) > LIMIT or type(page["more"]) is not bool):
        raise ValueError
    if (previous is not None and stream != previous) or high < seen:
        raise PullError("Receiver identity changed or its history went backwards.  Check the receiver.")
    for event in events:
        values = row(event, after, high)
        try:
            db.execute("INSERT INTO notifications VALUES(?,?,?,?,?,?,?)", values)
        except sqlite3.IntegrityError:
            raise PullError("Duplicate notification identity.  Check the receiver history.") from None
        after = values[0]
    if page["more"] != (after < high) or (not events and after != high):
        raise PullError("Receiver pagination is inconsistent.")
    db.execute("UPDATE state SET stream_id=?, cursor=?, high_water=?, total=total+?",
               (stream, after, high, len(events)))
    return len(events)


def initialize(db):
    with db:
        db.execute("BEGIN IMMEDIATE")
        db.execute(f"PRAGMA application_id={APP_ID}")
        db.execute("""CREATE TABLE state (
                   stream_id TEXT, cursor INTEGER, high_water INTEGER, total INTEGER)""")
        db.execute("INSERT INTO state VALUES(NULL,0,0,0)")
        db.execute("""CREATE TABLE notifications (
                   cursor INTEGER PRIMARY KEY, event_id TEXT UNIQUE NOT NULL,
                   sensor_id TEXT NOT NULL, sequence INTEGER NOT NULL, event_utc TEXT NOT NULL,
                   received_utc TEXT NOT NULL, battery_voltage REAL)""")


def checkpoint(db):
    states = db.execute("SELECT * FROM state").fetchall()
    if len(states) != 1:
        raise PullError("Invalid staging checkpoint.")
    stream, after, seen, count = states[0]
    if (any(type(n) is not int for n in (after, seen, count))
            or not 0 <= after <= seen <= MAX_CURSOR or (stream is None and seen != 0)
            or (after, count) != db.execute(
                "SELECT coalesce(max(cursor),0), count(*) FROM notifications").fetchone()):
        raise PullError("Staging checkpoint does not match its records.")
    return stream, after, seen


def export(db, stream, dest, zone):
    """An earlier complete snapshot must be an exact prefix of this one."""
    file = tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", newline="",
                                       dir=dest.parent, prefix=".bat-", delete=False)
    temp = Path(file.name)
    try:
        with file:
            writer = csv.writer(file, lineterminator="\n")
            writer.writerow(HEADER)
            for cursor, identity, sensor, seq, date, received, battery in db.execute(
                    "SELECT * FROM notifications ORDER BY cursor"):
                writer.writerow((stream, cursor, identity, sensor, seq, "BatActivity",
                                 "notification_only", date, utc(date).astimezone(zone).isoformat(),
                                 received, utc(received).astimezone(zone).isoformat(), battery))
            file.flush()
            os.fsync(file.fileno())
        if dest.exists():
            with dest.open("rb") as old, temp.open("rb") as new:
                if not dest.stat().st_size or any(line != new.readline() for line in old):
                    raise PullError("Existing CSV differs from the staging records.  Preserving it.")
                if not new.read(1):
                    return
        os.replace(temp, dest)
    finally:
        temp.unlink(missing_ok=True)


def pull(directory, fetch):
    zone = ZoneInfo("Pacific/Auckland")
    path, dest = directory / DATABASE, directory / CSV
    directory.mkdir(parents=True, exist_ok=True)
    if directory.is_symlink() or any(p.is_symlink() for p in directory.iterdir()):
        raise PullError("Use a separate staging directory without links.")
    fresh = not path.exists()
    if fresh:
        if any(directory.iterdir()):
            raise PullError("Use a new or empty staging directory.")
        path.touch(mode=0o600, exist_ok=False)
    with closing(sqlite3.connect(path, timeout=5)) as db:
        if fresh:
            initialize(db)
        if db.execute("PRAGMA application_id").fetchone() != (APP_ID,):
            raise PullError("Unrecognised staging database.  Choose a new directory.")
        added = 0
        while True:
            # Serialize simultaneous morning jobs and commit each complete page
            # with its cursor.  No event time or sequence number is a watermark.
            with db:
                db.execute("BEGIN IMMEDIATE")
                stream, after, seen = checkpoint(db)
                page = fetch(after)
                added += store_page(db, page, stream, after, seen)
            if not page["more"]:
                break
        with db:
            db.execute("BEGIN IMMEDIATE")
            stream, _, _ = checkpoint(db)
            export(db, stream, dest, zone)
        return added


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--config", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        config = settings(args.config)
        count = pull(config["output_dir"], downloader(config))
    except PullError as exc:
        reason = str(exc)
    except ZoneInfoNotFoundError:
        reason = "Install tzdata for Pacific/Auckland time."
    except (OSError, http.client.HTTPException):
        reason = "Check the receiver connection, trusted CA and local files."
    except sqlite3.Error:
        reason = "Check the staging database and any concurrent download."
    except (ValueError, OverflowError, RecursionError):
        reason = "Check the JSON configuration or receiver data."
    else:
        print(f"Staged {count} new bat notifications.  CSV is up to date.")
        return 0
    print(reason, file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
