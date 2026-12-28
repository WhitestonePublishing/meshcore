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
  if (rx) _last_flood = p->isRouteFlood();
  auto& r = _host_radio.last();
  on_packet({ HostParts::_rtc.getCurrentTime(), dir, rx ? r.link : "", TYPES[p->getPayloadType() & 15], p->isRouteFlood() ? "FLOOD" : "DIRECT",
              len, p->getPathHashCount(), rx && r.has_signal, r.snr, r.rssi });
}

std::vector<std::string> HostMesh::pathHashes(const uint8_t* path, uint8_t path_len) {
  std::vector<std::string> out;
  int size = (path_len >> 6) + 1, n = path_len & 63;
  if (mesh::Packet::isValidPathLen(path_len)) for (int i = 0; i < n; i++) out.push_back(toHex(path + i * size, size));
  return out;
}

void HostMesh::heard(const ContactInfo& c, const uint8_t* path, uint8_t path_len) {
  if (importing) return;
  auto& r = _host_radio.last();
  on_heard(c.id.pub_key, { pathHashes(path, path_len), r.link, r.has_signal, r.snr, r.rssi });
}

bool HostMesh::onContactPathRecv(ContactInfo& from, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) {
  // A reply sent directly has used up its path on the way, so only a flooded one tells the route.
  if (_last_flood) heard(from, in_path, in_path_len);
  return BaseChatMesh::onContactPathRecv(from, in_path, in_path_len, out_path, out_path_len, extra_type, extra, extra_len);
}

void HostMesh::fill(IncomingText& m, mesh::Packet* p, uint32_t ts) {
  auto& r = _host_radio.last();
  m.timestamp = ts;
  m.hops = p->isRouteFlood() ? p->getPathHashCount() : -1;
  if (p->isRouteFlood()) m.path = pathHashes(p->path, p->path_len);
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
  if (p->isRouteFlood()) heard(c, p->path, p->path_len);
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
