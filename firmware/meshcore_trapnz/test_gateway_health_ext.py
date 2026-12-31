# SPDX-License-Identifier: GPL-3.0-only
"""Gateway telemetry compatibility.  Each test uses a disposable SQLite file."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import bat_receiver
import gateway_health as health


class GatewayHealthExtension(unittest.TestCase):
    fields = ('uptime_s', 'noise_dbm', 'rssi_dbm', 'snr_db', 'rx_age_s', 'battery_pct')
    now = 1800000000

    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        self.db = Path(directory) / 'events.sqlite3'
        self.db.touch()
        self.options = health.settings({'id': 'gateway'})
        self.legacy = dict(sensor_id='gateway', event='GatewayHealth', network='MeshCore',
                           sequence=self.now, interval=900, mv=3650, power='unknown',
                           queued=2, capacity=100, io=0, blocked=0)
        self.current = dict(self.legacy, uptime_s=3600, noise_dbm=-125, rssi_dbm=-100,
                            snr_q4=-23, rx_age_s=15)
        with patch.object(health.time, 'time', return_value=self.now):
            health.prepare(self.db, self.options)

    def store(self, obj, offset=0):
        return health.save(self.db, self.options, obj, now=self.now + offset)

    def watch(self, offset=0):
        return health.snapshot(self.db, self.options, now=self.now + offset)

    def test_r10_upgrade_downgrade_and_receipts(self):
        self.assertEqual(self.watch()['contact'], 'awaiting_first_contact')
        self.assertTrue(all(self.watch()[k] is None for k in self.fields))
        with patch.object(health.time, 'time', return_value=self.now):
            for obj, code in [(self.legacy, 201), (self.legacy, 200), (self.current, 409)]:
                result = bat_receiver.save(self.db, set(), json.dumps(obj).encode(), health=self.options)
                self.assertEqual(result, (code, 'gateway', self.now))
        self.assertEqual(self.watch()['battery_mv'], 3650)
        self.assertTrue(all(self.watch()[k] is None for k in self.fields))
        packet = dict(self.current, sequence=self.now + 900)
        self.assertEqual(self.store(packet, 900), (201, 'gateway', self.now + 900))
        self.assertEqual(self.store(packet, 960)[0], 200)
        self.assertEqual(self.store(dict(packet, snr_q4=0), 960)[0], 409)
        self.assertEqual(self.watch(960)['age_seconds'], 60)
        self.assertEqual(self.watch(960)['snr_db'], -5.75)
        self.assertEqual(self.store(dict(self.legacy, sequence=self.now + 1800), 1800)[0], 201)
        self.assertTrue(all(self.watch(1800)[k] is None for k in self.fields))
        with closing(sqlite3.connect(self.db)) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM gateway_watch WHERE stamp>0").fetchone()[0], 3)

    def test_radio_bounds_and_combinations(self):
        for offset, extras in enumerate([
                {'uptime_s': 0},
                {'uptime_s': 0, 'noise_dbm': -160},
                {'uptime_s': 0, 'rssi_dbm': 0, 'snr_q4': 127, 'rx_age_s': 0},
                {'uptime_s': 4294967295, 'noise_dbm': -1, 'rssi_dbm': -160, 'snr_q4': -128, 'rx_age_s': 0}]):
            packet = dict(self.legacy, sequence=self.now + offset, **extras)
            self.assertEqual(self.store(packet, offset)[0], 201)
            info = self.watch(offset)
            self.assertEqual(info['uptime_s'], extras['uptime_s'])
            self.assertEqual(info['noise_dbm'], extras.get('noise_dbm'))
            self.assertEqual(info['rssi_dbm'], extras.get('rssi_dbm'))
            self.assertEqual(info['rx_age_s'], extras.get('rx_age_s'))
            self.assertEqual(info['snr_db'], extras['snr_q4'] / 4 if 'snr_q4' in extras else None)
            self.assertIsNone(info['battery_pct'])

    def test_invalid_wire_values_and_partial_packets_rejected(self):
        for key, bounds in [('uptime_s', (-1, 4294967296)), ('noise_dbm', (-161, 0)),
                            ('rssi_dbm', (-161, 1)), ('snr_q4', (-129, 128)), ('rx_age_s', (-1, 3601))]:
            for value in (*bounds, True, 0.0, '0', None):
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    self.store(dict(self.current, **{key: value}))
        for key in ('uptime_s', 'rx_age_s', 'rssi_dbm', 'snr_q4', 'sequence', 'io'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.store({k: v for k, v in self.current.items() if k != key})
        for extra in ({'noise_dbm': -100}, {'rx_age_s': 0, 'snr_q4': 0, 'rssi_dbm': 0},
                      {'battery_pct': 99}, {'unknown': 0}, {'queued': 101}):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.store(dict(self.legacy, **extra))
        self.assertEqual(self.watch()['contact'], 'awaiting_first_contact')

    def test_packet_age_and_missing_contact(self):
        for offset in (121, -31):
            self.assertEqual(self.store(self.current, offset)[0], 409)
        self.assertEqual(self.store(self.current, 15)[0], 201)
        edge = self.watch(885)
        self.assertEqual((edge['uptime_s'], edge['rx_age_s'], edge['snr_db']), (3600, 900, -5.75))
        expired = self.watch(886)
        self.assertEqual(expired['rx_age_s'], 901)
        self.assertIsNone(expired['rssi_dbm'])
        self.assertIsNone(expired['snr_db'])
        self.assertEqual(expired['noise_dbm'], -125)
        self.assertEqual(self.store(self.current, 2715)[0], 200)
        for offset, state in [(2715, 'missing'), (21615, 'extended_outage')]:
            info = self.watch(offset)
            self.assertEqual(info['contact'], state)
            self.assertEqual(info['last_seen'], edge['last_seen'])
            self.assertTrue(all(info[k] is None for k in self.fields + ('battery_mv', 'queued', 'io')))

    def test_fast_sender_clock_does_not_delay_expiry(self):
        self.assertEqual(self.store(dict(self.current, sequence=self.now + 30))[0], 201)
        self.assertEqual(self.watch()['rx_age_s'], 15)
        self.assertIsNone(self.watch(886)['snr_db'])

    def test_receiver_only_curve_optional_and_bounded(self):
        # Synthetic interpolation fixture. These points are not a battery profile.
        points = [[3000, 0], [3500, 30], [4000, 100]]
        for offset, (mv, target) in enumerate([(0, None), (2999, None), (3000, 0),
                                               (3250, 15), (3500, 30), (3650, 51),
                                               (4000, 100), (4001, None), (65535, None)]):
            self.assertEqual(self.store(dict(self.legacy, mv=mv, sequence=self.now + offset), offset)[0], 201)
            self.assertIsNone(self.watch(offset)['battery_pct'])
            calibrated = health.settings(dict(self.options, battery_curve=points))
            info = health.snapshot(self.db, calibrated, self.now + offset)
            self.assertEqual(info['battery_pct'], target)
            self.assertEqual(info['power'], 'unknown')
        self.assertEqual(self.store(dict(self.current, sequence=self.now + 10), 10)[0], 201)
        self.assertIsNone(health.snapshot(self.db, calibrated, self.now + 2710)['battery_pct'])

    def test_invalid_curve_rejected_at_configuration(self):
        lo, mid, hi = [1, 0], [3500, 30], [6000, 100]
        for bad in [None, [], [lo, hi], [lo, mid, hi, hi], [[0, 0], mid, hi],
                    [lo, mid, [6001, 100]], [lo, [True, 1], hi], [lo, [25, True], hi],
                    [lo, [123.0, 25], hi], [lo, [20, 0], hi], [lo, [20, 100], hi],
                    [lo, [1, 1], hi], [lo, mid, [3200, 40], hi], [lo, mid, [3600, 20], hi],
                    [lo, mid, [4100, 99]], [[3000, 1], mid, hi], [lo, None, hi], [lo, [2], hi]]:
            with self.subTest(curve=bad), self.assertRaises(ValueError):
                health.settings(dict(self.options, battery_curve=bad))


if __name__ == '__main__':
    unittest.main()
