# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the D5 stock-source overlay without a checkout, device or credentials."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

import prepare_field as overlay
import overlay_r8


MESH = Path("MyMesh.cpp")
SETUP = Path("main.cpp")
# Only anchor lines from repeater-v1.19.0. CI also runs --check against the pin.
PEER = '''#include "MyMesh.h"
  _cli.loadPrefs(_fs);
    if (strcmp((char *)data, _prefs.password) == 0) { // check for valid admin password
void MyMesh::onPeerDataRecv(
  ClientInfo* client = acl.getClientByIdx(i);
  } else if (type == PAYLOAD_TYPE_TXT_MSG && len > 5 && client->isAdmin()) {
    } else if (!mesh::isValidUtf8TextAndPadding(&data[5], len - 5)) {
    } else if (_reply_echo.matches(data, 5 + strnlen((const char *)&data[5], len - 5))) {
    } else if (sender_timestamp >= client->last_timestamp) {
      bool is_retry = (sender_timestamp == client->last_timestamp);
      data[len] = 0;
      if (is_retry) {
        *reply = 0;
      } else {
        handleCommand(sender_timestamp, command, reply);
      }
      int text_len = strlen(reply);
bool MyMesh::onPeerPathRecv(
'''
MAIN = r'''#include "MyMesh.h"
  SPIFFS.begin(true);
  if (!store.load("_main", the_mesh.self_id)) {
    store.save("_main", the_mesh.self_id);
  }
  board.onBootComplete();
  int len = strlen(command);
  while (Serial.available() && len < sizeof(command)-1) {
    char c = Serial.read();
      Serial.print(c);
  if (len == sizeof(command)-1) {  // buffer full: treat as a completed line
    command[sizeof(command)-2] = '\r';  // place end-of-line marker inside the buffer
    command[sizeof(command)-1] = 0;     // keep the buffer NUL-terminated
  }
    the_mesh.handleCommand(0, command, reply);  // NOTE: there is no sender_timestamp via serial!
  rtc_clock.tick();
  the_mesh.getNodePrefs()->powersaving_enabled && !the_mesh.hasPendingWork()
'''


def generate(nl="\n"):
    changes = {k: v.replace("\n", nl).encode() for k, v in [(MESH, PEER), (SETUP, MAIN)]}
    overlay.repeater_edits(changes, MESH, SETUP)
    return changes[MESH].decode(), changes[SETUP].decode()


class FieldOverlay(unittest.TestCase):
    def test_anchor_drift_aborts(self):
        for anchor in ("client->isAdmin()", "isValidUtf8TextAndPadding", "_reply_echo.matches",
                       "sender_timestamp >=", "if (is_retry)", "handleCommand(", "onPeerPathRecv"):
            with self.subTest(anchor=anchor), self.assertRaises(SystemExit):
                overlay.admin_edits({MESH: PEER.replace(anchor, "").encode()}, MESH)
        with self.assertRaises(SystemExit):
            overlay.admin_edits({MESH: (PEER * 2).encode()}, MESH)

    def test_separate_serial_sensor_and_admin_paths(self):
        self.assertIn("ReceiverChange.h", overlay.FILES)
        self.assertIn("BatActivity.h", overlay.FILES)
        for nl in ("\n", "\r\n"):
            mesh, setup = generate(nl)
            self.assertNotIn("\n", (mesh + setup).replace(nl, ""))
            self.assertIn("D5-01-r7", mesh)
            self.assertIn("strcmp(_prefs.password, ADMIN_PASSWORD) != 0", mesh)
            self.assertIn("client->permissions == PERM_ACL_READ_ONLY", mesh)
            self.assertIn("(data[4] >> 2) == TXT_TYPE_PLAIN", mesh)
            self.assertIn('#include "BatActivity.h"', mesh)
            self.assertIn("type == PAYLOAD_TYPE_TXT_MSG && !client->shared_login", mesh)
            self.assertEqual(mesh.count("site::receiveFieldPlain("), 1)
            self.assertLess(mesh.index("site::receiveFieldPlain("), mesh.index("client->isAdmin()"))
            self.assertNotIn("receiveFieldPlain(", setup)
            self.assertEqual(mesh.count("siteAdmin("), 1)
            self.assertNotIn("Serial.", mesh[mesh.index("onPeerDataRecv"):])
            self.assertNotIn("siteCommand(", mesh)
            self.assertNotIn("siteAdmin(", setup)
            self.assertIn("siteCommand(command, reply, sizeof reply)", setup)
            self.assertNotIn("Serial.print(c)", setup)
            self.assertIn("while (!discard_line && Serial.available()", setup)
            self.assertEqual(setup.count("discard_line = true;"), 2)
            self.assertNotIn("SPIFFS.begin(true)", setup)
            self.assertNotIn("store.save(", setup)

    def test_r8_receipt_route(self):
        # Stage the r8 extension on the generated admin/sensor dispatcher.
        mesh, setup = generate()
        mesh = """  return n;
}

void MyMesh::getPeerSharedSecret
  int i = matching_peer_indexes[peer_idx];
  int i = matching_peer_indexes[sender_idx];
  if (i < 0 || i >= acl.getNumClients()) {
""" + mesh
        changes = {MESH: mesh.encode(), SETUP: setup.encode(), Path("SiteGateway.cpp"): b'#include "Gateway.h"\nD5-01-r7\n  if (!direct || !response || !cap) return false;',
                   Path("MyMesh.h"): b"#include <Mesh.h>\n  int  matching_peer_indexes[MAX_CLIENTS];"}
        overlay_r8.stage(changes, Path("."))
        self.assertIn(b"D5-01-r10", changes[Path("SiteGateway.cpp")])
        self.assertIn(b"D5-01-r10", changes[MESH])
        changes[MESH] += b"\nvoid MyMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {\n}\n"
        overlay_r8.telemetry(changes, Path("."))
        self.assertIn(b"D5-01-r11", changes[Path("SiteGateway.cpp")])
        self.assertIn(b"latestRx.heard(siteUptimeSeconds(), rssi, snr);", changes[MESH])
        self.assertIn(b"esp_timer_get_time()", changes[MESH])
        self.assertIn(b"R8 STORED ", (Path(__file__).parent / "SiteGateway.cpp").read_bytes())
        sensor = changes[MESH].decode().split("void MyMesh::sensorMessage(", 1)[1]
        self.assertIn("siteRecord(key,data,len,direct,", sensor)
        self.assertIn("sendDirect(response,packet->path,0,", sensor)
        self.assertIn("sendFloodReply(response,TXT_ACK_DELAY,packet->getPathHashSize())", sensor)
        self.assertNotIn("createGroupDatagram", sensor)
        self.assertIn(b"BatRoute::durableReceipt(direct,event.kind==BatActivity)", changes[Path("SiteGateway.cpp")])
        guard = sensor[sensor.index("const bool direct="):sensor.index("uint8_t buf[")]
        self.run_cpp(ROUTE_HARNESS.replace("// ROUTE_POLICY", (Path(__file__).parent / "BA1Route.h").read_text().replace("#pragma once", "")).replace("// GUARD", guard))

    def test_dispatch(self):
        # Execute the generated C++ fragment with a fake stock CLI and peer.
        mesh, _ = generate()
        fragment = mesh[mesh.index("      if (is_retry)"):mesh.index("      int text_len")]
        self.run_cpp(HARNESS.replace("// DISPATCH", fragment))

    def run_cpp(self, code):
        compiler = shutil.which("c++") or shutil.which("cl.exe")
        if not compiler:
            self.skipTest("host C++ compiler unavailable")
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "test.cpp"
            source.write_text(code, encoding="ascii")
            if Path(compiler).name.lower() == "cl.exe":
                build = [compiler, "/nologo", "/EHsc", "test.cpp"]
            else:
                build = [compiler, "-std=c++11", "-Wall", "-Werror", "test.cpp", "-o", "test.exe"]
            subprocess.run(build, cwd=tmp, check=True)
            subprocess.run([str(Path(tmp) / "test.exe")], cwd=tmp, check=True)


ROUTE_HARNESS = r'''
#include <cassert>
// ROUTE_POLICY
enum { ROUTE_TYPE_TRANSPORT_FLOOD=0, ROUTE_TYPE_FLOOD=1, ROUTE_TYPE_DIRECT=2, ROUTE_TYPE_TRANSPORT_DIRECT=3 };
struct Packet {
  int route, path_len;
  bool isRouteDirect() const { return route==ROUTE_TYPE_DIRECT || route==ROUTE_TYPE_TRANSPORT_DIRECT; }
  bool isRouteFlood() const { return route==ROUTE_TYPE_FLOOD || route==ROUTE_TYPE_TRANSPORT_FLOOD; }
  int getPathHashCount() const { return path_len & 63; }
};
void route(const Packet* packet, bool bat, bool& accept, bool& receipt) {
  // GUARD
  accept=true;
  receipt=BatRoute::durableReceipt(direct,bat);
}
int main() {
  for (int width=1; width<=3; ++width) {
    for (int routeType=0; routeType<4; ++routeType) {
      Packet p={routeType, (width-1)<<6};
      for(int hop=0;hop<2;++hop) {
        p.path_len=((width-1)<<6)|hop;
        for(int bat=0;bat<2;++bat){
          bool a=false,r=false;
          route(&p,bat!=0,a,r);
          bool df=p.isRouteDirect() && !hop, flood=p.isRouteFlood();
          assert(a==(df||flood));
          assert(r==(a&&(df||(bat!=0))));
        }
      }
    }
  }
}
'''


HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
enum { TXT_TYPE_PLAIN=0, TXT_TYPE_CLI_DATA=1, TXT_TYPE_CLI_COMMAND=3 };
struct Client {
  bool admin, shared_login;
  bool isAdmin() const { return admin; }
  struct { uint8_t pub_key[32]; } id;
} peer;
char reply[164], command[180];
int calls, stock;
size_t capacity;
void siteAdmin(const uint8_t *key, char *cmd, char *out, size_t n) {
  ++calls;
  assert(key == peer.id.pub_key && strncmp(cmd, "rx ", 3) == 0);
  capacity = n;
  if (strcmp(cmd, "rx empty") == 0) return;
  if (strcmp(cmd, "rx long") == 0) memset(out, 'A', n);
  else strcpy(out, "OK");
}
void handleCommand(uint32_t, char *cmd, char *) { assert(cmd == command); ++stock; }
void run(const char *input, int flags = TXT_TYPE_CLI_COMMAND, uint32_t sender_timestamp = 1,
         bool is_retry = false, bool region_load_active = false) {
  Client *client = &peer;
  strcpy(command, input);
  memset(reply, '!', sizeof(reply));
  calls = stock = 0;
// DISPATCH
}
int main() {
  peer.admin = true;
  run("rx status");
  assert(calls == 1 && !stock && capacity == 160 && strcmp(reply, "OK") == 0);
  run("  7a|rx status", TXT_TYPE_PLAIN);
  assert(calls == 1 && !stock && capacity == 157 && strcmp(reply, "7a|OK") == 0);
  run("ab|rx long");
  assert(calls == 1 && strlen(reply) == 159 && reply[160] == '!');
  run("rx long");
  assert(calls == 1 && strlen(reply) == 159 && reply[160] == '!');
  run("ab|rx empty");
  assert(calls == 1 && reply[0] == 0);
  run("rx status", TXT_TYPE_CLI_DATA);
  assert(calls == 1 && !stock && strcmp(reply, "OK") == 0);
  run("31|rx status", TXT_TYPE_CLI_DATA);
  assert(calls == 1 && !stock && strcmp(reply, "31|OK") == 0);
  run("rx status", 2); assert(!calls && !stock);
  run("rx status", TXT_TYPE_CLI_DATA, 1, true); assert(!calls && !stock && !reply[0]);
  run("rx status", TXT_TYPE_CLI_DATA, 0); assert(!calls && !stock);
  run("rx status\rreboot", TXT_TYPE_CLI_DATA); assert(!calls && !stock);
  run("rx status", TXT_TYPE_PLAIN, 0); assert(!calls && !stock);
  run("rx status", TXT_TYPE_PLAIN, 1, true); assert(!calls && !stock && !reply[0]);
  run("ab|rx status\rreboot"); assert(!calls && !stock);
  run("rx status\n"); assert(!calls && !stock);
  peer.shared_login = true;
  run("ab|rx status", TXT_TYPE_CLI_DATA); assert(!calls && !stock);
  run("ab|rx status"); assert(!calls && !stock);
  peer.shared_login = false;
  peer.admin = false;
  run("rx status", TXT_TYPE_CLI_DATA); assert(!calls && !stock);
  run("rx status"); assert(!calls && !stock);
  peer.admin = true;
  run("  ab|start ota"); assert(!calls && stock == 1);
  run("rxx status"); assert(!calls && stock == 1);
  run("rx status", TXT_TYPE_CLI_COMMAND, 1, false, true); assert(!calls && stock == 1);
}
'''
