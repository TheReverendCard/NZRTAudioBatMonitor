"""Offline V2 firmware metadata check with the local production decoder and joiner, synthetic PCM only."""
import io
import json
from contextlib import redirect_stdout
from pathlib import Path
import random
import struct
import sys
import tempfile
import threading
from types import SimpleNamespace as NS
from unittest.mock import Mock
import wave
import importlib.util

def module(p):
    spec=importlib.util.spec_from_file_location(p.stem, p)
    mod=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod

class Base:
    def reply(self, code, body):
        return (code, body)

def fnv(samples):
    h=2166136261
    for x in samples:
        h=((h^x)*16777619)&0xffffffff
    return f'{h:08x}'

def pack(samples):
    assert len(samples)==768000
    data=struct.unpack('<384000h',samples)
    out=bytearray(struct.pack('<4sI',b'RTB1',len(data)))
    for i in range(0,len(data),256):
        block=data[i:i+256]
        lo=min(block)
        width=(max(block)-lo).bit_length()
        out+=struct.pack('<hB',lo,width)
        n=sum((x-lo)<<(width*j) for j,x in enumerate(block))
        out+=n.to_bytes(32*width,'little')
    return bytes(out)

def run(root,bat):
    cfg=json.loads((bat/'bat_config.json').read_text(encoding='utf-8-sig'))
    ext=module(bat/'RT_MLP_Update'/'receiver_extension.py')
    join=module(Path(cfg['receiver']['script']).with_name('v2_join.py'))
    def publish(path,data):
        if path.exists() and path.read_bytes()!=data:
            raise FileExistsError(path.name)
        path.write_bytes(data)
    typ=ext.extended_handler(NS(Handler=Base,publish=publish,fnv=fnv),root/'model')
    h=typ()
    h.connection=Mock()
    h.server=NS(root=root,tokens=['fixture'],commit_lock=threading.Lock())
    h.path='/rt-clip'
    fw='NZRT-J6-GUARD-7T'
    device='aabbccddeeff'
    rng=random.Random(27)
    frames=bytes(x for b in rng.randbytes(748800) for x in (b,0))
    for seq,pcm,enc in [(1,frames[:768000],'raw'),(3,frames[-768000:],'rtpcm1')]:
        utc=1800000000+(seq-1)
        body=pcm if enc=='raw' else pack(pcm)
        digest=fnv(pcm)
        h.headers={'X-Device':device,'X-FNV1a':digest,'X-Sample-Rate':'192000',
                   'X-Firmware':fw,'X-Model':'builtin-wav-mlp-v01','X-First-Pass':'evolved','X-Capture-Valid':'1',
                   'X-Name':f'{utc}_abc12345_10_{seq}.wav','Content-Length':str(len(body)),
                   'Authorization':'Bearer fixture'}
        if enc!='raw':
            h.headers.update({'X-PCM-Encoding':enc,'X-PCM-Bytes':str(len(pcm))})
        h.rfile=io.BytesIO(body)
        with redirect_stdout(io.StringIO()):
            res=h.do_POST()
        assert res==(200,'OK '+digest),res
    inbound=root/'RT_Clips'/device
    files=sorted(inbound.glob('*/*.wav'))
    assert len(files)==2
    reviews=[join.read_clip(path)[0] for path in files]
    assert [x['transport_encoding'] for x in reviews]==['raw','rtpcm1']
    assert all(x['firmware']==fw and x['first_pass']=='evolved' and x['samples']==384000 for x in reviews)
    out=root/'RT_Joined'/device
    with redirect_stdout(io.StringIO()):
        result=join.scan(inbound,out,[files[0].parent.name])
    assert len(result['joins'])==1 and not result['issues'],result
    with wave.open(str(next(out.rglob('*.wav'))),'rb') as merged:
        assert merged.readframes(merged.getnframes())==frames
    print('PASS receiver raw + RTPCM1, metadata & ACKs, seq gap, 100 ms overlap, joined PCM exact')

with tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parent) as tmp:
    run(Path(tmp),Path(sys.argv[1]))
