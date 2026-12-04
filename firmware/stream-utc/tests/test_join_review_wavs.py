import random
import sys
import unittest
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from join_review_wavs import RATE, overlap_samples


class OverlapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        rng = random.Random(5824)
        cls.raw = bytes(rng.getrandbits(8) for _ in range(100000))
        cls.a = cls.raw[:60000]
        cls.b = cls.raw[40000:95000]
        cls.elapsed = 20000/RATE

    def test_exact_overlap(self):
        self.assertEqual(overlap_samples(self.a, self.b, self.elapsed, .01), 10000)

    def test_same_prefix_damaged_overlap(self):
        changed = bytearray(self.b)
        changed[18000] ^= 1
        self.assertEqual(overlap_samples(self.a, changed, self.elapsed, .01), 0)

    def test_repeated_probe(self):
        ambiguous = self.a[:1000]+self.b[:512]+self.a[1512:]
        self.assertEqual(overlap_samples(ambiguous, self.b, self.elapsed, .01), 0)

    def test_unverified_cases(self):
        for a,b,elapsed in [(self.a,self.b,3.0), (bytes(60000),bytes(60000),0),
                            (self.a,self.raw[60000:],self.elapsed), (self.a,self.a,0),
                            (self.a,self.raw[59900:],self.elapsed)]:
            with self.subTest(elapsed=elapsed):
                self.assertEqual(overlap_samples(a,b,elapsed,.01), 0)


if __name__ == "__main__":
    unittest.main()
