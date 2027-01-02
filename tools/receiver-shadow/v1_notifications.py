"""Local V1 policy and opt-in Windows notification adapter. No network calls."""
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import subprocess

PRIORITY = 38.009174833370665
NOTIFY = 2000
FRESH_SECONDS = 120


@dataclass(frozen=True)
class Policy:
    status: str = "missing"
    revision: int = 0
    mode: str = "unknown"
    priority: float = PRIORITY
    threshold: int = NOTIFY
    freshness: int = FRESH_SECONDS
    enabled: bool = False
    changed_us: int = 0


def unique_fields(pairs):
    result = dict(pairs)
    if len(pairs) != len(result):
        raise ValueError("Duplicate JSON key")
    return result


def read_policy(directory, device):
    path = directory / (device + ".policy.json")
    try:
        stat = path.stat()
        if path.is_symlink() or not path.is_file() or stat.st_size > 4096:
            raise ValueError
        data = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_fields)
        bounds = {"version": (1, 1), "revision": (1, 2147483647), "pulse_milli": (1, 1000000),
                  "v3_threshold": (1, 10000), "freshness_seconds": (1, 300)}
        if not isinstance(data, dict) or set(data) != set(bounds) | {"notifications_enabled", "mode"}:
            raise ValueError
        for key, (lo, hi) in bounds.items():
            if type(data[key]) is not int or not lo <= data[key] <= hi:
                raise ValueError
        if (type(data["notifications_enabled"]) is not bool or
                data["mode"] not in ("near-event", "strict-night", "morning") or
                stat.st_mtime_ns != path.stat().st_mtime_ns):
            raise ValueError
        milli = data["pulse_milli"]
        return Policy("ok", data["revision"], data["mode"],
                      PRIORITY if milli == 38009 else milli / 1000, data["v3_threshold"],
                      data["freshness_seconds"], data["notifications_enabled"], stat.st_mtime_ns // 1000)
    except FileNotFoundError:
        return Policy()
    except (OSError, ValueError, RecursionError):
        return Policy("invalid")


def eligibility(policy, meta, capture, received, now, started, hit, armed):
    """A positive score cannot by itself authorise a notification."""
    if started is None:
        return "replay"
    if capture > now or received > now or capture > received:
        return "future_time"
    if capture < started or received < started:
        return "backlog"
    if now - capture > policy.freshness * 1_000_000:
        return "stale"
    if hit is None:
        return "unknown"
    if not hit:
        return "below_alert"
    if policy.status != "ok":
        return "policy_" + policy.status
    if policy.changed_us > capture:
        return "policy_changed"
    version = re.fullmatch(r"XiaoSD-(\d+)\.(\d+)\.(\d+)", meta.get("firmware", ""))
    if not version or tuple(map(int, version.groups())) < (1, 0, 17):
        return "legacy"
    if (policy.mode == "morning" or meta.get("live") is not True or
            meta.get("source") != "RAM WiFi backup; not a species label"):
        return "non_live"
    if not policy.enabled or not armed:
        return "disabled"
    return "eligible"


# Submit a fixed, noninteractive message from the current user's Windows PowerShell.
# No filenames, identifiers, user input, audio or URLs are embedded in the script.
TOAST = r"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
if (-not [System.Environment]::UserInteractive) { throw 'Interactive Windows desktop required' }
$icon = New-Object System.Windows.Forms.NotifyIcon
try {
    $icon.Icon = [System.Drawing.SystemIcons]::Information
    $icon.Text = 'V1 Bat Monitor'
    if ([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() -ge DEADLINE_MS) { throw 'Expired' }
    $icon.Visible = $true
    $icon.ShowBalloonTip(6000, 'V1 Bat Monitor', 'Possible bat call. Review the new recording.', [System.Windows.Forms.ToolTipIcon]::Info)
    Start-Sleep -Milliseconds 6500
}
finally {
    $icon.Visible = $false
    $icon.Dispose()
}
"""


def windows_toast(deadline_us):
    if os.name != "nt":
        raise OSError("Requires an interactive Windows session")
    powershell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    command = TOAST.replace("DEADLINE_MS", str(int(deadline_us // 1000)))
    subprocess.run([str(powershell), "-NoLogo", "-NoProfile", "-NonInteractive", "-Command", command],
                   creationflags=subprocess.CREATE_NO_WINDOW, timeout=15, check=True,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
