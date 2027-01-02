#include "HostMesh.h"
#include <algorithm>
#include <chrono>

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
  auto pkt = selfAdvert(name);
  if (!pkt) return false;
  if (flood) sendFlood(pkt, 0, (uint8_t) path_hash_size); else sendZeroHop(pkt);
  return true;
}

std::string HostMesh::businessCard(const std::string& name) {
  auto pkt = selfAdvert(name);
  if (!pkt) return "";
  pkt->header |= ROUTE_TYPE_FLOOD;
  uint8_t buf[MAX_TRANS_UNIT + 1];
  int len = pkt->writeTo(buf);
  releasePacket(pkt);
  return "meshcore://" + toHex(buf, len);
}

bool HostMesh::sendNearby(const uint8_t* data, size_t len) {
  auto pkt = createControlData(data, len);
  if (!pkt) return false;
  sendZeroHop(pkt);
  return true;
}

bool HostMesh::sendTraceAlong(uint32_t tag, int hash_size, const std::vector<uint8_t>& path) {
  auto pkt = createTrace(tag, 0, hash_size == 2 ? 1 : 0);
  if (!pkt) return false;
  sendDirect(pkt, path.data(), (uint8_t) path.size());
  return true;
}

void HostMesh::onTraceRecv(mesh::Packet*, uint32_t tag, uint32_t, uint8_t flags, const uint8_t* path_snrs, const uint8_t*, uint8_t path_len) {
  std::vector<float> s;
  for (int i = 0; i < path_len >> (flags & 3); i++) s.push_back((int8_t) path_snrs[i] / 4.0f);
  on_trace(tag, s);
}

void HostMesh::log(const char* dir, mesh::Packet* p, int len) {
  static const char* TYPES[16] = { "REQ", "RESPONSE", "TXT", "ACK", "ADVERT", "GRP_TXT", "GRP_DATA", "ANON_REQ",
                                   "PATH", "TRACE", "MULTIPART", "CONTROL", "?", "?", "?", "RAW" };
  bool rx = dir[0] == 'r';
  if (rx) _last_flood = p->isRouteFlood();
  auto& r = _host_radio.last();
  PacketLog e;
  e.time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  e.time = (uint32_t) (e.time_ms / 1000);
  e.number = ++_packet_number;
  e.dir = dir;
  e.link = rx ? r.link : dir[0] == 't' ? _host_radio.sentOver() : "";
  e.type = TYPES[p->getPayloadType() & 15];
  e.route = p->isRouteFlood() ? "FLOOD" : "DIRECT";
  e.len = len;
  e.hops = p->getPathHashCount();
  e.has_signal = rx && r.has_signal;
  e.snr = r.snr;
  e.rssi = r.rssi;
  if (rx) e.from = r.from;
  uint8_t raw[MAX_TRANS_UNIT + 16];
  if (p->getRawLength() <= (int) sizeof(raw)) {
    int n = p->writeTo(raw);
    e.raw.assign((const char*) raw, n);
    if (e.link.find("LoRa") != std::string::npos) e.airtime = _host_radio.getEstAirtimeFor(n);
  }
  uint8_t hash[MAX_HASH_SIZE];
  p->calculatePacketHash(hash);
  e.hash.assign((const char*) hash, sizeof(hash));
  examine(e, p);
  on_packet(e);
  if (rx && p->isRouteFlood() && e.hops > 0) on_route(p->path, p->path_len);
}

// Reads what the core does not report: repeated packets, our own ones, and whether an advert is genuine.
void HostMesh::examine(PacketLog& e, const mesh::Packet* p) {
  const uint8_t* d = p->payload;
  const int n = p->payload_len, t = p->getPayloadType();
  uint8_t plain[MAX_PACKET_PAYLOAD + 16];
  if (t == PAYLOAD_TYPE_ADVERT) {
    const int head = PUB_KEY_SIZE + 4;
    if (n < head + SIGNATURE_SIZE) return;
    std::string msg((const char*) d, head);
    msg.append((const char*) d + head + SIGNATURE_SIZE, std::min(n - head - SIGNATURE_SIZE, (int) MAX_ADVERT_DATA_SIZE));
    e.signature = mesh::Identity(d).verify(d + PUB_KEY_SIZE + 4, (const uint8_t*) msg.data(), (int) msg.size());
  } else if (t == PAYLOAD_TYPE_GRP_TXT || t == PAYLOAD_TYPE_GRP_DATA) {
    if (n <= 1 + CIPHER_MAC_SIZE) return;
    mesh::GroupChannel ch[4];
    for (int i = 0, k = searchChannelsByHash(d, ch, 4); i < k; i++) {
      int len = mesh::Utils::MACThenDecrypt(ch[i].secret, plain, d + 1, n - 1);
      if (len <= 0) continue;
      e.plain.assign((const char*) plain, len);
      e.channel.assign((const char*) ch[i].secret, PUB_KEY_SIZE);
      return;
    }
  } else if (t == PAYLOAD_TYPE_TXT_MSG || t == PAYLOAD_TYPE_REQ || t == PAYLOAD_TYPE_RESPONSE || t == PAYLOAD_TYPE_PATH) {
    if (n <= 2 + CIPHER_MAC_SIZE) return;
    for (int own = 0; own < 2; own++) {               // d[0] = receiver, d[1] = sender; both ends share one secret
      if (!self_id.isHashMatch(d + own)) continue;
      const uint8_t* other = d + 1 - own;
      for (int i = 0, k = searchPeersByHash(other); i < k; i++) {
        uint8_t secret[PUB_KEY_SIZE];
        getPeerSharedSecret(secret, i);
        int len = mesh::Utils::MACThenDecrypt(secret, plain, d + 2, n - 2);
        if (len <= 0) continue;
        e.plain.assign((const char*) plain, len);
        e.from_us = own == 1;
        int at = 0;                                    // the core only tells the position among the matching contacts
        forEachContact([&](const ContactInfo& c) { if (!c.isEmptySlot() && c.id.isHashMatch(other) && at++ == i) e.contact.assign((const char*) c.id.pub_key, PUB_KEY_SIZE); });
        return;
      }
    }
  }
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
