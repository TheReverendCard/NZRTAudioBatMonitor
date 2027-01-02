"""Optional timing controls for the existing combined SD/RT/Stream receiver."""
import argparse
from datetime import datetime, timezone
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile

# SHA-256 after normalising CRLF only.  The upgraded hash is the existing
# V3-UploadTiming candidate, which adds just one GET method.
BASE = "300ab0ee2af19cb32048edcc71a9b7f5bc4961014eb8dbfc9996d21cc13bfdea"
UPGRADED = "13c49f8697af412acf071e3b7fc82e50e7184d62a17e994a92f3b035924c99cb"
MODES = ("near-event", "morning")
MODULE = "nzrt_stream_receiver.py"


def digest(data):
    return sha256(data.replace(b"\r\n", b"\n")).hexdigest()


def patched(raw):
    marker = b"    def do_POST(self):"
    if digest(raw) != BASE or raw.count(marker) != 1:
        raise ValueError("Unexpected receiver version.  No patch applied.")
    method = Path(__file__).with_name("stream_timing.inc").read_bytes().replace(b"\r\n", b"\n")
    updated = raw.replace(marker, method + marker, 1)
    if digest(updated) != UPGRADED:
        raise ValueError("The timing route does not match the tested V3 receiver.")
    compile(updated, MODULE, "exec")
    return updated


def publish(path, data, expected=None):
    """Write in the same directory, then replace after checking any precondition."""
    with NamedTemporaryFile(dir=path.parent, delete=False) as f:
        tmp = Path(f.name)
    try:
        tmp.write_bytes(data)
        if tmp.read_bytes() != data:
            raise OSError("Temporary file could not be verified.")
        if expected is not None and path.read_bytes() != expected:
            raise ValueError("The receiver changed.  No patch applied.")
        os.replace(tmp, path)
        if path.read_bytes() != data:
            raise OSError("Published file could not be verified.")
    finally:
        tmp.unlink(missing_ok=True)


def receiver(path, action):
    if path.name != MODULE or path.is_symlink() or not path.is_file():
        raise ValueError("Select the installed nzrt_stream_receiver.py file.")
    raw = path.read_bytes()
    version = digest(raw)
    if version not in (BASE, UPGRADED):
        raise ValueError("Unrecognised Stream receiver.  No changes made.")
    if action == "check":
        if version == BASE:
            patched(raw)
            return "The installed source needs the optional timing route.  Patch verified in memory."
        return "The timing route is present in the source.  The running process has not been checked."
    backup = path.with_name(MODULE + ".before-upload-timing")
    if backup.is_symlink():
        raise ValueError("Refusing a linked backup.")
    if action == "install":
        if version == UPGRADED:
            return "The timing route is already present.  Nothing changed."
        data = patched(raw)
        if not backup.exists():
            with backup.open("xb") as f:
                f.write(raw)
        if backup.read_bytes() != raw:
            raise ValueError("The existing backup differs.  No patch applied.")
    elif action == "rollback":
        if version == BASE:
            return "Original module already present.  Nothing changed."
        data = backup.read_bytes()
        if digest(data) != BASE or patched(data) != raw:
            raise ValueError("The original backup does not match this installation.")
    else:
        raise ValueError("Choose check, install or rollback.")
    publish(path, data, raw)
    return "Receiver file verified.  Restart the usual combined Wi-Fi receiver once."


def timing(root, device, action):
    if not re.fullmatch(r"[0-9a-f]{12}", device):
        raise ValueError("Specify the recorder's 12 lowercase hexadecimal digits.")
    if root.name != "Stream" or not root.is_dir():
        raise ValueError("Use the existing WiFi_Backup/Stream directory.")
    folder = root / "UploadTiming"
    desired = folder / (device + ".mode")
    receipt = folder / (device + ".applied.json")
    if any(x.is_symlink() for x in (folder, desired, receipt)):
        raise ValueError("Refusing linked controls.")
    if action in MODES:
        folder.mkdir(exist_ok=True)
        publish(desired, action.encode("ascii"))
        return f"{device} requested {action}.  Await the next Wi-Fi polls, then check status."
    if action != "status":
        raise ValueError("Unknown timing operation.")
    if not desired.is_file():
        return f"{device} has no override.  The recorder retains its stored setting."
    mode = desired.read_bytes().decode("ascii")
    if mode not in MODES:
        raise ValueError("Invalid timing override.")
    if not receipt.is_file():
        return f"{device} requested {mode}.  No applied receipt yet."
    report = json.loads(receipt.read_text(encoding="utf-8-sig"))
    if not isinstance(report, dict) or report.get("mode") not in MODES or report.get("desired") not in MODES:
        raise ValueError("Invalid timing receipt.")
    checked = datetime.fromisoformat(report["checked_utc"])
    if checked.tzinfo is None:
        raise ValueError("Receipt has no time zone.")
    current = checked.timestamp() >= desired.stat().st_mtime and report["desired"] == mode
    state = "Confirmed" if current and report["mode"] == mode else "Pending"
    return (f"{state}.  {device} requested {mode}.  Last reported {report['mode']} "
            f"at {checked.astimezone(timezone.utc).isoformat()}.")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=("check", "install", "rollback", "status", *MODES))
    cli.add_argument("--device", help="12 lowercase hex digits from this recorder")
    cli.add_argument("--bat-root", type=Path, default=Path.home()/"Documents"/"Bat")
    cli.add_argument("--receiver", type=Path, help="Explicit nzrt_stream_receiver.py path")
    cli.add_argument("--stream-root", type=Path, help="Explicit WiFi_Backup/Stream directory")
    args = cli.parse_args()
    try:
        module_action = args.action in ("check", "install", "rollback")
        if module_action and (args.stream_root or args.device):
            cli.error("Use --receiver only for receiver operations.")
        if not module_action and (args.receiver or not args.device):
            cli.error("Use --device for timing operations and omit --receiver.")
        if not (args.receiver or args.stream_root):
            cfg = json.loads((args.bat_root/"bat_config.json").read_text(encoding="utf-8-sig"))["receiver"]
            if module_action:
                args.receiver = (args.bat_root / cfg["script"]).with_name(MODULE)
            else:
                args.stream_root = args.bat_root / (cfg.get("backup_root") or "WiFi_Backup") / "Stream"
        if module_action:
            print(receiver(args.receiver, args.action))
        else:
            print(timing(args.stream_root, args.device, args.action))
    except (OSError, KeyError, ValueError, TypeError) as exc:
        cli.error(str(exc))


if __name__ == "__main__":
    main()
