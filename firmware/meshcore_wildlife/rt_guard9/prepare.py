"""Create a fresh local project using the pinned MeshCore source. No USB access."""
from pathlib import Path
import argparse
import hashlib
import io
import json
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parent
REV = '81dbae592ffad40b4212bc0b37e82b38da08f4bc'
ENV = 'NZRT_Xiao_S3_WIO_wildlife_repeater'


def verify():
    manifest = json.loads((ROOT/'sources.json').read_text(encoding='utf8'))
    files = {f.relative_to(ROOT).as_posix(): f for f in (ROOT/'overlay').rglob('*') if f.is_file()}
    if sorted(files) != sorted(manifest):
        raise ValueError("Unexpected or missing public source. Keep local settings outside overlay.")
    for name, file in files.items():
        raw = file.read_bytes().replace(b'\r\n', b'\n')
        if hashlib.sha256(raw).hexdigest() != manifest[name]:
            raise ValueError("Source differs from the release manifest: " + name)
    return files


def prepare(dest, settings, sources):
    files = verify()
    if dest.exists() or ROOT == dest or ROOT in dest.parents:
        raise ValueError("Choose a new project directory outside the source package.")
    if settings.resolve() == (ROOT/'V2Local.example.h').resolve() or ROOT in settings.resolve().parents:
        raise ValueError("Keep your edited local settings outside the public source package.")
    config = settings.read_bytes()
    if not config:
        raise ValueError("Missing local configuration.")
    with zipfile.ZipFile(sources) as z:
        for member in z.infolist():
            target = (dest / member.filename).resolve()
            if dest.resolve() not in target.parents or member.filename.startswith(('.git/', '.pio/')):
                raise ValueError("Invalid upstream archive entry.")
        dest.mkdir(parents=True)
        z.extractall(dest)
    # The repository's stock build includes platformio.local.ini. Keep
    # target-specific build overrides there, leaving other targets alone.
    for name, file in files.items():
        path = dest / file.relative_to(ROOT/'overlay')
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(file, path)
    local = dest/'nzrt/V2Local.h'
    with local.open('xb') as f:
        f.write(config)
    print("Prepared private project", dest)
    print("Build with PlatformIO in that folder using pio run -e", ENV)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('meshcore', type=Path, help='Local clone of meshcore-dev/MeshCore containing the pinned commit')
    parser.add_argument('settings', type=Path, help='Your private copy of V2Local.example.h')
    parser.add_argument('destination', type=Path, help='New, private output directory')
    args = parser.parse_args()
    archive = subprocess.check_output(['git', '-C', str(args.meshcore), 'archive', '--format=zip', REV])
    prepare(args.destination.resolve(), args.settings.resolve(), io.BytesIO(archive))
