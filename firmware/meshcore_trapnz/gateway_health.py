# SPDX-License-Identifier: GPL-3.0-only
"""Optional gateway watchdog on the NAS. A quiet line is healthy if R1 checks in."""
from contextlib import closing
from datetime import datetime, timezone
import json
import re
import sqlite3
import sys
import time


_FAULTS = ('clear', 'read', 'seek', 'check', 'write', 'flush', 'close',
           'reopen', 'tag', 'nvs-set', 'nvs-get', 'redo', 'other')
_R12 = dict(reset=(0, 255), boots=(0, 4294967295), lora_rx=(0, 4294967295),
            lora_tx=(0, 4294967295), heap_min=(0, 4294967295), fs_free=(0, 4294967295),
            wifi_fail=(0, 255), last_result=(-32768, 32767))


def _diagnostics(obj):
    """One self-contained check-in. Never combine measurements across versions."""
    data = {key: obj.get(key) for key in _R12}
    data.update(fw=obj.get('fw'), fault=obj.get('fault'), wifi_dbm=obj.get('wifi_dbm'),
                temp_c=obj['temp_c10'] / 10 if 'temp_c10' in obj else None)
    if data['boots'] == 0:  # the persistent count is unavailable
        data['boots'] = None
    return data


def _validate_curve(curve):
    """Receiver-only calibration points in strictly increasing mV and percent."""
    if not isinstance(curve, list) or not 3 <= len(curve) <= 101:
        raise ValueError("Invalid battery curve length")
    last_mv, last_pct = 0, -1
    for point in curve:
        if (not isinstance(point, list) or len(point) != 2
                or type(point[0]) is not int or type(point[1]) is not int
                or not last_mv < point[0] <= 6000 or not last_pct < point[1] <= 100):
            raise ValueError("Expected increasing [mV, percent] battery points")
        last_mv, last_pct = point
    if curve[0][1] != 0 or curve[-1][1] != 100:
        raise ValueError("Battery curve must include 0 and 100 percent")


def _battery_pct(mv, curve):
    """Interpolate only within a supplied curve. Never infer charging or power state."""
    if mv and curve:
        for (lo, a), (hi, b) in zip(curve, curve[1:]):
            if lo <= mv <= hi:
                return round(a + (b - a) * (mv - lo) / (hi - lo), 1)
    return None


def _telemetry(obj, options, age):
    """Uptime is the gateway's sample. Only packet age advances between reports."""
    packet_age = obj['rx_age_s'] + age if 'rx_age_s' in obj else None
    fresh = packet_age is not None and packet_age <= obj['interval']
    return dict(uptime_s=obj.get('uptime_s'), noise_dbm=obj.get('noise_dbm'),
                rx_age_s=packet_age, rssi_dbm=obj['rssi_dbm'] if fresh else None,
                snr_db=obj['snr_q4'] / 4 if fresh else None,
                battery_pct=_battery_pct(obj.get('mv'), options.get('battery_curve')))


def settings(raw):
    if (not isinstance(raw, dict) or not {'id'} <= raw.keys() <= {'id', 'mqtt', 'battery_curve'}
            or not isinstance(raw['id'], str) or not re.fullmatch('[a-zA-Z0-9_-]{1,24}', raw['id'])
            or not isinstance(raw.get('mqtt', {}), dict)):
        raise ValueError("Invalid gateway settings")
    if 'battery_curve' in raw:
        _validate_curve(raw['battery_curve'])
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
    if not isinstance(obj, dict):
        raise ValueError("Invalid gateway status")
    fields = {'sequence': (1704067200, 2145916799), 'interval': (300, 86400),
              'mv': (0, 65535), 'queued': (0, 65534), 'capacity': (1, 65534),
              'io': (0, 4294967295), 'blocked': (0, 65534)}
    # r10 has no uptime. An extended report may omit noise or the entire last
    # packet, but never mix partial radio values with an earlier observation.
    if 'uptime_s' in obj:
        fields['uptime_s'] = (0, 4294967295)
        if 'noise_dbm' in obj:
            fields['noise_dbm'] = (-160, -1)
        if 'rx_age_s' in obj:
            fields.update(rx_age_s=(0, 4294967295), rssi_dbm=(-160, 0), snr_q4=(-128, 127))
    required = {'sensor_id', 'event', 'network', 'power'}
    if 'fw' in obj:
        if ('uptime_s' not in obj or obj['fw'] != 'D5-01-r12' or
                obj.get('fault') not in _FAULTS):
            raise ValueError("Invalid gateway diagnostics")
        required.update(('fw', 'fault'))
        fields.update(_R12)
        if 'temp_c10' in obj:
            fields['temp_c10'] = (-100, 800)
        if 'wifi_dbm' in obj:
            fields['wifi_dbm'] = (-127, 0)
    if (obj.keys() != set(fields) | required or
            obj['sensor_id'] != name or obj['event'] != 'GatewayHealth' or
            obj['network'] != 'MeshCore' or obj['power'] not in ('unknown','normal','low','critical')
            or any(type(obj[k]) is not int or not lo <= obj[k] <= hi for k,(lo,hi) in fields.items())
            or ('rx_age_s' in obj and obj['rx_age_s'] > obj['uptime_s'])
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
    if state != 'online':
        obj = {}
    # A stopped event store cannot prove queue depth or station holds.
    readable = obj.get('fault', 'clear') == 'clear'
    pct = (100 * obj['queued'] // obj['capacity']) if obj and readable else None
    return dict(contact=state, age_seconds=elapsed,
                last_seen=datetime.fromtimestamp(received, timezone.utc).isoformat() if stamp else None,
                battery_mv=obj.get('mv') or None, power=obj.get('power','unknown'),
                queue_pct=pct, queued=obj.get('queued') if readable else None,
                io=obj.get('io'), blocked=obj.get('blocked') if readable else None,
                **_diagnostics(obj),
                pressure='unknown' if pct is None else 'critical' if pct>=90 else 'warning' if pct>=75 else 'ok',
                **_telemetry(obj, options, max(elapsed, now - stamp)))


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
            state = (data['contact'], data['power'], data['pressure'], data['io'],
                     data['blocked'], data['fault'])
            if state != last:
                if data['fault'] not in (None, 'clear'):
                    print('WARNING gateway storage fault', options['id'], data['fault'],
                          file=sys.stderr, flush=True)
                print("Gateway health", options['id'], state, flush=True)
                last = state
            if options.get('mqtt'):
                publish(options, base, data)
        except Exception:
            print('Gateway monitoring or MQTT unavailable. Check NAS locally.', file=sys.stderr, flush=True)
        stop.wait(60)
