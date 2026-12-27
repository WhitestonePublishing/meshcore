#include "HostMesh.h"

mesh::LocalIdentity HostMesh::newIdentity() {
  mesh::LocalIdentity id(&(HostParts::_rng));
  while (id.pub_key[0] == 0x00 || id.pub_key[0] == 0xFF) id = mesh::LocalIdentity(&(HostParts::_rng));   // reserved id hashes
  return id;
}

void HostMesh::forEachContact(const std::function<void(const ContactInfo&)>& f) {
  auto it = startContactsIterator();
  ContactInfo c;
  while (it.hasNext(this, c)) f(c);
}

bool HostMesh::sendAdvert(const std::string& name, bool flood) {
  auto pkt = createSelfAdvert(name.c_str());
  if (!pkt) return false;
  if (flood) sendFlood(pkt); else sendZeroHop(pkt);
  return true;
}

std::string HostMesh::businessCard(const std::string& name) {
  auto pkt = createSelfAdvert(name.c_str());
  if (!pkt) return "";
  pkt->header |= ROUTE_TYPE_FLOOD;
  uint8_t buf[MAX_TRANS_UNIT + 1];
  int len = pkt->writeTo(buf);
  releasePacket(pkt);
  return "meshcore://" + toHex(buf, len);
}

void HostMesh::log(const char* dir, mesh::Packet* p, int len) {
  static const char* TYPES[16] = { "REQ", "RESPONSE", "TXT", "ACK", "ADVERT", "GRP_TXT", "GRP_DATA", "ANON_REQ",
                                   "PATH", "TRACE", "MULTIPART", "CONTROL", "?", "?", "?", "RAW" };
  bool rx = dir[0] == 'r';
  auto& r = _host_radio.last();
  on_packet({ HostParts::_rtc.getCurrentTime(), dir, rx ? r.link : "", TYPES[p->getPayloadType() & 15], p->isRouteFlood() ? "FLOOD" : "DIRECT",
              len, p->getPathHashCount(), rx && r.has_signal, r.snr, r.rssi });
}

void HostMesh::fill(IncomingText& m, mesh::Packet* p, uint32_t ts) {
  auto& r = _host_radio.last();
  m.timestamp = ts;
  m.hops = p->isRouteFlood() ? p->getPathHashCount() : -1;
  m.has_signal = r.has_signal;
  m.snr = r.snr;
  m.rssi = r.rssi;
  m.link = r.link;
}

void HostMesh::contactText(const ContactInfo& c, mesh::Packet* p, uint32_t ts, const std::string& text) {
  IncomingText m;
  memcpy(m.key, c.id.pub_key, 32);
  m.sender = c.name;
  m.text = text;
  fill(m, p, ts);
  on_text(m);
}

void HostMesh::onSignedMessageRecv(const ContactInfo& c, mesh::Packet* p, uint32_t ts, const uint8_t* sender_prefix, const char* text) {
  auto author = lookupContactByPubKey(sender_prefix, 4);    // post in a room server
  contactText(c, p, ts, (author ? std::string(author->name) : toHex(sender_prefix, 4)) + ": " + text);
}

void HostMesh::onChannelMessageRecv(const mesh::GroupChannel& ch, mesh::Packet* p, uint32_t ts, const char* text) {
  IncomingText m;
  m.channel = true;
  memcpy(m.key, ch.secret, 32);
  std::string t = text;
  auto sep = t.find(": ");      // convention: "<sender>: <message>"; the name is not authenticated
  if (sep != std::string::npos && sep < 32) { m.sender = t.substr(0, sep); t = t.substr(sep + 2); }
  m.text = t;
  fill(m, p, ts);
  on_text(m);
}
