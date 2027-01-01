# SPDX-License-Identifier: GPL-3.0-only
"""Add field diagnostics only to the explicitly selected R1 r12 build."""
from prepare import edit

FILES = ("R12Boot.h", "R12Diagnostics.h", "R12Policy.h", "R12Controls.h",
         "R12Wifi.h", "R12WifiWeb.h", "LinePolicy.h")


def stage(changes, app, esp, root):
    mesh, head = app / "MyMesh.cpp", app / "MyMesh.h"
    for path in (mesh, app / "SiteGateway.cpp"):
        changes[path] = changes[path].replace(b'D5-01-r11', b'D5-01-r12')
    include = '#include "../../examples/simple_repeater/Gateway.h"'
    edit(changes, esp, include, include + '\n#include "../../examples/simple_repeater/R12WifiWeb.h"')
    anchor = '  AsyncElegantOTA.setID(id_buf);'
    edit(changes, esp, anchor, '  wifi12web::mount(server);\n' + anchor)
    anchor = '  friend bool siteSensorAllowed(const uint8_t *key);'
    edit(changes, head, anchor, anchor + '\n  friend bool siteAdminPathOK();')
    # A fresh application may start without internet, but not without a
    # separate local administrator on this preconfigured R1.
    changes[mesh] += b'''
void sitePacketTotals(uint32_t &rx,uint32_t &tx) {
  rx=radio_driver.getPacketsRecv();
  tx=radio_driver.getPacketsSent();
}
bool siteAdminPathOK() {
  uint8_t present=0;
  for (auto v:the_mesh.self_id.pub_key) present|=v;
  if (!present) return false;
  for (int i=0;i<the_mesh.acl.getNumClients();++i) {
    auto c=the_mesh.acl.getClientByIdx(i);
    if (c && !c->shared_login && c->isAdmin() &&
        memcmp(the_mesh.self_id.pub_key,c->id.pub_key,32)) return true;
  }
  return false;
}
'''
    # Keep the reading with its packet while the mesh dispatches it. These
    # local fields never enter the transmitted bytes or the station store.
    packet = root / "src/Packet.h"
    dispatcher = root / "src/Dispatcher.cpp"
    anchor = '  int8_t _snr;'
    edit(changes, packet, anchor, anchor + '\n  float _siteRssi;\n  uint32_t _siteHeard;')
    changes[dispatcher] = b'#include <esp_timer.h>\n' + changes[dispatcher]
    anchor = '          pkt->_snr = _radio->getLastSNR() * 4.0f;'
    edit(changes, dispatcher, anchor, anchor + '''
          pkt->_siteRssi = _radio->getLastRSSI();
          pkt->_siteHeard = uint32_t(esp_timer_get_time()/1000000LL);''')
    anchor = '  if (!siteRecord(key,data,len,direct,(char*)buf+5,sizeof(buf)-5)) return;'
    edit(changes, mesh, anchor, '''  if (!siteRecord(key,data,len,direct,(char*)buf+5,sizeof(buf)-5,
                  packet->_siteRssi,packet->getSNR(),packet->_siteHeard)) return;''')
