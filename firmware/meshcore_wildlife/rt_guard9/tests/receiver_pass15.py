"""Verify receiver and daily modules against synthetic temporary pass; no live receiver or data."""
import argparse,importlib.util,tempfile,pathlib,datetime,wave,hashlib,json,random
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--receiver',type=pathlib.Path,required=True)
parser.add_argument('--daily',type=pathlib.Path,required=True)
args=parser.parse_args()
root=args.receiver.resolve()
spec=importlib.util.spec_from_file_location('joinmod',root);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
daily=args.daily.resolve()
spec=importlib.util.spec_from_file_location('dailyjoin',daily);d=importlib.util.module_from_spec(spec);spec.loader.exec_module(d)
rate=192000; stride=311040; total=384000
rng=random.Random(315); raw=rng.randbytes((total+stride*11)*2)
assert m.overlap(raw[:total*2],raw[stride*2:(stride+total)*2])==72960
assert d.overlap(raw[:total*2],raw[stride*2:(stride+total)*2])==72960
with tempfile.TemporaryDirectory() as tmp:
 p=pathlib.Path(tmp); device=p/'RT_Clips'/'fixture123';folder=device/'20270103';folder.mkdir(parents=True);out=p/'RT_Joined'/'fixture123'
 dt=datetime.datetime(2027,1,3,2,25,42,tzinfo=datetime.timezone(datetime.timedelta(hours=13)))
 def make(seq,idx,session='abcd1234'):
  t=dt+datetime.timedelta(seconds=idx*1.62); t=t.replace(microsecond=0);clip=raw[stride*idx*2:(stride*idx+total)*2];path=folder/(t.strftime('%Y%m%d_%H%M%S')+f'_RT_{session}_2_{seq}.wav')
  with wave.open(str(path),'wb') as f:f.setparams((1,2,rate,0,'NONE','not compressed'));f.writeframes(clip)
  path.with_suffix('.json').write_text(json.dumps(dict(schema='nzrt-mlp-clip-1',source_device='Xiao RT',capture_valid=True,device_id=device.name,session=session,run=2,seq=seq,sample_rate=rate,utc_start=int(t.timestamp()),local_start=t.isoformat(),samples=total,pcm_sha256=hashlib.sha256(clip).hexdigest(),firmware='NZRT-J6-GUARD-9-PASS15')))
 # Mixed normal, continuation, natural (monotonic admission), intentionally created reverse order.
 for idx in reversed(range(9)):make(100+idx,idx)
 make(111,11)
 make(1,3,'abcd1235')
 r=m.scan(device,out,['20270103']);assert not r['issues'],r
 assert len(r['joins'])==1,r
 found=out/r['joins'][0];meta=json.loads((found/'sources.json').read_text());assert [x['sequence'] for x in meta['sources']]==list(range(100,109))
 wav=next(found.glob('*.wav'))
 with wave.open(str(wav),'rb') as f: audio=f.readframes(f.getnframes())
 assert audio==raw[:(total+8*stride)*2]
 assert m.scan(device,out,['20270103'])==r
 import sys
 sys.path.insert(0,str(daily.parent))
 remaining,products=d.prefer(p/'review',device,list(folder.glob('*.wav')))
 assert len(products)==1 and len(remaining)==2,(products,remaining)
 bmp=products[0]; receipt=json.loads(bmp.with_suffix('.rt.json').read_text())
 assert receipt['rt_event_id']=='ABCD1234:2:100';assert [int(x['file'].rsplit('_',1)[1].split('.')[0]) for x in receipt['components']]==list(range(100,109))
 with wave.open(str(bmp.with_suffix('.wav')),'rb') as f: assert f.readframes(f.getnframes())==audio
 d.validate(bmp.with_suffix('.wav'),receipt)
 r2,p2=d.prefer(p/'review',device,list(folder.glob('*.wav')));assert r2==remaining and p2==products
 print('PASS actual BatDaily prefer import, component hash validation, identity, repeat')
 print('PASS actual receiver scan, mixed IDs, reverse arrival, exact overlap, missing chunk and restart separation, idempotent rescan; bytes',len(audio))
