"""Regression for the daily entry point, review states, validated clips and cache invalidation."""
import json
from html import unescape
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
import wave

from install_stitched import install, patched

HERE = Path(__file__).resolve().parent


class DailyTest(unittest.TestCase):
    def test_dashboard_to_review(self):
        with TemporaryDirectory() as tmp:
            self.exercise(Path(tmp))

    def exercise(self, root):
        tool = root / "BatDailyTool"
        tool.mkdir()
        day = "20261203"
        for d in (day, "20261202", "20261201", "20261130"):
            (root / d).mkdir()
        r = root / "Daily_Run_Reports"
        (r / "Verified_Bat_Activity").mkdir(parents=True)
        for page in (r / "index.html", r / "Verified_Bat_Activity/index.html"):
            page.write_text("<html><body><h1>Original report</h1></body></html>")
        daily = tool / "review_first_daily.py"
        daily.write_text('from pathlib import Path\ndef open_report_pages(root): pass\n'
                         'def main(root):\n    if root.is_dir():\n        open_report_pages(root)\n'
                         'main(Path(__file__).resolve().parents[1])\n')
        original = daily.read_bytes()
        launcher = tool / "Run Acoustic Match Review.bat"
        launcher.write_text("@echo off\n")
        (tool / "acoustic_review.py").write_text('''
from pathlib import Path
import json
from types import SimpleNamespace
def nights(root):
    return [x.name for x in root.iterdir() if x.name.isdigit()]
def old(root,day,scope):
    return {"pairs":[]}
def extended(root,day,candidate_only):
    assert candidate_only
    return {"pairs":json.loads((root/day/"pairs.json").read_text())}
legacy=SimpleNamespace(compute=old, available_nights=nights)
rt=SimpleNamespace(compute=extended)
''')
        (tool / "acoustic_pairs.py").write_text(
            'import numpy as np\nDT=.01\ndef get(path,cache): return np.ones((2,50)),None\n'
            'def peaks(a): return np.array([1,12,23,38])\n')
        for name in ("a.wav", "b.wav"):
            with wave.open(str(root / day / name), "wb") as out:
                out.setparams((1, 2, 96000, 0, "NONE", ""))
                out.writeframes(bytes(96000))
        pair = dict(left={"recorder":"V3"},right={"recorder":"RT"},bmp=f"{day}/a.wav",
                    wav=f"{day}/b.wav",bmp_start=1796200000.,wav_start=1796200000.1,
                    bmp_seconds=.5,wav_seconds=.5,decision="match",saved_match_shift_seconds=.1)
        stale = dict(pair, saved_decision_valid=False)
        pending = dict(pair, decision="unreviewed")
        unsure = dict(pair, decision="unsure")
        rejected = dict(pair, decision="reject")
        for d, rows in [(day,[pair,pending,stale]),("20261202",[pending]),("20261201",[rejected,unsure]),("20261130",[])]:
            (root/d/"pairs.json").write_text(json.dumps(rows))
        install(root)
        self.assertEqual(daily.with_suffix(".py.before-stitched").read_bytes(), original)
        self.assertEqual(patched(daily.read_bytes()), daily.read_bytes())
        install(root)
        cmd = [sys.executable,"-I","-S","-B",str(daily)]
        def run():
            p = subprocess.run(cmd, capture_output=True, text=True, check=True)
            self.assertNotIn("could not", p.stdout.lower(), p.stdout+p.stderr)
            return p.stdout
        self.assertIn("4 nights rebuilt",run())
        output = r/"Stitched_Acoustic"
        page = (output/"index.html").read_text(encoding="utf-8")
        self.assertIn("Resume review for 03 Dec",page)
        self.assertIn("Start review for 02 Dec",page)
        self.assertIn("All 2 candidate pairs reviewed (1 marked unsure)",page)
        self.assertIn("No candidate pairs found",page)
        data = json.loads(re.search(r'id="bat-pass-data">(.*?)</script>',page).group(1))
        self.assertEqual(len(data),1)
        self.assertEqual(len(data[0]["clips"]),2)
        self.assertAlmostEqual(data[0]["dur"],.6)
        for p in [r/"index.html", r/"Verified_Bat_Activity/index.html"]:
            text = p.read_text()
            self.assertIn("Original report",text)
            for href in re.findall(r'href="([^"]+)"', text):
                self.assertTrue((p.parent / href.split("#")[0]).exists(),href)
        for p in (output/"index.html", r/"index.html", r/"Verified_Bat_Activity/index.html"):
            text = p.read_text(encoding="utf-8")
            self.assertNotRegex(text, r'href="[^"]*\.cmd"')
            commands = [unescape(x) for x in re.findall(r'<input [^>]*readonly[^>]*value="([^"]*)"', text)]
            self.assertEqual(commands, [f'"{launcher.resolve()}" --day {d}' for d in (day, "20261202")])
            self.assertIn("Win + R", text)
        self.assertIn("0 nights rebuilt",run())
        (root/day/"pairs.json").write_text(json.dumps([rejected]))
        self.assertIn("1 nights rebuilt",run())
        self.assertNotIn("Resume review for 03 Dec",(r/"index.html").read_text())
        page = (output/"index.html").read_text(encoding="utf-8")
        self.assertIn('id="bat-pass-data">[]</script>',page)
        self.assertEqual((r/"index.html").read_text().count("stitched-acoustic:start"),1)


if __name__ == "__main__":
    unittest.main()
