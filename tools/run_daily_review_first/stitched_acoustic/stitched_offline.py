"""Local-only report worker. Start with the BatDaily Python using -I -S -B."""
import sys


def offline(event, arguments):
    if event.startswith("socket.") or event in {"subprocess.Popen", "os.system", "os.startfile", "os.exec", "os.spawn"}:
        raise PermissionError("The stitched timeline worker only reads local acoustic sources")


if __name__ == "__main__":
    sys.addaudithook(offline)
    from pathlib import Path
    import runpy
    import sysconfig
    here = Path(__file__).resolve().parent
    # -S skips third-party startup hooks. Windows venv packages are adjacent to Scripts.
    packages = Path(sys.executable).resolve().parent.parent / "Lib" / "site-packages"
    sys.path.extend([str(here), str(packages), sysconfig.get_path("purelib")])
    runpy.run_path(str(here / "stitched_daily.py"), run_name="__main__")
