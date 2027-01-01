# SPDX-License-Identifier: GPL-3.0-only
"""Boot the actual r11 and r12 gateways over the same temporary NVS and files."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import gateway_health
import test_r8_device as harnesses

EXTRA = r"""
  else if (step=="controls") {
    assert(admin("rx wifi").find("wifi=idle")!=string::npos);
    assert(admin("rx line priority").find("bat=0 sprung=0 routine=30")!=string::npos);
    assert(admin("rx line priority 0 0 301").find("RX error")==0);
    assert(admin("rx line priority 4 0 2").find("RX error")==0);
    assert(admin("rx line priority 3 0 90").find("bat=3 sprung=0 routine=90")!=string::npos);
    const string fresh(64,'f');
    assert(admin("rx line replace 0 bench-bat01 spare36 "+fresh).find("RX error")==0);
    assert(admin("rx line replace 35 spare35 spare36 "+fresh).find("RX 36 bat spare36")==0);
    assert(admin("rx line show 35").find("paused")!=string::npos);
    assert(admin("rx line link 0").find("unknown")!=string::npos);
    assert(admin("rx line span 0 bench-bat01 60 3400").find("span=60")!=string::npos);
    assert(record(0,"TN1,4,1800000001,H,U,3805,0")=="R8 STORED "+bat+" 4");
    assert(record(0,"TN1,5,1800000061,H,U,3805,0")=="R8 STORED "+bat+" 5");
    assert(admin("rx line span 0").find("count=2")!=string::npos);
    assert(admin("rx line link 0").find("last-hop=-85 dBm snr=-1.25")!=string::npos);
    assert(line::nextBatch==tick+90000 && line::pending()==2);
    assert(record(0,"BA1,6,1800000062,3800")=="R8 STORED "+bat+" 6");
    assert(admin("rx line span 0").find("count=0")!=string::npos);
    assert(line::nextBatch==tick+3000 && line::pending()==3);
    assert(!line::stopLine(false));
    upload({{201,"STORED r1 1800000000"}});
    assert(line::fault && line::incident.queued==3 && line::pool.queued()==3 && lastResult==201);
  }
  else if (step=="preferences") {
    assert(admin("rx line priority").find("bat=3 sprung=0 routine=90")!=string::npos);
    assert(admin("rx line show 36").find("spare36 active")!=string::npos);
    assert(line::pending()==3 && !line::fault);
  }
"""
LEGACY = r"""
  else if (step=="fallback") {
    assert(ready && line::online() && line::pending()==3);
    assert(admin("rx line show 36").find("spare36 active")!=string::npos);
    assert(admin("rx line show 0").find("q=3 high=6 through=6")!=string::npos);
  }
"""


def source(new):
    code = harnesses.harness()
    marker = '  else if (step=="drained") {'
    assert code.count(marker) == 1
    if not new:
        return code.replace(marker, LEGACY + marker)
    code = code.replace('"line9err"};', '"line9err","r12boots","r12time"};')
    code = code.replace('direct,answer,sizeof answer)', 'direct,answer,sizeof answer,-85,-1.25f,siteUptimeSeconds())')
    return '#define SITE_R12 1\n' + code.replace(marker, EXTRA + marker) + r"""
bool siteAdminPathOK() { return true; }
void sitePacketTotals(uint32_t &rx,uint32_t &tx) { rx=123; tx=41; }
"""


@unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("g++"), "Linux gateway harness")
class R12DeviceTest(unittest.TestCase):
    def test_fallback_and_fault(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            for name in ("Arduino.h", "HTTPClient.h", "WiFi.h", "WiFiClientSecure.h",
                         "esp_system.h", "nvs.h", "SPIFFS.h", "mbedtls/md.h"):
                header = folder / name
                header.parent.mkdir(exist_ok=True)
                header.touch()
            for version in ("r11", "r12"):
                subprocess.run(["g++", "-std=c++17", "-I", tmp, "-I", str(Path(__file__).parent),
                                "-x", "c++", "-", "-lcrypto", "-o", str(folder / version)],
                               input=source(version == "r12"), text=True, check=True, timeout=60)

            def boot(version, step):
                result = subprocess.run([str(folder / version), step], cwd=folder, stdout=subprocess.PIPE,
                                        text=True, timeout=60)
                self.assertEqual(result.returncode, 0, (version, step))
                return [json.loads(line) for line in result.stdout.splitlines()]

            for a, b in (("r11", "r12"), ("r12", "r11")):
                first, = boot(a, "new")
                self.assertEqual(first["sequence"], 1)
                before, refused = boot(b, "recover")
                again, delayed, accepted, tank, health = boot(a, "after-hold")
                self.assertEqual([before, refused], [again, accepted])
                self.assertEqual(delayed["sequence"], 3)
                self.assertEqual(tank["event"], "TankReading")
                self.assertEqual(boot(b, "drained"), [])
                self.assertEqual(health.get("fw"), "D5-01-r12" if a == "r12" else None)
                if a == "r11":
                    for path in folder.glob("nv-*"):
                        path.unlink()
                    (folder / "temporary-line8.bin").unlink()
            self.assertEqual((health["lora_rx"], health["lora_tx"]), (123, 41))
            fault, = boot("r12", "controls")
            self.assertEqual((fault["fault"], fault["queued"]), ("other", 3))
            for message in (health, fault):
                self.assertLessEqual(len(json.dumps(message, separators=(",", ":"))), 768)
                with tempfile.TemporaryDirectory() as temp:
                    db = Path(temp) / "health.sqlite3"
                    db.touch()
                    opts = gateway_health.settings({"id": "r1"})
                    gateway_health.prepare(db, opts)
                    self.assertEqual(gateway_health.save(db, opts, message, message["sequence"])[0], 201)
            self.assertEqual(boot("r12", "preferences"), [])
            self.assertEqual(boot("r11", "fallback"), [])
