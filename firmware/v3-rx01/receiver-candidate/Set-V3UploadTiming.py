"""Set the V3 upload timing override for a bench or later installed receiver."""
import argparse, os, re, tempfile
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__)
p.add_argument("stream_root",type=Path,help="Receiver's WiFi_Backup/Stream directory")
p.add_argument("mode",choices=("near-event","morning"))
p.add_argument("--device",default="90ded83f1fb8",help="V3 ID; default Jesse's V3")
a=p.parse_args()
if not re.fullmatch(r"[0-9a-f]{12}",a.device): p.error("Expected a 12-character lowercase device ID")
if not a.stream_root.is_dir() or a.stream_root.name!="Stream": p.error("Select the existing receiver Stream directory")
control=a.stream_root/"UploadTiming"; control.mkdir(exist_ok=True)
with tempfile.NamedTemporaryFile(dir=control,delete=False) as f:
    tmp=Path(f.name); f.write(a.mode.encode("ascii"))
try:
    os.replace(tmp,control/(a.device+".mode"))
finally:
    tmp.unlink(missing_ok=True)
print("Desired mode queued:",a.mode,"; wait for the device's next authenticated Wi-Fi poll.")
print("Applied-mode receipt:",control/(a.device+".applied.json"))
