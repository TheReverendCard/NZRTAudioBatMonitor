"""Read nine original V2 components into a temporary host integration fixture."""
from pathlib import Path
import hashlib, json, struct, sys, wave
cases = [
 ("20261218", "31709", [-297], [0]),
 ("20270101", "1656", [735], [1]),
 ("20270101", "1752", [1278], [1]),
 ("20270101", "1770", [5187,4974,1765], [1,1,1]),
 ("20270101", "1780", [5550,5649,270], [1,1,1])]
def render(root, dest):
    for night, seq, peaks, decisions in cases:
        folder=root/night/("XiaoRT"+night)
        path,=folder.glob("*_"+seq+".wav")
        meta=json.loads(path.with_suffix(".rt.json").read_text(encoding="utf-8-sig"))
        parts=meta.get("components",[dict(offset=0,pcm_sha256=meta["pcm_sha256"])])
        assert len(parts)==len(peaks)
        with wave.open(str(path),"rb") as src:
            assert (src.getframerate(),src.getsampwidth(),src.getnchannels())==(192000,2,1)
            for part,p,u in zip(parts,peaks,decisions):
                src.setpos(int(part["offset"]))
                pcm=src.readframes(384000)
                assert len(pcm)==768000 and hashlib.sha256(pcm).hexdigest()==part["pcm_sha256"]
                dest.write(struct.pack("<iii",p,u,p>=1404))
                dest.write(pcm)
if __name__=="__main__":
    with Path(sys.argv[1]).open("xb") as f:
        render(Path.home()/"Documents"/"Bat",f)
