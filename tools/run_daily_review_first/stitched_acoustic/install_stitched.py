"""Install only the daily report hook and its four local reporting files."""
import argparse
import ast
from pathlib import Path
import subprocess
import sys
from tempfile import NamedTemporaryFile
import os

HERE = Path(__file__).resolve().parent
FILES = ("stitched_daily.py", "stitched_geometry.py", "stitched_view.html", "stitched_offline.py")
MARKER = "# Stitched acoustic timeline after successful daily reporting"
HOOK = '''        # Stitched acoustic timeline after successful daily reporting
        try:
            import subprocess as stitched_process
            import sys as stitched_sys
            stitched_worker = Path(__file__).resolve().parent / "stitched_acoustic" / "stitched_offline.py"
            stitched_process.run([stitched_sys.executable, "-I", "-S", "-B", "-u", str(stitched_worker),
                                  "--root", str(root)], check=True)
        except (OSError, stitched_process.CalledProcessError) as exc:
            print(f"Stitched acoustic timeline could not refresh: {exc}", flush=True)
'''


def patched(data):
    raw = data.decode("utf-8")
    eol = "\r\n" if "\r\n" in raw else "\n"
    text = raw.replace("\r\n", "\n")
    hook = HOOK
    if hook in text:
        return data
    anchor = "        open_report_pages(root)\n"
    lines = text.splitlines(keepends=True)
    if lines.count(anchor) != 1 or MARKER in text:
        raise ValueError("Cannot identify the successful daily report hook in this version.")
    lines.insert(lines.index(anchor), hook)
    result = "".join(lines)
    ast.parse(result.lstrip("\ufeff"))
    return result.replace("\n", eol).encode("utf-8")


def install(root):
    tool = root / "BatDailyTool"
    daily = tool / "review_first_daily.py"
    for name in ("Run Acoustic Match Review.bat", "acoustic_review.py", "acoustic_pairs.py"):
        if not (tool / name).is_file():
            raise FileNotFoundError(tool / name)
    before = daily.read_bytes()
    after = patched(before)
    dst = tool / "stitched_acoustic"
    dst.mkdir(exist_ok=True)
    for name in FILES:
        data = (HERE / name).read_bytes()
        if not (dst / name).exists() or data != (dst / name).read_bytes():
            replace(dst / name, data)
    if after != before:
        backup = daily.with_suffix(".py.before-stitched")
        if not backup.exists():
            with backup.open("xb") as out:
                out.write(before)
        if daily.read_bytes() != before:
            raise RuntimeError("The daily runner changed during installation. Run the installer again.")
        replace(daily, after)
    return dst


def replace(path, data):
    with NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
    try:
        tmp.write_bytes(data)
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, default=Path.home() / "Documents" / "Bat")
    p.add_argument("--install-only", action="store_true")
    a = p.parse_args()
    root = a.root.resolve()
    dest = install(root)
    print("Installed daily stitched timeline in", dest, flush=True)
    if not a.install_only:
        python = root / "BatDailyTool" / ".venv" / "Scripts" / "python.exe"
        subprocess.run([str(python) if python.exists() else sys.executable, "-I", "-S", "-B", "-u",
                        str(dest / "stitched_offline.py"), "--root", str(root)], check=True)
