#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Apply one translator target to a separate, clean, pinned MeshCore checkout."""
import argparse
import subprocess
from pathlib import Path

PIN = "81dbae592ffad40b4212bc0b37e82b38da08f4bc"
COMPANION = """
[env:trapnz_xiao_gateway]
extends = env:Xiao_S3_WIO_companion_radio_usb
"""
REPEATER = """
[env:trapnz_heltec_gateway]
extends = env:Heltec_v3_repeater
"""
FILES = ("BridgeCore.h", "Gateway.h", "Gateway.cpp", "BenchTransport.h")


def edit(changes, path, anchor, replacement):
    original = changes[path]
    nl = b"\r\n" if b"\r\n" in original else b"\n"
    old = anchor.encode().replace(b"\n", nl)
    if original.count(old) != 1:
        raise SystemExit(f"Changed source anchor in {path.name}: {anchor!r}")
    changes[path] = original.replace(old, replacement.encode().replace(b"\n", nl), 1)


def repeater_edits(changes, mesh, setup):
    edit(changes, mesh, '#include "MyMesh.h"',
         '#include "MyMesh.h"\n#include "BenchTransport.h"')
    # Override saved field settings before the radio and advert timers are configured.
    edit(changes, mesh, "  _cli.loadPrefs(_fs);", """  _cli.loadPrefs(_fs);
  // NZ Narrow bench profile. Apply on every boot, including with existing prefs.
  _prefs.freq = 917.375f;
  _prefs.bw = 62.5f;
  _prefs.sf = 7;
  _prefs.cr = 5;
  _prefs.path_hash_mode = 1;
  _prefs.tx_power_dbm = 2;
  _prefs.disable_fwd = 1;
  _prefs.advert_interval = 0;
  _prefs.flood_advert_interval = 0;
  _prefs.powersaving_enabled = 0;""")
    # Disabling login explicitly is important. An empty password is not a lockout.
    edit(changes, mesh,
         "      reply_len = handleLoginReq(sender, secret, timestamp, &data[4], packet->isRouteFlood());",
         "      return;  // Bench administration is serial only. Reject all radio logins.")
    peer = "  ClientInfo* client = acl.getClientByIdx(i);"
    edit(changes, mesh, peer, peer + """
  // MeshCore has verified this peer. Legacy admin ACL entries cannot issue commands.
  if (type == PAYLOAD_TYPE_TXT_MSG) {
    if (client->permissions == PERM_ACL_READ_ONLY && len > 5 &&
        (data[4] >> 2) == TXT_TYPE_PLAIN) {
      trapbridge::receivePlain(client->id.pub_key, data, len);
    }
    return;  // No CLI dispatch or premature receipt for sensor text.
  }""")
    edit(changes, setup, "  SPIFFS.begin(true);", """  if (!SPIFFS.begin(false)) {
    Serial.println("SPIFFS mount failed. No format attempted.");
    halt();
  }""")
    edit(changes, setup, "#if ENABLE_ADVERT_ON_BOOT == 1",
         "#if 0  // Bench: suppress the automatic boot advert.")
    serial = "    the_mesh.handleCommand(0, command, reply);  // NOTE: there is no sender_timestamp via serial!"
    edit(changes, setup, serial, """    if (strcmp(command, "tn status") == 0) {
      trapGatewayStatus();
    } else {
      the_mesh.handleCommand(0, command, reply);
    }""")


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("upstream", type=Path)
    args.add_argument("--config", type=Path)
    args.add_argument("--check", action="store_true")
    args.add_argument("--repeater", action="store_true",
                      help="prepare the Heltec V3 bench repeater instead of the XIAO companion")
    opts = args.parse_args()
    root = opts.upstream.resolve()
    here = Path(__file__).resolve().parent
    config = opts.config or here / "GatewayConfig.example.h"
    if subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"],
                               text=True).strip() != PIN:
        raise SystemExit("Wrong MeshCore revision")
    if opts.repeater:
        board = root / "variants/heltec_v3/platformio.ini"
        app = root / "examples/simple_repeater"
        env = REPEATER
    else:
        board = root / "variants/xiao_s3_wio/platformio.ini"
        app = root / "examples/companion_radio"
        env = COMPANION
    mesh = app / "MyMesh.cpp"
    setup = app / "main.cpp"
    paths = [board, mesh, setup]
    if subprocess.check_output(["git", "-C", str(root), "status", "--porcelain",
                                "--", *[str(p.relative_to(root)) for p in paths]], text=True):
        raise SystemExit("Refusing to replace local changes in upstream files")
    for target in ("simple_repeater", "companion_radio"):
        if any((root / "examples" / target / f).exists()
               for f in (*FILES, "GatewayConfig.local.h")):
            raise SystemExit("Refusing to overwrite installed overlay/config. Use a fresh checkout.")
    changes = {app / f: (here / f).read_bytes() for f in FILES}
    changes[app / "GatewayConfig.local.h"] = config.read_bytes()
    for path in (mesh, setup):
        original = path.read_bytes()
        nl = b"\r\n" if b"\r\n" in original else b"\n"
        changes[path] = b'#include "Gateway.h"' + nl + original
    edit(changes, setup, "  board.onBootComplete();",
         "  board.onBootComplete();\n  trapGatewayBegin();")
    if opts.repeater:
        repeater_edits(changes, mesh, setup)
    else:
        queue = "  queueMessage(from, TXT_TYPE_PLAIN, pkt, sender_timestamp, NULL, 0, text);"
        edit(changes, mesh, queue, "  trapGatewayReceive(from.id.pub_key, text);\n" + queue)
    changes[board] = board.read_bytes() + b"\n" + env.encode()
    if not opts.check:
        for path, content in changes.items():
            path.write_bytes(content)
    print("Overlay check passed" if opts.check else "Overlay installed in separate checkout")


if __name__ == "__main__":
    main()
