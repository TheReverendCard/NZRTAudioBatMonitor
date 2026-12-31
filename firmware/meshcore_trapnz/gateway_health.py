# SPDX-License-Identifier: GPL-3.0-only
"""Optional gateway watchdog on the NAS. A quiet line is healthy if R1 checks in."""
from contextlib import closing
from datetime import datetime, timezone
import json
import re
import sqlite3
import sys
import time


def settings(raw):
    if (not isinstance(raw, dict) or not {'id'} <= raw.keys() <= {'id', 'mqtt'}
            or not isinstance(raw['id'], str) or not re.fullmatch('[a-zA-Z0-9_-]{1,24}', raw['id'])
            or not isinstance(raw.get('mqtt', {}), dict)):
        raise ValueError("Invalid gateway settings")
    return raw


def connect(path):
    db = sqlite3.connect(path.resolve().as_uri() + '?mode=rw', uri=True, timeout=3)
    db.execute('PRAGMA synchronous=FULL')
    return db


def prepare(database, options):
    with closing(connect(database)) as db, db:
        db.execute("""CREATE TABLE IF NOT EXISTS gateway_watch(
            gateway TEXT NOT NULL, stamp INTEGER NOT NULL, received INTEGER NOT NULL,
            body TEXT NOT NULL, PRIMARY KEY(gateway,stamp))""")
        # Persist commissioning time even across a server restart with no contacts.
        db.execute("INSERT OR IGNORE INTO gateway_watch VALUES (?,0,?,'{}')",
                   (options['id'], int(time.time())))


def save(database, options, obj, now=None):
    name = options['id']
    fields = {'sequence': (1704067200, 2145916799), 'interval': (300, 86400),
              'mv': (0, 65535), 'queued': (0, 65534), 'capacity': (1, 65534),
              'io': (0, 4294967295), 'blocked': (0, 65534)}
    if (obj.keys() != set(fields) | {'sensor_id', 'event', 'network', 'power'} or
            obj['sensor_id'] != name or obj['event'] != 'GatewayHealth' or
            obj['network'] != 'MeshCore' or obj['power'] not in ('unknown','normal','low','critical')
            or any(type(obj[k]) is not int or not lo <= obj[k] <= hi for k,(lo,hi) in fields.items())
            or obj['queued'] > obj['capacity']):
        raise ValueError("Invalid gateway status")
    stamp = obj['sequence']  # gateway UTC seconds, one fresh report per check-in
    now = int(time.time()) if now is None else now
    payload = json.dumps(obj, sort_keys=True, separators=(',', ':'))
    with closing(connect(database)) as db, db:
        db.execute("BEGIN IMMEDIATE")
        prior = db.execute('SELECT body FROM gateway_watch WHERE gateway=? AND stamp=?',
                           (name,stamp)).fetchone()
        if prior:
            return (200 if prior[0] == payload else 409), name, stamp
        if not -30 <= now-stamp <= 120:
            return 409, name, stamp
        latest = db.execute('SELECT MAX(stamp) FROM gateway_watch WHERE gateway=?',(name,)).fetchone()[0]
        if latest is None or stamp <= latest:
            return 409, name, stamp
        db.execute("INSERT INTO gateway_watch VALUES (?,?,?,?)",(name,stamp,now,payload))
    return 201, name, stamp


def snapshot(database, options, now=None):
    now = int(time.time()) if now is None else now
    with closing(connect(database)) as db:
        stamp, received, raw = db.execute(
            "SELECT stamp,received,body FROM gateway_watch WHERE gateway=? ORDER BY stamp DESC LIMIT 1",
            (options['id'],)).fetchone()
    obj = json.loads(raw)
    elapsed = max(0, now-received)
    gap = obj.get('interval',3600)
    if elapsed >= max(21600, gap*6):
        state = 'extended_outage'
    elif elapsed >= gap*2 + 900:
        state = 'missing'
    else:
        state = 'online' if stamp else 'awaiting_first_contact'
    pct = (100 * obj['queued'] // obj['capacity']) if stamp else None
    return dict(contact=state, age_seconds=elapsed,
                last_seen=datetime.fromtimestamp(received, timezone.utc).isoformat() if stamp else None,
                battery_mv=obj.get('mv') or None, power=obj.get('power','unknown'),
                queue_pct=pct, queued=obj.get('queued'), io=obj.get('io'), blocked=obj.get('blocked'),
                pressure='unknown' if pct is None else 'critical' if pct>=90 else 'warning' if pct>=75 else 'ok')


def publish(options, base, data):
    from bat_mqtt import _new_client, _connect, _send
    name = options['id']
    mqtt = options['mqtt']
    topic = f'meshcore/gateway/{name}/state'
    identity = 'meshcore_gateway_' + name
    config = dict(name='Gateway contact', unique_id=identity, state_topic=topic,
                  json_attributes_topic=topic, expire_after=200, value_template='{{ value_json.contact }}',
                  device=dict(identifiers=[identity],name=name))
    client = _new_client()
    try:
        _connect(client, mqtt, base)
        _send(client, f'homeassistant/sensor/{identity}/config', config, True)
        _send(client, topic, data, False, expiry_seconds=90)
    finally:
        client.disconnect()


def monitor(database, options, base, stop):
    last = None
    while not stop.is_set():
        try:
            data = snapshot(database, options)
            state = (data['contact'], data['power'], data['pressure'], data['io'], data['blocked'])
            if state != last:
                print("Gateway health", options['id'], state, flush=True)
                last = state
            if options.get('mqtt'):
                publish(options, base, data)
        except Exception:
            print('Gateway monitoring or MQTT unavailable. Check NAS locally.', file=sys.stderr, flush=True)
        stop.wait(60)
