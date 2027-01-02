#pragma once
#include <functional>
#include <helpers/BaseChatMesh.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include "Radio.h"
#include "Util.h"
#include "platform.h"

struct IncomingText {
  bool channel = false;
  uint8_t key[32];          // contact public key or channel secret
  std::string sender, text;
  uint32_t timestamp = 0;   // sender's clock
  int hops = -1;            // -1 = direct route, hop count unknown
  bool has_signal = false;
  float snr = 0, rssi = 0;
  std::string link;
  std::vector<std::string> path;    // repeaters (key prefixes in hex) from the sender to us
};

/** How a contact was last heard. Only the last hop to this node has a measured signal. */
struct Heard { std::vector<std::string> path; std::string link; bool has_signal; float snr, rssi; };

struct PacketLog {
  uint32_t time = 0;
  std::string dir, link, type, route;
  int len = 0, hops = 0;
  bool has_signal = false;
  float snr = 0, rssi = 0;
  // only for the export
  uint64_t number = 0, time_ms = 0;
  std::string from;               // network address of the neighbour
  uint32_t airtime = 0;           // calculated time on air, 0 = not sent over LoRa
  std::string raw, plain, hash;   // whole packet, decrypted content (if we have the key), packet hash; binary
  std::string channel, contact;   // channel secret or public key whose key fitted; binary
  bool from_us = false;           // contact is the receiver, not the sender
  int signature = -1;             // adverts: 1 = valid, 0 = forged
};

struct SysClock : mesh::RTCClock {
  uint32_t getCurrentTime() override { return (uint32_t) time(nullptr); }
  void setCurrentTime(uint32_t) override {}     // the PC clock is authoritative
};
struct SysMillis : mesh::MillisecondClock { unsigned long getMillis() override { return millis(); } };
struct SysRNG : mesh::RNG { void random(uint8_t* d, size_t n) override { osRandom(d, n); } };

/** Must be constructed before BaseChatMesh, whose constructor already calls into these. */
struct HostParts {
  SysMillis _clock_ms;
  SysRNG _rng;
  SysClock _rtc;
  StaticPoolPacketManager _pool{ 64 };
  SimpleMeshTables _tables;
};

/** MeshCore chat node whose user interface is a set of callbacks. */
class HostMesh : private HostParts, public BaseChatMesh {
public:
  std::function<void(const IncomingText&)> on_text;
  std::function<void(uint32_t ack)> on_ack;
  std::function<void(const PacketLog&)> on_packet;
  std::function<void()> on_contacts_changed;
  std::function<void(const uint8_t* pub_key, const Heard&)> on_heard;
  std::function<void(const uint8_t* path, uint8_t path_len)> on_route;      // repeaters a received packet has passed
  std::function<void(const uint8_t* pub_key, const uint8_t* data, size_t len)> on_response;
  std::function<void(const uint8_t* pub_key, const char* text)> on_command_reply;
  std::function<void(uint32_t tag, const std::vector<float>& snrs)> on_trace;
  std::function<void(const uint8_t* data, size_t len)> on_control;

  bool repeat = false;          // forward packets of others (acts as a repeater / LAN<->LoRa bridge)
  int max_hops = 8;
  int path_hash_size = 1;       // bytes each repeater adds to the path of packets we send as flood (1..3)
  bool send_position = false;   // include lat/lon in our adverts, readable for everyone
  double lat = 0, lon = 0;
  float duty_cycle = 0.10f;
  bool importing = false;       // a contact link is being processed, nothing came over the air

  HostMesh(HostRadio& radio) : BaseChatMesh(radio, _clock_ms, HostParts::_rng, HostParts::_rtc, _pool, HostParts::_tables), _host_radio(radio) {}

  void setIdentity(const mesh::LocalIdentity& id) { self_id = id; }
  mesh::LocalIdentity newIdentity();
  SysClock& clock() { return HostParts::_rtc; }
  void forEachContact(const std::function<void(const ContactInfo&)>& f);
  bool sendAdvert(const std::string& name, bool flood);
  std::string businessCard(const std::string& name);
  bool sendNearby(const uint8_t* data, size_t len);       // control data, only for direct neighbours
  bool sendTraceAlong(uint32_t tag, int hash_size, const std::vector<uint8_t>& path);     // hash_size: 1 or 2
  static std::vector<std::string> pathHashes(const uint8_t* path, uint8_t path_len);
  // The base covers slow LoRa hops behind a LAN bridge, where our own air time is ~0.
  uint32_t calcFloodTimeoutMillisFor(uint32_t t) const override { return 5000 + 16 * t; }
  uint32_t calcDirectTimeoutMillisFor(uint32_t t, uint8_t path_len) const override { return 4000 + (6 * t + 250) * ((path_len & 63) + 1); }

protected:
  float getAirtimeBudgetFactor() const override { return 1.0f / duty_cycle - 1.0f; }
  int calcRxDelay(float, uint32_t) const override { return 0; }
  bool allowPacketForward(const mesh::Packet* p) override { return repeat && (!p->isRouteFlood() || p->getPathHashCount() < max_hops); }
  void sendFloodScoped(const ContactInfo&, mesh::Packet* p, uint32_t delay_millis = 0) override { sendFlood(p, delay_millis, (uint8_t) path_hash_size); }
  void sendFloodScoped(const mesh::GroupChannel&, mesh::Packet* p, uint32_t delay_millis = 0) override { sendFlood(p, delay_millis, (uint8_t) path_hash_size); }
  bool shouldOverwriteWhenFull() const override { return true; }
  void logRx(mesh::Packet* p, int len, float) override { log("rx", p, len); }
  void logTx(mesh::Packet* p, int len) override { log("tx", p, len); }
  void logTxFail(mesh::Packet* p, int len) override { log("fail", p, len); }

  void onDiscoveredContact(ContactInfo& c, bool, uint8_t path_len, const uint8_t* path) override { heard(c, path, path_len); on_contacts_changed(); }
  bool onContactPathRecv(ContactInfo& from, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) override;
  void onContactPathUpdated(const ContactInfo&) override { on_contacts_changed(); }
  ContactInfo* processAck(const uint8_t* data) override { uint32_t a; memcpy(&a, data, 4); on_ack(a); return NULL; }
  void onMessageRecv(const ContactInfo& c, mesh::Packet* p, uint32_t ts, const char* text) override { contactText(c, p, ts, text); }
  void onSignedMessageRecv(const ContactInfo& c, mesh::Packet* p, uint32_t ts, const uint8_t* sender_prefix, const char* text) override;
  void onChannelMessageRecv(const mesh::GroupChannel& ch, mesh::Packet* p, uint32_t ts, const char* text) override;
  void onCommandDataRecv(const ContactInfo& c, mesh::Packet*, uint32_t, const char* text) override { on_command_reply(c.id.pub_key, text); }
  void onTraceRecv(mesh::Packet*, uint32_t tag, uint32_t, uint8_t flags, const uint8_t* path_snrs, const uint8_t*, uint8_t path_len) override;
  void onControlDataRecv(mesh::Packet* p) override { on_control(p->payload, p->payload_len); }
  // Remote commands from the mesh are deliberately not accepted on a PC.
  void onCLICommandRecv(const ContactInfo&, mesh::Packet*, uint32_t, const char*, char*) override {}
  uint8_t onContactRequest(const ContactInfo&, uint32_t, const uint8_t*, uint8_t, uint8_t*) override { return 0; }
  void onContactResponse(const ContactInfo& c, const uint8_t* data, uint8_t len) override { on_response(c.id.pub_key, data, len); }
  void onSendTimeout() override {}      // Node tracks every message on its own

private:
  mesh::Packet* selfAdvert(const std::string& name) {
    return send_position ? createSelfAdvert(name.c_str(), lat, lon) : createSelfAdvert(name.c_str());
  }
  void heard(const ContactInfo& c, const uint8_t* path, uint8_t path_len);
  void log(const char* dir, mesh::Packet* p, int len);
  void examine(PacketLog& e, const mesh::Packet* p);
  void fill(IncomingText& m, mesh::Packet* p, uint32_t ts);
  void contactText(const ContactInfo& c, mesh::Packet* p, uint32_t ts, const std::string& text);

  HostRadio& _host_radio;
  bool _last_flood = false;
  uint64_t _packet_number = 0;
};
