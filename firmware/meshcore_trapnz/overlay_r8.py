# SPDX-License-Identifier: GPL-3.0-only
"""Shared-storage r10 edits on top of the checked v1.19.0 repeater overlay."""
from prepare import edit

FILES = ("R8Types.h", "R8Radio.h", "R8Runtime.h", "R8Delivery.h", "TankFrame.h", "LineStore.h", "BA1Route.h")


def stage(changes, app):
    mesh = app / "MyMesh.cpp"
    head = app / "MyMesh.h"
    main = app / "main.cpp"
    site = app / "SiteGateway.cpp"
    changes[site] = b'#define SITE_R8 1\n' + changes[site].replace(b'D5-01-r7', b'D5-01-r10')
    changes[mesh] = changes[mesh].replace(b'D5-01-r7', b'D5-01-r10')
    edit(changes, site, '#include "Gateway.h"', '#include "Gateway.h"\n#include "BA1Route.h"')
    edit(changes, site, '  if (!direct || !response || !cap) return false;',
         '  if (!BatRoute::durableReceipt(direct,event.kind==BatActivity) || !response || !cap) return false;')
    edit(changes, head, '#include <Mesh.h>', '#include <Mesh.h>\n#include "R8Radio.h"\n#include "BA1Route.h"')
    edit(changes, head, '  int  matching_peer_indexes[MAX_CLIENTS];', '''  int matching_peer_indexes[MAX_CLIENTS+SitePeers];
  bool sensor_key_ok=false;
  uint8_t sensor_key[32]={};
  void sensorMessage(mesh::Packet*,const uint8_t*,const uint8_t*,const uint8_t*,size_t);
  friend bool siteSensorAllowed(const uint8_t *key);''')
    # Preserve native ACL dispatch order. Extra candidates have no ACL index.
    boundary = "  return n;\n}\n\nvoid MyMesh::getPeerSharedSecret"
    edit(changes, mesh, boundary,
         "  n+=siteCandidates(*hash,matching_peer_indexes+n,MAX_CLIENTS);\n"+boundary)
    anchor = "  int i = matching_peer_indexes[peer_idx];"
    edit(changes, mesh, anchor, anchor + '''
  sensor_key_ok=false;
  if (i>=MAX_CLIENTS) {
    memset(dest_secret,0,PUB_KEY_SIZE);
    if (siteKey(i-MAX_CLIENTS,sensor_key) && siteSensorAllowed(sensor_key)) {
      self_id.calcSharedSecret(dest_secret, sensor_key);
      uint8_t valid=0;
      for (int k=0;k<PUB_KEY_SIZE;++k) valid|=dest_secret[k];
      sensor_key_ok=valid!=0;
    }
    return;
  }''')
    anchor = "  int i = matching_peer_indexes[sender_idx];\n  if (i < 0 || i >= acl.getNumClients()) {"
    edit(changes, mesh, anchor, '''  int i = matching_peer_indexes[sender_idx];
  if (i>=MAX_CLIENTS) {
    if (type==PAYLOAD_TYPE_TXT_MSG && sensor_key_ok)
      sensorMessage(packet,sensor_key,secret,data,len);
    return;
  }
  if (i < 0 || i >= acl.getNumClients()) {''')
    edit(changes, mesh, '    site::receiveFieldPlain(client->id.pub_key, data, len);',
         '''    if (siteLineActive()) sensorMessage(packet,client->id.pub_key,secret,data,len);
    else site::receiveFieldPlain(client->id.pub_key, data, len);''')
    changes[mesh] += b'''
extern MyMesh the_mesh;
bool siteSensorAllowed(const uint8_t *key) {
  if (!memcmp(the_mesh.self_id.pub_key,key,PUB_KEY_SIZE)) return false;
  auto c=the_mesh.acl.getClient(key,PUB_KEY_SIZE);
  return !c || (!c->shared_login && c->permissions==PERM_ACL_READ_ONLY);
}
void MyMesh::sensorMessage(mesh::Packet* packet,const uint8_t *key,const uint8_t *secret,
                           const uint8_t *data,size_t len) {
  // A direct route has no reverse path once consumed. A flood request needs
  // a routed encrypted receipt to its authenticated peer, not a group message.
  const bool direct=packet->isRouteDirect() && packet->getPathHashCount()==0;
  if (!BatRoute::addressed(direct,packet->isRouteFlood())) return;
  uint8_t buf[96]={};
  if (!siteRecord(key,data,len,direct,(char*)buf+5,sizeof(buf)-5)) return;
  uint32_t ts=getRTCClock()->getCurrentTimeUnique();
  memcpy(buf,&ts,4);
  buf[4]=(TXT_TYPE_PLAIN<<2);
  mesh::Identity dest(key);
  auto response=createDatagram(PAYLOAD_TYPE_TXT_MSG,dest,secret,buf,5+strlen((char*)buf+5));
  if (response) {
    if (direct) sendDirect(response,packet->path,0,TXT_ACK_DELAY);
    else sendFloodReply(response,TXT_ACK_DELAY,packet->getPathHashSize());
  }
}
'''
    changes[main] += b'\nunsigned siteBatteryMv() { return board.getBattMilliVolts(); }\n'


def telemetry(changes, app):
    """Add r11 without changing the r10 build, saved records or radio protocol."""
    mesh, site = app / "MyMesh.cpp", app / "SiteGateway.cpp"
    changes[site] = b'#define SITE_R11 1\n' + changes[site].replace(b'D5-01-r10', b'D5-01-r11')
    changes[mesh] = changes[mesh].replace(b'D5-01-r10', b'D5-01-r11')
    anchor = 'void MyMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {'
    edit(changes, mesh, anchor, '''#include <esp_timer.h>
#include "R11Telemetry.h"
uint32_t siteUptimeSeconds() {
  return uint32_t(esp_timer_get_time() / 1000000LL);
}
// Only the repeater loop touches this cache or the radio driver.
static r11::Sample latestRx;
r11::Sample siteRadioSample() {
  latestRx.noise = radio_driver.getNoiseFloor();
  return latestRx;
}
''' + anchor + '''
  latestRx.heard(siteUptimeSeconds(), rssi, snr);''')
