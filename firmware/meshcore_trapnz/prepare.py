#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Apply the translator to a separate, clean, pinned MeshCore checkout."""
import argparse
import subprocess
from pathlib import Path

PIN = "81dbae592ffad40b4212bc0b37e82b38da08f4bc"
ENV = """
[env:trapnz_xiao_gateway]
extends = env:Xiao_S3_WIO_companion_radio_usb
"""
FILES = ("BridgeCore.h", "Gateway.h", "Gateway.cpp")


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("upstream", type=Path)
    args.add_argument("--config", type=Path)
    args.add_argument("--check", action="store_true")
    opts = args.parse_args()
    root = opts.upstream.resolve()
    here = Path(__file__).resolve().parent
    config = opts.config or here / "GatewayConfig.example.h"
    if subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"],
                               text=True).strip() != PIN:
        raise SystemExit("Wrong MeshCore revision")
    board = root / "variants/xiao_s3_wio/platformio.ini"
    companion = root / "examples/companion_radio"
    mesh = companion / "MyMesh.cpp"
    setup = companion / "main.cpp"
    paths = [board, mesh, setup]
    if subprocess.check_output(["git", "-C", str(root), "status", "--porcelain",
                                "--", *[str(p.relative_to(root)) for p in paths]], text=True):
        raise SystemExit("Refusing to replace local changes in upstream files")
    changes = {companion / f: (here / f).read_bytes() for f in FILES}
    changes[companion / "GatewayConfig.local.h"] = config.read_bytes()
    if any(p.exists() for p in changes):
        raise SystemExit("Refusing to overwrite installed overlay/config")
    for path, anchor, replacement in (
        (mesh, "  queueMessage(from, TXT_TYPE_PLAIN, pkt, sender_timestamp, NULL, 0, text);",
         "  trapGatewayReceive(from.id.pub_key, text);\n"
         "  queueMessage(from, TXT_TYPE_PLAIN, pkt, sender_timestamp, NULL, 0, text);"),
        (setup, "  board.onBootComplete();",
         "  board.onBootComplete();\n  trapGatewayBegin();"),
    ):
        original = path.read_bytes()
        nl = b"\r\n" if b"\r\n" in original else b"\n"
        a = anchor.encode()
        if original.count(a) != 1:
            raise SystemExit(f"Changed source anchor in {path.name}")
        changes[path] = (b'#include "Gateway.h"' + nl +
                         original.replace(a, replacement.encode().replace(b"\n", nl), 1))
    changes[board] = board.read_bytes() + b"\n" + ENV.encode()
    if not opts.check:
        for path, content in changes.items():
            path.write_bytes(content)
    print("Overlay check passed" if opts.check else "Overlay installed in separate checkout")


if __name__ == "__main__":
    main()
