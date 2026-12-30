#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Prepare a dedicated, clean MeshCore repeater-v1.19.0 checkout for R1 upgrades."""
import argparse
import subprocess
from pathlib import Path

from prepare import edit

PIN = "a2921870ce519bc05db29e1a8aa6d717ba19624c"
ENV = """
[env:site_heltec_v3]
extends = env:Heltec_v3_repeater
"""
FILES = ("BridgeCore.h", "BenchTransport.h", "Gateway.h", "SiteGateway.cpp", "SiteCore.h")


def repeater_edits(changes, mesh, setup):
    edit(changes, mesh, '#include "MyMesh.h"',
         '#include "MyMesh.h"\n#include "BenchTransport.h"')
    # No remote login with the well-known fallback if preferences were lost.
    loaded = "  _cli.loadPrefs(_fs);"
    edit(changes, mesh, loaded, loaded + """
  if (!_prefs.password[0] || strcmp(_prefs.password, ADMIN_PASSWORD) == 0) {
    Serial.println("D5-01-r3: set a non-default administrator password locally");
  }""")
    # Keep existing key-based ACL logins. Reject empty and factory passwords
    # at every password-based admin login, including after a settings change.
    edit(changes, mesh,
         "    if (strcmp((char *)data, _prefs.password) == 0) { // check for valid admin password",
         """    if (_prefs.password[0] && strcmp(_prefs.password, ADMIN_PASSWORD) != 0 &&
        strcmp((char *)data, _prefs.password) == 0) { // check for valid admin password""")
    peer = "  ClientInfo* client = acl.getClientByIdx(i);"
    edit(changes, mesh, peer, peer + """
  // MeshCore verified this DM. Exclude shared logins, admin commands and group data.
  if (type == PAYLOAD_TYPE_TXT_MSG && !client->shared_login &&
      client->permissions == PERM_ACL_READ_ONLY && len > 5 &&
      (data[4] >> 2) == TXT_TYPE_PLAIN) {
    trapbridge::receivePlain(client->id.pub_key, data, len);
    return;
  }""")
    edit(changes, setup, '#include "MyMesh.h"',
         '#include "MyMesh.h"\n#include "Gateway.h"')
    edit(changes, setup, "  SPIFFS.begin(true);", """  if (!SPIFFS.begin(false)) {
    Serial.println("R1: SPIFFS mount failed. No format attempted. USB recovery required.");
    halt();
  }""")
    # Replace only the fallback block for a failed identity read.
    start = '  if (!store.load("_main", the_mesh.self_id)) {'
    end = '    store.save("_main", the_mesh.self_id);\n  }'
    code = changes[setup].decode().replace("\r\n", "\n")
    if code.count(start) != 1 or code.count(end) != 1 or code.index(start) >= code.index(end):
        raise SystemExit("Unexpected identity fallback in main.cpp")
    edit(changes, setup, code[code.index(start):code.index(end) + len(end)], start + """
    Serial.println("R1: existing identity unavailable. No replacement created. USB recovery required.");
    halt();
  }""")
    boot = "  board.onBootComplete();"
    edit(changes, setup, boot, boot + "\n  trapGatewayBegin();")
    # Never echo Wi-Fi credentials. Reject an overlong line in its entirety so
    # its tail cannot be processed as a separate command.
    edit(changes, setup, "      Serial.print(c);", "      // Serial input echo disabled.")
    edit(changes, setup, "  int len = strlen(command);", r"""  static bool discard_line = false;
  while (discard_line && Serial.available()) {
    if (Serial.read() == '\r') discard_line = false;
  }
  int len = strlen(command);""")
    read = "  while (Serial.available() && len < sizeof(command)-1) {"
    edit(changes, setup, read, read.replace("while (", "while (!discard_line && "))
    edit(changes, setup, "    char c = Serial.read();", """    char c = Serial.read();
    if (c == 0) {
      memset(command, 0, sizeof command);
      len = 0;
      discard_line = true;
      break;
    }""")
    edit(changes, setup, r"""  if (len == sizeof(command)-1) {  // buffer full: treat as a completed line
    command[sizeof(command)-2] = '\r';  // place end-of-line marker inside the buffer
    command[sizeof(command)-1] = 0;     // keep the buffer NUL-terminated
  }""", r"""  if (len == sizeof(command)-1 && command[len-1] != '\r') {
    memset(command, 0, sizeof command);
    len = 0;
    discard_line = true;
    Serial.println("ERR: line too long");
  }""")
    serial = "    the_mesh.handleCommand(0, command, reply);  // NOTE: there is no sender_timestamp via serial!"
    edit(changes, setup, serial, """    if (strncmp(command, "site ", 5) == 0) {
      siteCommand(command, reply, sizeof reply);
    } else {
      the_mesh.handleCommand(0, command, reply);
    }
    memset(command, 0, sizeof command);""")
    sleep = "the_mesh.getNodePrefs()->powersaving_enabled && !the_mesh.hasPendingWork()"
    edit(changes, setup, "  rtc_clock.tick();", "  rtc_clock.tick();\n  sitePoll();")
    edit(changes, setup, sleep, sleep + " && !siteBusy()")


def ota_edits(changes, esp, updater):
    edit(changes, updater, "#include <AsyncElegantOTA.h>",
         "#include <AsyncElegantOTA.h>\nextern bool siteOtaChunk();")
    # The library authenticates each chunk before this hook. Restrict the
    # update to the inactive application partition and refresh the idle timer.
    edit(changes, updater, "        if (!index) {", """        if (filename == "filesystem" || !siteOtaChunk()) {
            return request->send(403, "text/plain", "Application update unavailable");
        }
        if (!index) {""")
    edit(changes, updater, '                int cmd = (filename == "filesystem") ? U_SPIFFS : U_FLASH;',
         '                int cmd = U_FLASH;')
    edit(changes, updater, '        response->addHeader("Access-Control-Allow-Origin", "*");', '')
    edit(changes, esp, '  AsyncElegantOTA.begin(server);    // Start ElegantOTA',
         '  AsyncElegantOTA.begin(server, "update", siteUploadPassword());')
    edit(changes, esp, """  server->on("/log", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(SPIFFS, "/packet_log", "text/plain");
  });""", "  // Device logs are not exposed on the update network.")
    edit(changes, esp, '    request->send(200, "text/html", home_buf);',
         '    request->redirect("/update");')
    edit(changes, esp, '  sprintf(id_buf, "%s (%s)", id, getManufacturerName());',
         '  snprintf(id_buf, sizeof id_buf, "%s (%s)", id, getManufacturerName());')
    edit(changes, esp, """  static char home_buf[90];
  sprintf(home_buf, "<H2>Hi! I am a MeshCore Repeater. ID: %s</H2>", id);""", "")
    # Keep upstream OTA and its normal admin/serial command. No fallback to open Wi-Fi.
    edit(changes, esp, "#include <AsyncElegantOTA.h>",
         '#include <AsyncElegantOTA.h>\n#include "../../examples/simple_repeater/Gateway.h"')
    edit(changes, esp, """  inhibit_sleep = true;   // prevent sleep during OTA
  WiFi.softAP("MeshCore-OTA", NULL);""", """  const char* pass = siteOtaPassword();
  if (!pass || strlen(pass) != 24 || !siteStartOta()) return false;
  inhibit_sleep = true;
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP) || !WiFi.softAP("MeshCore-OTA", pass)) {
    WiFi.mode(WIFI_OFF);
    Serial.println("R1: cannot start protected OTA. Reboot to resume uploads.");
    return false;
  }""")


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("upstream", type=Path)
    args.add_argument("--check", action="store_true")
    opts = args.parse_args()
    root = opts.upstream.resolve()
    here = Path(__file__).resolve().parent

    def git(*cmd):
        return subprocess.check_output(["git", "-C", str(root), *cmd], text=True).strip()

    if git("rev-parse", "HEAD") != PIN or Path(git("rev-parse", "--show-toplevel")).resolve() != root:
        raise SystemExit("Expected the root of a MeshCore repeater-v1.19.0 checkout")
    if git("status", "--porcelain", "--untracked-files=all"):
        raise SystemExit("Use a clean, separate MeshCore checkout")
    board = root / "variants/heltec_v3/platformio.ini"
    app = root / "examples/simple_repeater"
    mesh, setup = app / "MyMesh.cpp", app / "main.cpp"
    esp = root / "src/helpers/ESP32Board.cpp"
    updater = root / "arch/esp32/AsyncElegantOTA/src/AsyncElegantOTA.cpp"
    changes = {app / f: (here / f).read_bytes() for f in FILES}
    for path in [*changes, app / "GatewayConfig.local.h", app / "Gateway.cpp"]:
        if path.exists() or path.is_symlink():
            raise SystemExit("Refusing to overwrite existing overlay or local configuration")
    for path in [*changes, board, mesh, setup, esp, updater]:
        if path.resolve() != path:
            raise SystemExit(f"Refusing to follow a redirected path: {path}")
    changes.update({p: p.read_bytes() for p in (mesh, setup, esp, board, updater)})
    repeater_edits(changes, mesh, setup)
    ota_edits(changes, esp, updater)
    changes[board] += b"\n" + ENV.encode()
    if not opts.check:
        for path, content in changes.items():
            path.write_bytes(content)
    print("R1 overlay checked" if opts.check else "R1 overlay installed. Build only site_heltec_v3.")


if __name__ == "__main__":
    main()
