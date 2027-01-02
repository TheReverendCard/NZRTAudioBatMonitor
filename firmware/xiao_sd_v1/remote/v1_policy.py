"""Shared, self-contained V1 policy checks and authenticated GET extension."""
import json
import os
from datetime import datetime, timezone
from pathlib import Path
from tempfile import NamedTemporaryFile

V1_MODES = ("near-event", "strict-night", "morning")
V1_DEFAULT = dict(version=1, revision=0, mode="near-event", pulse_milli=38009,
                  notifications_enabled=False, v3_threshold=2000, freshness_seconds=120)


def v1_check(obj, *, applied=False):
    if type(obj) is not dict or obj.keys() != V1_DEFAULT.keys():
        raise ValueError("Expected exactly the V1 policy fields.")
    if obj["mode"] not in V1_MODES or type(obj["notifications_enabled"]) is not bool:
        raise ValueError("Invalid mode or notification switch.")
    for name, low, high in (("version", 1, 1), ("revision", int(not applied), 2147483647),
                            ("pulse_milli", 1, 1000000), ("v3_threshold", 1, 10000),
                            ("freshness_seconds", 1, 300)):
        if type(obj[name]) is not int or not low <= obj[name] <= high:
            raise ValueError(f"{name} must be an integer in {low}..{high}.")
    return obj


def v1_wire(obj):
    p = v1_check(obj, applied=True)
    return (f"P1,{p['revision']},{p['mode']},{p['pulse_milli']},"
            f"{int(p['notifications_enabled'])},{p['v3_threshold']},{p['freshness_seconds']}")


def v1_parse(text):
    if not isinstance(text, str) or len(text) >= 64:
        raise ValueError("Invalid applied report.")
    tag, rev, mode, pulse, enabled, score, age = text.split(",")
    obj = dict(version=1, revision=int(rev), mode=mode, pulse_milli=int(pulse),
               notifications_enabled=enabled == "1", v3_threshold=int(score),
               freshness_seconds=int(age))
    if v1_wire(obj) != text:
        raise ValueError("Noncanonical applied report.")
    return obj


def v1_json(path):
    def unique(pairs):
        obj = dict(pairs)
        if len(pairs) != len(obj):
            raise ValueError("Duplicate JSON field.")
        return obj
    with path.open("rb") as f:
        raw = f.read(4097)
    if len(raw) > 4096:
        raise ValueError("Oversized policy or receipt.")
    try:
        return json.loads(raw.decode("utf-8-sig"), object_pairs_hook=unique)
    except RecursionError as exc:
        raise ValueError("Malformed policy.") from exc


def v1_route(handler, control, device):
    # Called after existing bearer and X-Device validation, before legacy .mode lookup.
    if handler.headers.get("X-V1-Policy") != "1":
        return handler.reply(422, "unsupported policy")
    try:
        applied = v1_parse(handler.headers.get("X-V1-Applied"))
    except ValueError:
        return handler.reply(422, "invalid applied policy")
    desired = control / (device + ".policy.json")
    receipt = control / (device + ".policy.applied.json")
    try:
        if any(path.is_symlink() for path in (control, desired, receipt)):
            return handler.reply(422, "invalid policy path")
        try:
            request = v1_check(v1_json(desired))
        except FileNotFoundError:
            request = None
    except ValueError:
        return handler.reply(422, "invalid policy")
    except OSError:
        return handler.reply(503, "control unavailable")
    try:
        with handler.server.commit_lock:
            control.mkdir(exist_ok=True)
            data = dict(applied=applied, desired=request, checked_utc=datetime.now(timezone.utc).isoformat())
            with NamedTemporaryFile(dir=control, delete=False) as f:
                tmp = Path(f.name)
            try:
                tmp.write_text(json.dumps(data, sort_keys=True) + "\n", encoding="utf-8")
                os.replace(tmp, receipt)
            finally:
                tmp.unlink(missing_ok=True)
    except OSError:
        pass  # Receipts are diagnostics. A held receipt must not block a valid command.
    if request is None:
        return handler.reply(404, "no override")
    return handler.reply(200, v1_wire(request))

