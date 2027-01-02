"""No port access. Mock the CLI and the board. Do not invoke the write tool."""
from pathlib import Path
from unittest.mock import patch
import tempfile, sys, json
sys.path.insert(0,str(Path(__file__).resolve().parent.parent))
import V2 as v
v.check_base()
flash=bytearray(b"\xff"*8388608)
def put(p,offset):
    data=p.read_bytes()
    flash[offset:offset+len(data)]=data
put(v.ORIGINAL,v.APP)
put(v.ARCHIVE/"Build/partitions.bin",0x8000)
v.backup_ok(flash,v.ORIGINAL.read_bytes())
for offset in (v.APP,0x8000):
    flash[offset]^=1
    try: v.backup_ok(flash,v.ORIGINAL.read_bytes())
    except RuntimeError:pass
    else:raise AssertionError("unexpected acceptance")
    flash[offset]^=1
with tempfile.TemporaryDirectory() as folder:
    v.PRIVATE=Path(folder)
    root=v.PRIVATE/v.STAMP()
    root.mkdir()
    (v.PRIVATE/"current.txt").write_text(root.name)
    img=root/"project/.pio/build"/v.ENV/"firmware.bin"
    img.parent.mkdir(parents=True)
    img.write_bytes(b"dummy")
    (root/"build.json").write_text(json.dumps(dict(build=v.AFTER,image_sha256=v.digest(img),overlay=v.digest(v.HERE/"overlay-files.json"))))
    history=[]
    def simulate(cmd,**unused):
        assert cmd[3]=="esptool"
        action=cmd[10]
        history.append(action)
        if action=="read-flash":Path(cmd[-1]).write_bytes(flash)
        else:assert cmd[-2]=="0x10000"
        return type("Result",(),{"returncode":0})()
    with patch.object(v,"inspect",return_value={"WORK":{"idle":"1","bench":"0","load":"0"},"DIAG":{"day_mode":"STANDBY"}}), \
         patch.object(v,"device",return_value="TEST"),patch.object(v.subprocess,"run",side_effect=simulate):
        with patch("builtins.input",return_value=""):
            try:v.change()
            except RuntimeError as e:assert "Cancelled" in str(e)
            else:raise AssertionError()
        assert history==["read-flash"]
        with patch("builtins.input",return_value=v.AFTER):v.change()
        assert history[-3:]==["read-flash","write-flash","verify-flash"]
        put(img,v.APP)
        with patch("builtins.input",return_value=v.BEFORE):v.change(True)
        assert history[-3:]==["read-flash","write-flash","verify-flash"]
print("PASS  simulated readback, wrong image, changed partitions, cancel, install and rollback. No hardware was accessed.")
