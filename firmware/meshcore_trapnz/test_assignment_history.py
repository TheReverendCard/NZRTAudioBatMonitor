# SPDX-License-Identifier: GPL-3.0-only
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from assignment_history import change, history, init


class Assignments(unittest.TestCase):
    def setUp(self):
        temp = self.enterContext(tempfile.TemporaryDirectory())
        self.db = Path(temp) / 'assignments.db'
        init(self.db)
        self.a, self.b, self.c, self.d = [f'2027-01-0{i}T12:34:56Z' for i in range(1, 5)]
        self.add = ('add', 'A01', 'trap', 'trap1', self.a)
        self.replace = ('replace', 'A01', 'trap', 'trap1', self.b, 'trap2')
        self.assertTrue(change(self.db, *self.add))

    def reject(self, *args):
        before = history(self.db)
        with self.assertRaises(ValueError):
            change(self.db, *args)
        self.assertEqual(history(self.db), before)

    def test_historical_capture_replay_and_boundaries(self):
        self.assertTrue(change(self.db, *self.replace))
        self.assertFalse(change(self.db, *self.add))
        self.assertFalse(change(self.db, *self.replace))
        self.assertEqual(history(self.db, place='A01', at=self.a), [
            dict(place='A01', role='trap', station='trap1', start_utc=self.a, end_utc=self.b)])
        self.assertEqual(history(self.db, at=self.b)[0]['station'], 'trap2')
        self.assertEqual(history(self.db, station='trap1', at=self.b), [])
        self.assertEqual(history(self.db, station='trap2', at=self.a), [])
        self.assertEqual(history(self.db, station='TRAP2'), [])

    def test_conflicts_and_unwanted_reuse(self):
        self.reject('add', 'A01', 'trap', 'different', self.b)
        self.reject('replace', 'A01', 'trap', 'wrong', self.b, 'trap2')
        self.reject('replace', 'A01', 'bat', 'trap1', self.b, 'bat1')
        self.reject('add', 'B01', 'trap', 'TRAP1', self.c)
        self.reject('replace', 'A01', 'trap', 'trap1', self.a, 'trap2')
        change(self.db, *self.replace)
        self.reject('replace', 'A01', 'trap', 'trap2', self.c, 'trap1')
        self.reject('replace', 'A01', 'trap', 'trap2', self.a, 'trap3')
        self.reject('retire', 'A01', 'trap', 'trap1', self.d)

    def test_move_and_retire(self):
        move = ('move', 'A01', 'trap', 'trap1', self.b, 'B01')
        self.assertTrue(change(self.db, *move))
        self.assertFalse(change(self.db, *move))
        self.assertEqual(history(self.db, place='A01', at=self.b), [])
        self.assertEqual(history(self.db, station='trap1', at=self.b)[0]['place'], 'B01')
        self.reject('move', 'A01', 'trap', 'trap1', self.c, 'C01')
        change(self.db, 'retire', 'B01', 'trap', 'trap1', self.c)
        self.assertEqual(history(self.db, at=self.c), [])
        self.reject('add', 'C01', 'trap', 'trap1', self.d)
        self.reject('add', 'B01', 'tank', 'tank1', self.d)
        self.assertTrue(change(self.db, 'add', 'B01', 'trap', 'trap3', self.d))

    def test_move_conflicts_are_atomic(self):
        change(self.db, 'add', 'B01', 'trap', 'trap2', self.b)
        self.reject('move', 'A01', 'trap', 'trap1', self.c, 'B01')
        self.reject('move', 'A01', 'trap', 'trap1', self.c, 'a01')
        with closing(sqlite3.connect(self.db)) as db, db:
            db.execute("""CREATE TRIGGER interrupt BEFORE INSERT ON changes
                          WHEN NEW.action='arrival' BEGIN SELECT RAISE(ABORT,'interrupted'); END""")
        with self.assertRaises(sqlite3.IntegrityError):
            change(self.db, 'move', 'A01', 'trap', 'trap1', self.c, 'C01')
        self.assertEqual(history(self.db, station='trap1', at=self.d)[0]['place'], 'A01')

    def test_bad_inputs_and_append_only(self):
        self.reject('add', 'A02', 'room', 'another', self.b)
        for bad in ('not an id', '', 'x' * 49):
            self.reject('add', 'A02', 'bat', bad, self.b)
        for stamp in ('2027-02-29T00:00:00Z', '2027-01-04', '2027-1-1T01:01:01Z'):
            self.reject('add', 'B01', 'tank', 'tank1', stamp)
        with closing(sqlite3.connect(self.db)) as db:
            for sql in ['DELETE FROM changes', "UPDATE changes SET role='bat'"]:
                with self.assertRaises(sqlite3.IntegrityError):
                    db.execute(sql)
        self.assertEqual(len(history(self.db)), 1)

    def test_wont_overwrite_or_touch_other_database(self):
        with self.assertRaises(FileExistsError):
            init(self.db)
        other = self.db.with_name('different.db')
        with closing(sqlite3.connect(other)) as db:
            db.execute('CREATE TABLE original(id)')
        before = other.read_bytes()
        with self.assertRaises(ValueError):
            change(other, *self.add)
        self.assertEqual(before, other.read_bytes())


if __name__ == '__main__':
    unittest.main()
