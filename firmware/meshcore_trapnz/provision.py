#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Set up a D5-01-r5 over trusted local USB, or print a public receiver plan.

Use Python 3.10+ with receiver.py in the same directory.  For USB, install
pyserial and specify --serial with either --peer (up to four times) or
--receiver-only for a gateway with no sensor bindings.  Supply the receiver
root directory via --config-dir, even after rotating its TLS certificate.
Without --wifi-file both values are prompted privately.  A UTF-8 Wi-Fi file
has exactly two lines, SSID then password, either literal or labelled
SSID=... and Password=... (colon also accepted).  Do not quote the values.
Use literal lines for leading or trailing spaces.  Do not record USB traffic.

This only saves gateway settings.  Leave admin credentials unchanged.  Authorise
each sensor separately in the MeshCore admin app with setperm <full-key> 1.
The separate USB-only site ota-key command is never requested here.

After receiver rotation use --admin-plan --config-dir DIR --host PRIVATE_IP.
Send each stdout line separately in the authenticated MeshCore admin console.
Compare the expected CA fingerprint on stderr with the gateway's status and
verify the test succeeded before manually choosing rx apply or rx move.
"""
import argparse
import base64
import getpass
import hashlib
import ipaddress
from pathlib import Path
import re
import ssl
import sys
import time
import warnings

import receiver


class ProvisionError(Exception):
    """Only raise with messages safe to display."""


def wifi_bytes(path):
    if path is None:
        # Decline the echoed fallback when there is no controlling terminal.
        with warnings.catch_warnings():
            warnings.simplefilter("error", getpass.GetPassWarning)
            ssid = getpass.getpass("Wi-Fi SSID (hidden):  ")
            password = getpass.getpass("Wi-Fi password (hidden):  ")
    else:
        lines = path.read_text(encoding="utf-8-sig").splitlines()
        if len(lines) != 2:
            raise ProvisionError("Expected two lines in the Wi-Fi file.")
        ssid, password = lines
        name = re.fullmatch(r"\s*ssid\s*[:=]\s*(.*)", ssid, re.I)
        secret = re.fullmatch(r"\s*password\s*[:=]\s*(.*)", password, re.I)
        if name and secret:
            ssid, password = name[1].strip(), secret[1].strip()
        elif name or secret:
            raise ProvisionError("Use both Wi-Fi labels or neither.")
    if any(c in ssid + password for c in "\x00\r\n"):
        raise ProvisionError("Invalid character in Wi-Fi settings.")
    ssid, password = ssid.encode(), password.encode()
    if not 1 <= len(ssid) <= 32 or not 8 <= len(password) <= 63:
        raise ProvisionError("Expected 1 to 32 SSID bytes and 8 to 63 password bytes.")
    return ssid, password


def receiver_address(args):
    try:
        address = ipaddress.IPv4Address(args.host)
    except ValueError:
        raise ProvisionError("Expected an IPv4 address.") from None
    if not any(address in ipaddress.ip_network(net)
               for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
        raise ProvisionError("Receiver must be an RFC1918 address.")
    if not 1 <= args.port <= 65535:
        raise ProvisionError("Invalid receiver port.")
    return address


def active_ca(root):
    """Use the exact LF-terminated PEM the gateway rebuilds from rx ca lines."""
    path = receiver.active_tls(root) / "ca.pem"
    if path.is_symlink() or not path.is_file():
        raise ProvisionError("Expected a regular public CA file.")
    pem = path.read_bytes().replace(b"\r\n", b"\n")
    if not 1 <= len(pem) <= 1800:
        raise ProvisionError("Expected one CA certificate, at most 1800 bytes.")
    try:
        der = base64.b64decode(b"".join(pem.splitlines()[1:-1]), validate=True)
        canonical = ssl.DER_cert_to_PEM_cert(der)
        if canonical.encode("ascii") != pem:
            raise ValueError
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.load_verify_locations(cadata=canonical)
        if context.get_ca_certs(binary_form=True) != [der]:
            raise ValueError
    except (ValueError, ssl.SSLError):
        raise ProvisionError("Invalid CA certificate or PEM wrapping.") from None
    return pem


def admin_plan(args):
    """Only resolve the active public CA.  Never touch USB or private inputs."""
    address = receiver_address(args)
    ca = active_ca(args.config_dir)
    body = ca.decode("ascii").splitlines()[1:-1]
    steps = [f"rx begin {address} {args.port}",
             *(f"rx ca {i} {line}" for i, line in enumerate(body)),
             "rx test", "rx status"]
    return steps, hashlib.sha256(ca).hexdigest()[:16]


def commands(args):
    """Validate the entire configuration before opening the serial port."""
    address = receiver_address(args)
    specs = args.peer or []
    if len(specs) > 4 or bool(specs) == args.receiver_only:
        raise ProvisionError("Supply one to four peers or explicitly select receiver-only mode.")
    peers = {}
    for spec in specs:
        key, _, sensor = spec.partition("=")
        key = key.lower()
        if (not re.fullmatch("[0-9a-f]{64}", key) or not int(key, 16)
                or not re.fullmatch("[a-zA-Z0-9._-]{1,48}", sensor)
                or key in peers or sensor in peers.values()):
            raise ProvisionError("Invalid or duplicate sensor binding.")
        peers[key] = sensor

    token = (args.config_dir / "token.txt").read_text(encoding="ascii")
    if not re.fullmatch("[0-9a-f]{64}", token) or not int(token, 16):
        raise ProvisionError("Use the original lower-case 64-digit receiver token file.")
    ca = active_ca(args.config_dir)
    ssid, password = wifi_bytes(args.wifi_file)
    return [
        "site begin", f"site ssid {ssid.hex()}", f"site wifi {password.hex()}",
        f"site host {address} {args.port}", f"site token {token}",
        *(f"site ca {ca[i:i+60].hex()}" for i in range(0, len(ca), 60)),
        *(f"site peer {key} {sensor}" for key, sensor in peers.items()),
        "site commit receiver-only" if args.receiver_only else "site commit",
    ]


def request(link, command, expected=None):
    message = (command + "\r").encode("ascii")
    if link.write(message) != len(message):
        raise ProvisionError("Incomplete USB write.")
    deadline = time.monotonic() + 6
    line = bytearray()
    while time.monotonic() < deadline:
        line.extend(link.read_until(b"\n", 256))
        if len(line) > 512:
            raise ProvisionError("Unexpected USB reply.")
        if not line.endswith(b"\n"):
            continue
        # The upstream repeater serial console prefixes replies with an arrow.
        reply = bytes(line).rstrip(b"\r\n").removeprefix(b"  -> ")
        line.clear()
        if reply.startswith((b"SITE ERR", b"site ")):
            raise ProvisionError("Device rejected or echoed a command.  Stopping.")
        if reply == b"SITE OK" or reply.startswith(b"SITE OK "):
            if expected and reply != expected:
                raise ProvisionError("Unexpected firmware version or save reply.")
            return
    raise ProvisionError("Timed out waiting for a D5-01-r5 reply.")


def provision(link, steps):
    link.reset_input_buffer()
    request(link, "site version", b"SITE OK D5-01-r5")
    for step in steps:
        saving = step in ("site commit", "site commit receiver-only")
        request(link, step, b"SITE OK saved reboot" if saving else None)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serial", metavar="DEVICE")
    parser.add_argument("--config-dir", required=True, type=Path)
    parser.add_argument("--wifi-file", type=Path)
    parser.add_argument("--host", required=True, metavar="PRIVATE_IP")
    parser.add_argument("--port", type=int, default=8771)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--peer", action="append", metavar="FULL_PUBLIC_KEY=SENSOR_ID")
    mode.add_argument("--receiver-only", action="store_true")
    mode.add_argument("--admin-plan", action="store_true")
    args = parser.parse_args(argv)
    if args.admin_plan:
        if args.serial is not None or args.wifi_file is not None:
            parser.error("--admin-plan cannot use --serial or --wifi-file")
        try:
            steps, fingerprint = admin_plan(args)
        except (ProvisionError, OSError, ValueError):
            print("Check the receiver address, port and active public CA.", file=sys.stderr)
            return 1
        print(*steps, sep="\n", flush=True)
        print(f"Expected CA fingerprint {fingerprint}.  Verify the match and a successful "
              "test before applying any change manually.", file=sys.stderr)
        return 0
    if not args.serial:
        parser.error("USB provisioning requires --serial")
    try:
        steps = commands(args)
        import serial
        with serial.Serial(args.serial, 115200, timeout=0.3, write_timeout=2) as link:
            time.sleep(2.5)  # Some USB adapters reset the board on open.
            provision(link, steps)
    except ProvisionError as exc:
        print(f"{exc}  Save unconfirmed.", file=sys.stderr)
        return 1
    except ImportError:
        print("Install pyserial for this Python interpreter.", file=sys.stderr)
        return 1
    except (OSError, ValueError, EOFError, getpass.GetPassWarning, KeyboardInterrupt):
        # Paths, device replies and exception details may contain sensitive data.
        print("Check the private input files, terminal and USB device.  Save unconfirmed.", file=sys.stderr)
        return 1
    print("Configuration saved.  Reboot manually, then verify site status.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
