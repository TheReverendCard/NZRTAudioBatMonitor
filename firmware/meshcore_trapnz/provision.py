#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Provision a D5-01-r3 over trusted local USB using Python 3.10+ and pyserial.

Use --config-dir for the receiver directory containing ca.pem and token.txt.
Without --wifi-file both values are prompted privately.  A UTF-8 Wi-Fi file
has exactly two lines, SSID then password, either literal or labelled
SSID=... and Password=... (colon also accepted).  Do not quote the values.
Use literal lines for leading or trailing spaces.  Do not record USB traffic.

This only saves gateway settings.  Leave admin credentials unchanged.  Authorise
each sensor separately in the MeshCore admin app with setperm <full-key> 1.
The separate USB-only site ota-key command is never requested here.
"""
import argparse
import getpass
import ipaddress
from pathlib import Path
import re
import ssl
import sys
import time
import warnings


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


def commands(args):
    """Validate the entire configuration before opening the serial port."""
    try:
        address = ipaddress.IPv4Address(args.host)
    except ValueError:
        raise ProvisionError("Expected an IPv4 address.") from None
    if not any(address in ipaddress.ip_network(net)
               for net in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
        raise ProvisionError("Receiver must be an RFC1918 address.")
    if not 1 <= args.port <= 65535 or not 1 <= len(args.peer) <= 4:
        raise ProvisionError("Check receiver port and supply one to four peers.")
    peers = {}
    for spec in args.peer:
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
    pem = (args.config_dir / "ca.pem").read_text(encoding="ascii")
    if not pem.endswith("\n"):
        pem += "\n"
    if (len(pem) > 1800 or not pem.startswith("-----BEGIN CERTIFICATE-----\n")
            or not pem.endswith("-----END CERTIFICATE-----\n") or pem.count("-----BEGIN") != 1):
        raise ProvisionError("Expected one CA certificate, at most 1800 bytes.")
    try:
        ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT).load_verify_locations(cadata=pem)
    except (ValueError, ssl.SSLError):
        raise ProvisionError("Invalid CA certificate.") from None

    ssid, password = wifi_bytes(args.wifi_file)
    ca = pem.encode("ascii")
    return [
        "site begin", f"site ssid {ssid.hex()}", f"site wifi {password.hex()}",
        f"site host {address} {args.port}", f"site token {token}",
        *(f"site ca {ca[i:i+60].hex()}" for i in range(0, len(ca), 60)),
        *(f"site peer {key} {sensor}" for key, sensor in peers.items()),
        "site commit",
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
    raise ProvisionError("Timed out waiting for a D5-01-r3 reply.")


def provision(link, steps):
    link.reset_input_buffer()
    request(link, "site version", b"SITE OK D5-01-r3")
    for step in steps:
        request(link, step, b"SITE OK saved reboot" if step == "site commit" else None)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serial", required=True, metavar="DEVICE")
    parser.add_argument("--config-dir", required=True, type=Path)
    parser.add_argument("--wifi-file", type=Path)
    parser.add_argument("--host", required=True, metavar="PRIVATE_IP")
    parser.add_argument("--port", type=int, default=8771)
    parser.add_argument("--peer", action="append", required=True, metavar="FULL_PUBLIC_KEY=SENSOR_ID")
    args = parser.parse_args(argv)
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
