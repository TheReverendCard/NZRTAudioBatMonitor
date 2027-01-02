"""Desktop USB, clock and selective-decision checks. No board, Wi-Fi or uploads."""
from pathlib import Path
import argparse
import io
import os
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import prepare
import clock_host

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

def run(compiler, folder):
    prepare.verify()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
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
        exe = compile_test(compiler, work, 'pass15', [ROOT/'tests/pass15.cpp'], [nz])
        subprocess.run([str(exe)],cwd=work,check=True)
    clock_host.run(nz/'WildlifeTime.cpp', nz/'WildlifeTime.h', compiler)
    subprocess.run([sys.executable, '-B', str(ROOT/'tests/journal_host.py'), '--compiler', compiler], check=True)
    reference = ROOT.parent/'rt_guard8u'/'overlay/nzrt'
    cmd = [sys.executable, '-B', str(ROOT/'tests/run_scoring.py'), str(reference), str(nz), '--compiler', compiler]
    if folder:
        cmd.extend(['--recordings', str(folder.resolve())])
    subprocess.run(cmd, check=True)

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--compiler',default='c++')
    p.add_argument('--recordings',type=Path,help='Optional local directory of two-second, 192 kHz mono PCM16 WAVs')
    args=p.parse_args()
    run(args.compiler,args.recordings)
