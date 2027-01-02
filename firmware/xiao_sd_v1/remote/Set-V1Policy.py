"""Manage V1.0.17 policy on the existing local combined receiver."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import runpy
from types import SimpleNamespace

HERE = Path(__file__).resolve().parent
timing = SimpleNamespace(**runpy.run_path(str(HERE / "Set-UploadTiming.py")))
v1 = SimpleNamespace(**runpy.run_path(str(HERE / "v1_policy.py")))
SD = "receiver.py"
ORIGINAL_SD = "a28d5bddbc559cf48284dc840ed182e1c4da49c2a227c5f1dc514d2226cfaa49"
LIVE_SD = "6f49f57b55fdd11a82d0f0a330a7fb46300513017b85fc54fe3df761f006c071"
STREAM_POLICY = "9acc7a41b866da1dbf60005cf4a4e3b115c585413108e0e973a76c16ac31f99e"
BEFORE = ".before-v1-policy"

# Preserve immutable receipt identity across an ACK loss and daytime retry.
# Live describes the first successful transfer, never the most recent retry.
LIVE_RECEIPT = b"""                    receipt = folder/(name+'.json')
                    if receipt.exists():
                        try:
                            previous = json.loads(receipt.read_bytes())
                        except ValueError:
                            raise FileExistsError('Invalid existing receipt')
                        if not isinstance(previous,dict):
                            raise FileExistsError('Invalid existing receipt')
                        for key in ('live','firmware'):
                            if key in previous:
                                meta[key] = previous[key]
                            elif key == 'live':
                                meta.pop(key,None)
                    elif self.headers.get('X-Live') is not None:
                        meta['live'] = self.headers.get('X-Live') == '1'
                    publish(receipt,(json.dumps(meta,sort_keys=True,indent=2)+'\\n').encode())"""


def patch_sd(raw):
    old = b"                    publish(folder/(name+'.json'),(json.dumps(meta,sort_keys=True,indent=2)+'\\n').encode())"
    if timing.digest(raw) != ORIGINAL_SD or raw.count(old) != 1:
        raise ValueError("Unknown SD receiver.")
    return raw.replace(old, LIVE_RECEIPT, 1)


def patch_stream(raw):
    data = timing.patched(raw) if timing.digest(raw) == timing.BASE else raw
    if timing.digest(data) != timing.UPGRADED:
        raise ValueError("Unknown Stream receiver.")
    marker = b'class Receiver(BaseHTTPRequestHandler):'
    after = b'        control = self.server.root / "UploadTiming"'
    addition = b'\n        if "X-V1-Policy" in self.headers:\n            return v1_route(self, control, device)'
    if data.count(marker) != 1 or data.count(after) != 1:
        raise ValueError("Unrecognised timing handler.")
    api = (HERE / "v1_policy.py").read_bytes().replace(b"\r\n", b"\n")
    return data.replace(marker, api + b"\n\n" + marker, 1).replace(after, after + addition, 1)


def install(sd, action):
    if action not in ("check", "install", "rollback") or sd.name != SD:
        raise ValueError("Use the combined receiver.py entry point.")
    targets = ((sd.with_name(timing.MODULE), STREAM_POLICY, patch_stream), (sd, LIVE_SD, patch_sd))
    changes = []
    # Preflight both files and backups before replacing either.
    for path, upgraded, build in targets:
        backup = path.with_name(path.name + BEFORE)
        if path.is_symlink() or backup.is_symlink():
            raise ValueError("Refusing linked receiver or backup.")
        raw = path.read_bytes()
        installed = timing.digest(raw) == upgraded
        if installed:
            if action != "rollback":
                continue
            data = backup.read_bytes()
            if build(data) != raw:
                raise ValueError("Backup does not match the installed adapter.")
        else:
            data = build(raw)
            if timing.digest(data) != upgraded:
                raise ValueError("Patch failed verification.")
            if action == "rollback":
                continue
            if backup.exists() and backup.read_bytes() != raw:
                raise ValueError("Different pre-existing backup.")
        compile(data, path.name, "exec")
        changes.append((path, backup, raw, data))
    if action == "check":
        return ("Verified in memory.  Would update " + ", ".join(c[0].name for c in changes)
                if changes else "Both adapters are present in the source.  Process not checked.")
    if not changes:
        return "Already in requested state.  Nothing changed."
    if action == "install":
        for path, backup, raw, data in changes:
            if not backup.exists():
                with backup.open("xb") as f:
                    f.write(raw)
            if backup.read_bytes() != raw:
                raise ValueError("Backup failed verification.")
    changed = []
    try:
        for path, backup, raw, data in changes:
            timing.publish(path, data, raw)
            changed.append((path, raw, data))
    except (OSError, ValueError):
        for path, raw, data in reversed(changed):
            timing.publish(path, raw, data)
        raise
    return "Source verified.  Restart the combined receiver once."


def policy(root, device, action, updates=None):
    if root.name != "Stream" or not root.is_dir() or not re.fullmatch("[0-9a-f]{12}", device):
        raise ValueError("Use the existing Stream directory and a lowercase 12-hex device ID.")
    folder = root / "UploadTiming"
    path = folder / (device + ".policy.json")
    receipt = folder / (device + ".policy.applied.json")
    if any(p.is_symlink() for p in (folder, path, receipt)):
        raise ValueError("Refusing linked controls.")
    desired = v1.v1_check(v1.v1_json(path)) if path.exists() else None
    applied = stamp = reported = None
    if receipt.exists():
        data = v1.v1_json(receipt)
        applied = v1.v1_check(data["applied"], applied=True)
        reported = data["desired"]
        if reported is not None:
            v1.v1_check(reported)
        stamp = datetime.fromisoformat(data["checked_utc"])
        if stamp.tzinfo is None:
            raise ValueError("Receipt timestamp missing timezone.")
    if action == "status":
        state = "No override" if not desired else "Pending"
        if desired and applied:
            if desired == reported == applied and stamp.timestamp() >= path.stat().st_mtime:
                state = "Confirmed"
            elif applied["revision"] >= desired["revision"] and desired != applied:
                state = "Superseded or conflicting.  Use set to issue a newer revision"
        return json.dumps(dict(state=state, desired=desired, applied=applied, device=device,
                               checked_utc=stamp.astimezone(timezone.utc).isoformat() if stamp else None), indent=2)
    if action not in ("set", "defaults") or (action == "set" and not updates):
        raise ValueError("Specify at least one setting, or use defaults.")
    if updates and set(updates) - (v1.V1_DEFAULT.keys() - {"version", "revision"}):
        raise ValueError("Unsupported setting.")
    latest = max((p for p in (applied, desired, v1.V1_DEFAULT) if p), key=lambda p: p["revision"])
    new = dict(v1.V1_DEFAULT if action == "defaults" else latest)
    new.update(updates or {})
    new["revision"] = latest["revision"] + 1
    v1.v1_check(new)
    folder.mkdir(exist_ok=True)
    timing.publish(path, (json.dumps(new, indent=2) + "\n").encode("ascii"))
    return f"Requested {device} {v1.v1_wire(new)}.  Use status after subsequent check-ins."


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("action", choices=("check", "install", "rollback", "status", "set", "defaults"))
    cli.add_argument("--device")
    cli.add_argument("--receiver", type=Path, help="Combined receiver.py path")
    cli.add_argument("--stream-root", type=Path)
    cli.add_argument("--bat-root", type=Path, default=Path.home() / "Documents" / "Bat")
    cli.add_argument("--mode", choices=v1.V1_MODES)
    cli.add_argument("--pulse-milli", type=int)
    cli.add_argument("--alerts", choices=("on", "off"))
    cli.add_argument("--v3-threshold", type=int)
    cli.add_argument("--freshness-seconds", type=int)
    args = cli.parse_args()
    try:
        updates = {k: getattr(args, k) for k in ("mode", "pulse_milli", "v3_threshold", "freshness_seconds")
                   if getattr(args, k) is not None}
        if args.alerts is not None:
            updates["notifications_enabled"] = args.alerts == "on"
        module = args.action in ("check", "install", "rollback")
        if updates and args.action != "set":
            cli.error("Settings require the set action.")
        if module and (args.stream_root or args.device):
            cli.error("Use --receiver only for receiver operations.")
        if not module and (args.receiver or not args.device):
            cli.error("Use --device for policy operations.")
        if not (args.receiver or args.stream_root):
            cfg = json.loads((args.bat_root / "bat_config.json").read_text(encoding="utf-8-sig"))["receiver"]
            args.receiver = args.bat_root / cfg["script"]
            args.stream_root = args.bat_root / (cfg.get("backup_root") or "WiFi_Backup") / "Stream"
        print(install(args.receiver, args.action) if module else
              policy(args.stream_root, args.device, args.action, updates))
    except (OSError, KeyError, ValueError, TypeError) as exc:
        cli.error(str(exc))


if __name__ == "__main__":
    main()

