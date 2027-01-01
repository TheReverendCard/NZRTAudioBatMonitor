# SPDX-License-Identifier: GPL-3.0-only
"""Offline gateway diagnostics, HTTP ingress and downgrade tests."""
from contextlib import closing, redirect_stderr, redirect_stdout
from email.message import Message
from io import BytesIO, StringIO
import json
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import bat_receiver
import gateway_health as health


class Health12(unittest.TestCase):
    now = 1800000000

    def setUp(self):
        temp = self.enterContext(tempfile.TemporaryDirectory())
        self.db = Path(temp) / 'events.sqlite3'
        self.db.touch()
        self.config = health.settings(dict(id='x' * 24))
        self.enterContext(patch.object(health.time, 'time', return_value=self.now))
        health.prepare(self.db, self.config)
        self.basic = dict(event='GatewayHealth', sensor_id=self.config['id'], network='MeshCore',
                          sequence=self.now, interval=900, mv=3810, power='normal',
                          queued=3, capacity=8192, io=0, blocked=1)
        self.v11 = dict(self.basic, uptime_s=903, rx_age_s=70, noise_dbm=-116,
                        rssi_dbm=-79, snr_q4=-11)
        self.v12 = dict(self.v11, fw='D5-01-r12', reset=1, boots=3, heap_min=142000,
                        fs_free=1230000, lora_rx=11, lora_tx=13, wifi_fail=8,
                        last_result=-102, fault='clear', temp_c10=364, wifi_dbm=-68)

    def put(self, obj, size=0, wire_length=None):
        stream = json.dumps(obj, separators=(',', ':')).encode().ljust(size)
        server = SimpleNamespace(auth=b'request', database=self.db, allowed=set(),
                                 traps=set(), tanks=set(), health=self.config)
        result = []
        handler = SimpleNamespace(server=server, headers=Message(), rfile=BytesIO(stream),
                                  path='/mesh-event', authorised=lambda _: True,
                                  reply=lambda code, *extra: result.append((code, *extra)))
        handler.headers['Content-Type'] = 'application/json'
        handler.headers['Content-Length'] = str(len(stream) if wire_length is None else wire_length)
        bat_receiver.BatHandler.do_POST(handler)
        return result[0]

    def snapshot(self, offset=0):
        return health.snapshot(self.db, self.config, now=self.now + offset)

    def test_compatible_uplink_and_rollback(self):
        for index, packet in enumerate([self.basic, self.v11, self.v12, self.v11, self.basic]):
            stamp = self.now + index
            body = dict(packet, sequence=stamp)
            receipt = f'STORED {self.config["id"]} {stamp}'.encode()
            self.assertEqual(self.put(body), (201, receipt))
            self.assertEqual(self.put(body), (200, receipt))
            self.assertEqual(self.put(dict(body, mv=4000)), (409,))
            info = self.snapshot()
            if index == 2:
                self.assertEqual(info['temp_c'], 36.4)
                self.assertEqual(info['wifi_dbm'], -68)
                self.assertEqual(info['snr_db'], -2.75)
                self.assertEqual(info['last_result'], -102)
                self.assertEqual(info['boots'], 3)
            else:
                for key in ('reset', 'heap_min', 'fault', 'fw', 'temp_c', 'wifi_dbm'):
                    self.assertIsNone(info[key])
            self.assertEqual(info['queued'], 3)
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute('SELECT count(*) FROM gateway_watch WHERE stamp>0').fetchone()[0], 5)

    def test_limits(self):
        top = 4294967295
        packet = dict(self.v12, temp_c10=-100, wifi_dbm=-127, reset=255, boots=top,
                      heap_min=top, fs_free=top, lora_rx=top, lora_tx=top, wifi_fail=255,
                      last_result=-32768, uptime_s=top, rx_age_s=top, noise_dbm=-160,
                      rssi_dbm=-160, snr_q4=-128, fault='nvs-get', mv=65535,
                      power='critical', queued=65534, capacity=65534, io=top, blocked=65534)
        self.assertGreater(len(json.dumps(packet, separators=(',', ':'))), 512)
        self.assertEqual(self.put(packet, 768)[0], 201)
        self.assertEqual(self.snapshot()['temp_c'], -10.0)
        self.assertEqual(self.put(packet, 769), (400,))
        self.assertEqual(self.put(packet, 767, wire_length=768), (400,))
        self.assertEqual(self.put(dict(packet, event='BatActivity'), 768), (400,))
        self.assertEqual(self.put(self.v11, 513), (400,))
        self.assertEqual(self.put(self.basic, 513), (400,))
        self.assertEqual(self.put(dict(packet, sensor_id='other'), 768), (403,))

    def test_rejected_messages_dont_create_a_contact(self):
        for key in set(self.v12) - set(self.v11) - {'temp_c10', 'wifi_dbm'} | {'uptime_s'}:
            packet = self.v12.copy()
            del packet[key]
            with self.subTest(missing=key):
                self.assertEqual(self.put(packet), (400,))
        for key, value in [('fw', 'D5-01-r13'), ('fault', []), ('fault', 'busy'),
                           ('temp_c10', -101), ('temp_c10', 801), ('wifi_dbm', -128),
                           ('wifi_dbm', 1), ('lora_rx', True), ('lora_tx', -1),
                           ('heap_min', 1.2), ('fs_free', 4294967296), ('last_result', 32768),
                           ('reset', 256), ('wifi_fail', -1), ('boots', -1), ('other', 0)]:
            with self.subTest(key=key, value=value):
                self.assertEqual(self.put(dict(self.v12, **{key: value})), (400,))
        self.assertEqual(self.snapshot()['contact'], 'awaiting_first_contact')

    def test_missing_readings_and_expiry(self):
        packet = dict(self.v12, boots=0)
        del packet['temp_c10'], packet['wifi_dbm'], packet['rx_age_s'], packet['rssi_dbm'], packet['snr_q4']
        self.assertEqual(self.put(packet)[0], 201)
        info = self.snapshot()
        for key in ('temp_c', 'wifi_dbm', 'boots', 'rssi_dbm'):
            self.assertIsNone(info[key])
        stale = self.snapshot(2700)
        self.assertEqual(stale['contact'], 'missing')
        self.assertTrue(all(stale[k] is None for k in ('fw', 'wifi_fail', 'reset', 'fault', 'heap_min')))

    def test_fault_independent_of_error_count(self):
        packet = dict(self.v12, fault='seek', queued=0, blocked=0, io=0)
        self.assertEqual(self.put(packet)[0], 201)
        info = self.snapshot()
        self.assertEqual(info['contact'], 'online')
        self.assertEqual(info['fault'], 'seek')
        self.assertEqual(info['pressure'], 'unknown')
        self.assertIsNone(info['queued'])
        self.assertIsNone(info['blocked'])
        stop = SimpleNamespace(is_set=iter([False, False, True]).__next__, wait=lambda _: None)
        with redirect_stderr(StringIO()) as log, redirect_stdout(StringIO()):
            health.monitor(self.db, self.config, None, stop)
        self.assertEqual(log.getvalue().count('WARNING gateway storage fault'), 1)
        self.assertEqual(self.put(dict(self.v12, sequence=self.now + 1))[0], 201)
        self.assertEqual(self.snapshot()['fault'], 'clear')
        self.assertEqual(self.snapshot()['queued'], 3)


if __name__ == '__main__':
    unittest.main()
