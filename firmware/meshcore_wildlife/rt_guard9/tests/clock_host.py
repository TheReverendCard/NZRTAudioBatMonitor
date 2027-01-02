"""Compile the release clock state machine with mock peripherals and no hardware."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def run(source, header, compiler):
    tests = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(dir=tests) as directory:
        work = Path(directory)
        for path in (source, header, tests/'ClockHost.cpp'):
            shutil.copyfile(path, work/path.name)
        for filename in ('WildlifeJournal.h', 'WildlifeUpload.h', 'WiFi.h', 'Preferences.h',
                         'SPIFFS.h', 'esp_sntp.h', 'Arduino.h', 'Mesh.h'):
            (work/filename).write_text('// Replaced in ClockHost.cpp\n', encoding='ascii')
        if Path(compiler).stem.lower() == 'cl':
            (work/'sys').mkdir()
            (work/'sys/time.h').write_text('// Mocked in ClockHost.cpp\n', encoding='ascii')
            exe = work/'clock.exe'
            cmd = [compiler, '/nologo', '/O2', '/EHsc', '/std:c++17', '/I.',
                   'ClockHost.cpp', '/Fe:' + str(exe)]
        else:
            exe = work/'clock'
            cmd = [compiler, '-O2', '-std=c++11', '-I.', 'ClockHost.cpp', '-o', str(exe)]
        subprocess.run(cmd, cwd=work, check=True)
        subprocess.run([str(exe)], cwd=work, check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Folder containing release WildlifeTime.cpp')
    parser.add_argument('--header', type=Path, help='Path to original WildlifeTime.h if separate')
    parser.add_argument('--compiler', default='c++')
    opts = parser.parse_args()
    run(opts.source/'WildlifeTime.cpp', opts.header or opts.source/'WildlifeTime.h', opts.compiler)
