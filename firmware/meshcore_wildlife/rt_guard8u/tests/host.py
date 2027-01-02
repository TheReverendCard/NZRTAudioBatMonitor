"""Desktop USB, clock and selective-decision checks. No board, Wi-Fi or uploads."""
from pathlib import Path
import argparse
import io
import os
import random
import subprocess
import sys
import tempfile
import wave
import zipfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import prepare
from clock_retry import simulate

def compile_test(compiler, folder, name, paths, includes):
    exe = folder / (name + ('.exe' if os.name == 'nt' else ''))
    if Path(compiler).stem.lower() == 'cl':
        cmd = [compiler, '/nologo', '/std:c++17', '/EHsc', '/O2', '/fp:precise', '/Fe:'+str(exe)]
        cmd += ['/I'+str(f) for f in includes]
    else:
        cmd = [compiler, '-std=c++17', '-O2', '-ffp-contract=off', '-o', str(exe)]
        cmd += ['-I'+str(f) for f in includes]
    subprocess.run(cmd + [str(f) for f in paths], cwd=folder, check=True)
    return exe

def clips(folder):
    if folder:
        for wav in sorted(folder.rglob('*.wav')):
            with wave.open(str(wav),'rb') as f:
                if f.getparams()[:4] != (1, 2, 192000, 384000):
                    continue
                data = f.readframes(384000)
                if len(data)!=768000:
                    raise ValueError('Incomplete WAV in replay input')
                yield data
    else:
        yield bytes(768000)
        yield random.Random(123).randbytes(768000)

def run(compiler, folder):
    simulate()
    prepare.verify()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        mock = ROOT/'tests/usb'
        nz = ROOT/'overlay/nzrt'
        uac = nz/'usb'
        # Verify assembly without reading any user's configuration.
        sample = work/'sample.h'
        sample.write_text('// synthetic assembly fixture\n',encoding='ascii')
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, 'w') as z:
            z.writestr('src/Mesh.cpp','// synthetic assembly fixture\n')
        prepare.prepare(work/'project',sample,archive)
        for path in prepare.verify().values():
            assert path.read_bytes() == (work/'project'/path.relative_to(ROOT/'overlay')).read_bytes()
        test = work/'usb_test.cpp'
        test.write_bytes((mock/'host.cc.in').read_bytes())
        exe = compile_test(compiler, work, 'mic', [test, uac/'USBAudioCard.cpp'], [mock,uac])
        subprocess.run([str(exe)],cwd=work,check=True)
        subprocess.run([sys.executable, str(ROOT/'tests/derive.py'), str(work)],check=True)
        exe = compile_test(compiler,work,'scores',[ROOT/'tests/decision.cpp'],[work,nz])
        count = used = mismatches = 0
        with subprocess.Popen([str(exe)],cwd=work,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
            for clip in clips(folder):
                proc.stdin.write(clip)
                proc.stdin.flush()
                row = proc.stdout.readline().decode('ascii').strip().split(',')
                if len(row) != 10:
                    raise RuntimeError('Incomplete test output')
                count += 1
                used += int(row[3])
                mismatches += int(row[0])+int(row[4])+int(row[5])
            proc.stdin.close()
            if proc.wait() or not count or mismatches:
                raise RuntimeError('No samples, mismatched decisions/frames, or scorer failure')
        print('Matched frames and selective decisions across', count, 'clips.')
        print('PulseMix blocks used',used,'of',count*4)

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--compiler',default='c++')
    p.add_argument('--recordings',type=Path,help='Optional local directory of two-second, 192 kHz mono PCM16 WAVs')
    args=p.parse_args()
    run(args.compiler,args.recordings)
