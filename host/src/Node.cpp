#include <algorithm>
#include <fstream>
#include "Node.h"
#include "base64.hpp"
extern "C" {
#include <ge.h>
}

namespace fs = std::filesystem;

static const size_t MAX_MESSAGES = 5000;
static const char FORWARD_MARK[] = "\xE2\x86\xAA ";      // "↪ ": marks forwarded texts so rules never loop

json readJson(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return json();
  json j = json::parse(f, nullptr, false);
  if (j.is_discarded()) throw UserError("Datei ist beschädigt: " + p.filename().string());
  return j;
}

void writeJson(const fs::path& p, const json& j) {
  fs::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << dump(j, 2);
    f.flush();
    if (!f) throw UserError("Speichern fehlgeschlagen: " + p.filename().string());
  }
  fs::rename(tmp, p);
}

static std::string str(const json& j, const char* key, const std::string& def = "") {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : def;
}
static double num(const json& j, const char* key, double def, double lo, double hi, const char* label) {
  auto it = j.find(key);
  if (it == j.end() || it->is_null()) return def;
  if (!it->is_number() || it->get<double>() < lo || it->get<double>() > hi) throw UserError(std::string(label) + " ist außerhalb des erlaubten Bereichs");
  return it->get<double>();
}
static bool flag(const json& j, const char* key, bool def) {
  auto it = j.find(key);
  return it != j.end() && it->is_boolean() ? it->get<bool>() : def;
}
static std::string trim(std::string s) {
  while (!s.empty() && isspace((unsigned char) s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && isspace((unsigned char) s[i])) i++;
  return s.substr(i);
}

std::string Node::channelConv(const uint8_t* secret) {
  uint8_t h[8];
  mesh::Utils::sha256(h, 8, secret, 32);
  return "ch:" + toHex(h, 8);
}

Node::Node(const fs::path& dir, const fs::path& presets) : _dir(dir) {
  fs::create_directories(dir);
  _mesh = std::make_unique<HostMesh>(_radio);
  _mesh->on_text = [this](const IncomingText& m) { onText(m); };
  _mesh->on_ack = [this](uint32_t a) { onAck(a); };
  _mesh->on_contacts_changed = [this] { _contacts_dirty = true; _meta_rev = ++_rev; };
  _mesh->on_heard = [this](const uint8_t* key, const Heard& h) {
    _heard[toHex(key, 32)] = { h, _mesh->clock().getCurrentTime() };
    _repeaters->onHeard(toHex(key, 32), h);
    _contacts_dirty = true;
    _meta_rev = ++_rev;
  };
  _mesh->on_packet = [this](const PacketLog& p) { _packets.push_back(p); if (_packets.size() > 10000) _packets.pop_front(); };

  _repeaters = std::make_unique<Repeaters>(*_mesh, _radio);
  _repeaters->heard = [this](const std::string& key, uint32_t& time) -> const Heard* {
    auto h = _heard.find(key);
    if (h == _heard.end()) return nullptr;
    time = h->second.time;
    return &h->second.how;
  };
  _repeaters->on_contact_changed = _mesh->on_contacts_changed;
  _mesh->on_route = [this](const uint8_t* path, uint8_t len) { _repeaters->onRoute(path, len); };
  _mesh->on_response = [this](const uint8_t* key, const uint8_t* data, size_t len) { _repeaters->onResponse(toHex(key, 32), data, len); };
  _mesh->on_command_reply = [this](const uint8_t* key, const char* text) { _repeaters->onCommandReply(toHex(key, 32), text); };
  _mesh->on_trace = [this](uint32_t tag, const std::vector<float>& snrs) { _repeaters->onTrace(tag, snrs); };
  _mesh->on_control = [this](const uint8_t* data, size_t len) { _repeaters->onControl(data, len); };
  _repeaters->load(readJson(dir / "repeaters.json"));

  json id = readJson(dir / "identity.json");
  mesh::LocalIdentity self;
  if (id.is_null()) {
    self = _mesh->newIdentity();
    uint8_t raw[PRV_KEY_SIZE + PUB_KEY_SIZE];
    self.writeTo(raw, sizeof(raw));
    writeJson(dir / "identity.json", { {"private_key", toHex(raw, PRV_KEY_SIZE)}, {"public_key", toHex(self.pub_key, PUB_KEY_SIZE)} });
  } else {
    std::vector<uint8_t> prv;
    if (!fromHex(str(id, "private_key"), prv) || prv.size() != PRV_KEY_SIZE) throw UserError("Datei ist beschädigt: identity.json");
    self.readFrom(prv.data(), prv.size());
  }
  _mesh->setIdentity(self);
  _pubkey = toHex(self.pub_key, PUB_KEY_SIZE);

  _cfg = readJson(dir / "config.json");
  if (_cfg.is_null()) {
    _cfg = {
      {"name", "PC-" + _pubkey.substr(0, 4)},
      {"lan", { {"enabled", true}, {"port", 47360}, {"peers", json::array()} }},
      {"lora", { {"enabled", false}, {"port", ""}, {"freq_mhz", 869.618}, {"bw_khz", 62.5}, {"sf", 8}, {"cr", 8}, {"tx_dbm", 22}, {"duty_percent", 10}, {"path_hash_size", 1} }},
      {"repeat", false}, {"max_hops", 8}, {"advert_hours", 0},
      {"channels", json::array({ { {"name", "Public"}, {"secret", "8b3387e9c5cdea6ac9e5edbaa115cd7200000000000000000000000000000000"} } })},
      {"rules", json::array()}
    };
    save();
  }

  _mail = readJson(dir / "mail.json");
  if (!_mail.is_object()) {
    json p = readJson(presets);                 // optional file next to the program
    _mail = { {"host", str(p, "host")}, {"port", p.is_object() ? p.value("port", 465) : 465}, {"user", str(p, "user")}, {"from", str(p, "from")},
              {"password", ""}, {"queue", json::array()} };
  }

  json contacts = readJson(dir / "contacts.json");
  if (contacts.is_array()) for (auto& c : contacts) {
    std::vector<uint8_t> key, path;
    if (!fromHex(str(c, "key"), key) || key.size() != 32 || !fromHex(str(c, "path"), path)) continue;
    ContactInfo ci{};
    ci.id = mesh::Identity(key.data());
    StrHelper::strncpy(ci.name, str(c, "name").c_str(), sizeof(ci.name));
    ci.type = c.value("type", 1);
    ci.flags = c.value("flags", 0);
    ci.out_path_len = OUT_PATH_UNKNOWN;
    int pl = c.value("path_len", (int) OUT_PATH_UNKNOWN);
    if (pl != OUT_PATH_UNKNOWN && mesh::Packet::isValidPathLen((uint8_t) pl) && path.size() <= MAX_PATH_SIZE
        && path.size() == (size_t) (pl & 63) * ((pl >> 6) + 1)) {
      ci.out_path_len = (uint8_t) pl;
      memcpy(ci.out_path, path.data(), path.size());
    }
    ci.last_advert_timestamp = c.value("advert_time", 0u);
    ci.lastmod = c.value("last_heard", 0u);
    ci.gps_lat = c.value("lat", 0);
    ci.gps_lon = c.value("lon", 0);
    _mesh->addContact(ci);
    if (c.contains("heard") && c["heard"].is_object()) {
      auto& h = c["heard"];
      HeardAt a{ { h.value("path", std::vector<std::string>()), str(h, "link"), h.contains("snr"), h.value("snr", 0.0f), h.value("rssi", 0.0f) }, h.value("time", 0u) };
      _heard[toHex(key.data(), 32)] = a;
    }
  }

  // History is an append-only log; later lines for the same id replace earlier ones.
  fs::path hist = dir / "messages.jsonl";
  size_t lines = 0;
  {
    std::ifstream f(hist, std::ios::binary);
    std::map<uint64_t, Message> all;
    std::string line;
    while (std::getline(f, line)) {
      json j = json::parse(line, nullptr, false);
      if (!j.is_object()) continue;       // e.g. a line cut off by a power failure
      lines++;
      Message m{};
      m.id = j.value("id", (uint64_t) 0);
      m.conv = str(j, "conv"); m.sender = str(j, "sender"); m.text = str(j, "text"); m.status = str(j, "status"); m.link = str(j, "link");
      m.out = flag(j, "out", false);
      m.time = j.value("time", 0u); m.sender_time = j.value("sender_time", 0u);
      m.hops = j.value("hops", -1);
      m.has_signal = j.contains("snr") && j["snr"].is_number();
      if (m.has_signal) { m.snr = j.value("snr", 0.0f); m.rssi = j.value("rssi", 0.0f); }
      m.path = j.value("path", std::vector<std::string>());
      if (j.contains("fwd") && j["fwd"].is_array()) m.fwd = j["fwd"];
      if (m.status == "sending") m.status = "failed";     // was in flight when the program ended
      m.rev = 1;
      if (m.id) all[m.id] = m;
    }
    for (auto& e : all) _msgs.push_back(e.second);
    while (_msgs.size() > MAX_MESSAGES) _msgs.pop_front();
    if (!_msgs.empty()) _next_id = _msgs.back().id + 1;
  }
  if (lines > _msgs.size() + 1000) {
    fs::path tmp = dir / "messages.tmp";
    { std::ofstream f(tmp, std::ios::binary | std::ios::trunc); for (auto& m : _msgs) f << dump(toJson(m)) << "\n"; }
    fs::rename(tmp, hist);
  }
  migrateMail();
  for (auto& e : _mail["queue"]) if (e.is_object()) _mail_queue.push_back({ e.value("id", (uint64_t) 0), str(e, "to"), str(e, "rule"), 0, 0 });
  for (auto& m : _msgs) for (auto& f : m.fwd) {      // only mails survive a restart in the queue
    bool queued = f["kind"] == "mail" && std::any_of(_mail_queue.begin(), _mail_queue.end(), [&](const QueuedMail& e) { return e.id == m.id && f["target"] == e.to; });
    if (f["state"] == "wait" && !queued) f["state"] = "error";
  }
  _history.open(hist, std::ios::binary | std::ios::app);

  keepAwake(_cfg.value("keep_awake", false));
  _rev = _meta_rev = 2;
  applySettings();
  _mesh->begin();
}

Node::~Node() {
  std::lock_guard<std::recursive_mutex> l(_m);
  try { if (_contacts_dirty) saveContacts(); } catch (...) {}
  try { if (_repeaters->dirty) saveRepeaters(); } catch (...) {}
}

void Node::save() { writeJson(_dir / "config.json", _cfg); }
void Node::saveRepeaters() { writeJson(_dir / "repeaters.json", _repeaters->save()); }

static json heardJson(const Heard& h, uint32_t time) {
  json j = { {"path", h.path}, {"link", h.link}, {"time", time} };
  if (h.has_signal) { j["snr"] = h.snr; j["rssi"] = h.rssi; }
  return j;
}

void Node::saveContacts() {
  auto a = json::array();
  _mesh->forEachContact([&](const ContactInfo& c) {
    bool known = c.out_path_len != OUT_PATH_UNKNOWN;
    a.push_back({ {"key", toHex(c.id.pub_key, 32)}, {"name", c.name}, {"type", c.type}, {"flags", c.flags}, {"path_len", c.out_path_len},
                  {"path", known ? toHex(c.out_path, (c.out_path_len & 63) * ((c.out_path_len >> 6) + 1)) : ""},
                  {"advert_time", c.last_advert_timestamp}, {"last_heard", c.lastmod}, {"lat", c.gps_lat}, {"lon", c.gps_lon} });
    auto h = _heard.find(toHex(c.id.pub_key, 32));
    if (h != _heard.end()) a.back()["heard"] = heardJson(h->second.how, h->second.time);
  });
  writeJson(_dir / "contacts.json", a);
  _contacts_dirty = false;
}

void Node::applySettings() {
  auto& lora = _cfg["lora"];
  auto& lan = _cfg["lan"];
  std::vector<std::unique_ptr<Link>> links;
  _radio.setLinks({});        // close ports first
  RadioParams p;
  p.freq_hz = (uint32_t) llround(lora.value("freq_mhz", 869.618) * 1e6);
  p.bw_hz = (uint32_t) llround(lora.value("bw_khz", 62.5) * 1e3);
  p.sf = lora.value("sf", 8);
  p.cr = lora.value("cr", 8);
  p.tx_dbm = lora.value("tx_dbm", 22);
  _radio.params = p;
  _radio.lora = lora.value("enabled", false);
  if (lan.value("enabled", true)) links.push_back(std::make_unique<LanLink>(lan.value("port", 47360), lan.value("peers", std::vector<std::string>())));
  if (_radio.lora) links.push_back(std::make_unique<KissLink>(lora.value("port", ""), p));
  _radio.setLinks(std::move(links));

  _mesh->duty_cycle = (float) (lora.value("duty_percent", 10.0) / 100.0);
  _mesh->path_hash_size = std::clamp(lora.value("path_hash_size", 1), 1, 3);
  _mesh->repeat = _cfg.value("repeat", false);
  _mesh->max_hops = _cfg.value("max_hops", 8);
  _next_advert = millis() + 60000;
  applyPosition();

  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails d{};
    if (i < (int) _cfg["channels"].size()) {
      std::vector<uint8_t> s;
      if (fromHex(str(_cfg["channels"][i], "secret"), s) && s.size() == 32) {
        memcpy(d.channel.secret, s.data(), 32);
        StrHelper::strncpy(d.name, str(_cfg["channels"][i], "name").c_str(), sizeof(d.name));
      }
    }
    _mesh->setChannel(i, d);
  }
}

void Node::loop() {
  std::lock_guard<std::recursive_mutex> l(_m);
  for (int i = 0; i < 16; i++) _mesh->loop();
  unsigned long now = millis();

  for (auto it = _pending.begin(); it != _pending.end();) {
    if ((long) (now - it->deadline) < 0) { ++it; continue; }
    bool again = it->attempt < 2;
    if (again) {
      it->attempt++;
      if (it->attempt == 2) {     // known path seems dead: last try floods and learns a new one
        auto c = _mesh->lookupContactByPubKey(it->key.data(), 32);
        if (c && c->out_path_len != OUT_PATH_UNKNOWN) { _mesh->resetPathTo(*c); _contacts_dirty = true; }
      }
      again = transmit(*it);
    }
    if (again) { ++it; continue; }
    if (auto m = find(it->id)) touch(*m, "failed");
    it = _pending.erase(it);
  }

  pumpMail();
  _repeaters->loop();

  int hours = _cfg.value("advert_hours", 0);
  if (hours > 0 && (long) (now - _next_advert) >= 0 && _radio.anyUp()) {
    _mesh->sendAdvert(_cfg["name"], true);
    _next_advert = now + hours * 3600000ul;
  }
  if (_contacts_dirty && now - _contacts_at > 5000) {
    _contacts_at = now;
    saveContacts();
  }
  if (_repeaters->dirty && now - _repeaters_at > 30000) {      // changes with almost every packet
    _repeaters_at = now;
    saveRepeaters();
  }
}

json Node::toJson(const Message& m) {
  json j = { {"id", m.id}, {"conv", m.conv}, {"out", m.out}, {"sender", m.sender}, {"text", m.text}, {"status", m.status},
             {"time", m.time}, {"sender_time", m.sender_time}, {"hops", m.hops}, {"link", m.link} };
  if (m.has_signal) { j["snr"] = m.snr; j["rssi"] = m.rssi; }
  if (!m.path.empty()) j["path"] = m.path;
  if (m.fwd.is_array() && !m.fwd.empty()) j["fwd"] = m.fwd;
  return j;
}

void Node::setForward(uint64_t id, const std::string& kind, const std::string& target, const std::string& state) {
  auto m = find(id);
  if (!m) return;
  auto list = json::array();
  for (auto& f : m->fwd) if (f["kind"] != kind || f["target"] != target) list.push_back(f);
  if (!state.empty()) list.push_back({ {"kind", kind}, {"target", target}, {"state", state}, {"time", (uint32_t) time(nullptr)} });
  m->fwd = list;
  m->rev = ++_rev;
  append(*m);
}

void Node::append(const Message& m) { _history << dump(toJson(m)) << "\n"; _history.flush(); }

Node::Message& Node::addMessage(Message m) {
  m.id = _next_id++;
  m.rev = ++_rev;
  m.time = _mesh->clock().getCurrentTime();
  _msgs.push_back(std::move(m));
  if (_msgs.size() > MAX_MESSAGES) _msgs.pop_front();
  append(_msgs.back());
  return _msgs.back();
}

void Node::touch(Message& m, const std::string& status) {
  m.status = status;
  m.rev = ++_rev;
  append(m);
}

Node::Message* Node::find(uint64_t id) {
  for (auto it = _msgs.rbegin(); it != _msgs.rend(); ++it) if (it->id == id) return &*it;
  return nullptr;
}

ContactInfo* Node::contact(const std::string& conv) {
  std::vector<uint8_t> k;
  if (conv.rfind("c:", 0) != 0 || !fromHex(conv.substr(2), k) || k.size() != 32) return nullptr;
  return _mesh->lookupContactByPubKey(k.data(), 32);
}

int Node::channelIndex(const std::string& conv) {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails d;
    if (_mesh->getChannel(i, d) && d.name[0] && channelConv(d.channel.secret) == conv) return i;
  }
  return -1;
}

std::string Node::convName(const std::string& conv) {
  if (auto c = contact(conv)) return c->name;
  ChannelDetails d;
  int i = channelIndex(conv);
  return i >= 0 && _mesh->getChannel(i, d) ? d.name : "";
}

void Node::onText(const IncomingText& in) {
  Message m{};
  m.conv = in.channel ? channelConv(in.key) : "c:" + toHex(in.key, 32);
  m.sender = in.sender; m.text = in.text; m.sender_time = in.timestamp;
  m.hops = in.hops; m.path = in.path; m.link = in.link; m.has_signal = in.has_signal; m.snr = in.snr; m.rssi = in.rssi;
  m.status = "received";
  int n = 0;      // a retry of a message whose ACK got lost arrives as a new packet
  for (auto it = _msgs.rbegin(); it != _msgs.rend() && n < 300; ++it, ++n)
    if (!it->out && it->sender_time == m.sender_time && it->conv == m.conv && it->sender == m.sender && it->text == m.text) return;
  Message copy = addMessage(m);
  runRules(copy);
}

void Node::onAck(uint32_t ack) {
  for (auto it = _pending.begin(); it != _pending.end(); ++it) {
    for (uint32_t a : it->acks) {
      if (a != ack) continue;
      if (auto m = find(it->id)) touch(*m, "delivered");
      _pending.erase(it);
      return;
    }
  }
}

bool Node::transmit(Pending& p) {
  auto c = _mesh->lookupContactByPubKey(p.key.data(), 32);
  if (!c) return false;
  uint32_t ack = 0, timeout = 0;
  if (_mesh->sendMessage(*c, p.timestamp, (uint8_t) p.attempt, p.text.c_str(), ack, timeout) == MSG_SEND_FAILED) return false;
  p.acks.push_back(ack);
  p.deadline = millis() + timeout;
  return true;
}

uint64_t Node::sendText(const std::string& conv, const std::string& text) {
  if (text.empty()) throw UserError("Die Nachricht ist leer");
  if (text.find('\0') != std::string::npos || !mesh::isValidUtf8TextAndPadding((const uint8_t*) text.data(), text.size())) throw UserError("Die Nachricht enthält ungültige Zeichen");
  if (!_radio.anyUp()) throw UserError("Keine Verbindung aktiv. Prüfe die Einstellungen unter Verbindungen.");
  Message m{};
  m.conv = conv; m.text = text; m.out = true; m.hops = -1;
  m.sender = _cfg["name"];
  m.sender_time = _mesh->clock().getCurrentTimeUnique();

  if (auto c = contact(conv)) {
    if (text.size() > MAX_TEXT_LEN) throw UserError("Die Nachricht ist zu lang");
    if (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_SENSOR) throw UserError("Dieses Gerät nimmt keine Nachrichten an");
    Pending p{ 0, std::vector<uint8_t>(c->id.pub_key, c->id.pub_key + 32), text, m.sender_time, 0, {}, 0 };
    if (!transmit(p)) throw UserError("Senden fehlgeschlagen, bitte erneut versuchen");
    m.status = "sending";
    p.id = addMessage(m).id;
    _pending.push_back(p);
    return p.id;
  }
  int i = channelIndex(conv);
  if (i < 0) throw UserError("Unbekannter Empfänger");
  if (text.size() + m.sender.size() + 2 > MAX_TEXT_LEN) throw UserError("Die Nachricht ist zu lang");
  ChannelDetails d;
  _mesh->getChannel(i, d);
  if (!_mesh->sendGroupMessage(m.sender_time, d.channel, m.sender.c_str(), text.c_str(), (int) text.size())) throw UserError("Senden fehlgeschlagen, bitte erneut versuchen");
  m.status = "sent";        // channels have no delivery receipts
  return addMessage(m).id;
}

bool Node::ruleMatches(const json& r, const Message& m) {
  bool channel = m.conv.rfind("ch:", 0) == 0;
  std::string src = str(r, "source"), contains = str(r, "contains");
  return flag(r, "enabled", true) && (src == "any" || (src == "contacts" && !channel) || (src == "channels" && channel) || src == m.conv)
      && (contains.empty() || m.text.find(contains) != std::string::npos);
}

void Node::runRules(const Message& m) {
  bool forwarded = m.text.rfind(FORWARD_MARK, 0) == 0;
  bool channel = m.conv.rfind("ch:", 0) == 0;
  std::string conv_name = convName(m.conv);
  for (auto& r : _cfg["rules"]) {
    if (!ruleMatches(r, m)) continue;
    std::string id = str(r, "id");
    if (str(r, "action") == "mail") { queueMail(m.id, id, str(r, "target")); continue; }
    std::string label = channel ? conv_name + "/" + m.sender : m.sender;

    if (str(r, "action") == "webhook") {
      bool plain = str(r, "format") == "text";
      std::string body = plain ? label + ": " + m.text
        : dump({ {"event", "message"}, {"type", channel ? "channel" : "contact"}, {"conversation", m.conv}, {"conversation_name", conv_name},
                 {"sender", m.sender}, {"text", m.text}, {"time", m.time}, {"hops", m.hops}, {"link", m.link} });
      _webhook.post(str(r, "target"), plain ? "text/plain; charset=utf-8" : "application/json", body,
                    [this, id, msg = m.id, url = str(r, "target")](const std::string& e) {
                      std::lock_guard<std::recursive_mutex> l(_m);
                      ruleResult(id, e);
                      setForward(msg, "web", url, e.empty() ? "ok" : "error");
                    });
      setForward(m.id, "web", str(r, "target"), "wait");
      continue;
    }
    std::string target = str(r, "target");
    if (forwarded || target == m.conv) continue;
    auto& st = _rule_state[id];       // protects the shared radio channel
    uint32_t minute = m.time / 60;
    if (st.minute != minute) { st.minute = minute; st.count = 0; }
    if (st.count >= 6) { ruleResult(id, "Limit von 6 Nachrichten pro Minute erreicht"); setForward(m.id, "mesh", target, "error"); continue; }
    st.count++;
    size_t max = MAX_TEXT_LEN - (target.rfind("ch:", 0) == 0 ? _cfg["name"].get<std::string>().size() + 2 : 0);
    std::string error;
    try { sendText(target, utf8Cut(FORWARD_MARK + label + ": " + m.text, max)); } catch (const UserError& e) { error = e.what(); }
    ruleResult(id, error);
    setForward(m.id, "mesh", target, error.empty() ? "ok" : "error");
  }
}

void Node::ruleResult(const std::string& id, const std::string& error) {
  std::lock_guard<std::recursive_mutex> l(_m);
  if (id.empty()) return;
  auto& s = _rule_state[id];
  s.last = (uint32_t) time(nullptr);
  s.error = error;
  if (error.empty()) s.ok++;
  _meta_rev = ++_rev;
}

// ---- API ----

json Node::updates(uint64_t since) {
  std::lock_guard<std::recursive_mutex> l(_m);
  double window = 3600000.0, used = window * _mesh->duty_cycle - _mesh->getRemainingTxBudget();
  json r = { {"rev", _rev}, {"links", _radio.status()}, {"now", _mesh->clock().getCurrentTime()}, {"air_percent", std::max(0.0, used / window * 100.0)} };
  auto msgs = json::array();
  for (auto& m : _msgs) if (m.rev > since) msgs.push_back(toJson(m));
  r["messages"] = msgs;
  if (_meta_rev > since) {
    json aliases = _cfg.value("aliases", json::object());
    auto cs = json::array(), chs = json::array(), rules = json::array();
    _mesh->forEachContact([&](const ContactInfo& c) {
      cs.push_back({ {"conv", "c:" + toHex(c.id.pub_key, 32)}, {"name", c.name}, {"type", c.type}, {"last_heard", c.lastmod},
                     {"hops", c.out_path_len == OUT_PATH_UNKNOWN ? json() : json(c.out_path_len & 63)} });
      auto h = _heard.find(toHex(c.id.pub_key, 32));
      std::string alias = str(aliases, toHex(c.id.pub_key, 32).c_str());
      if (!alias.empty()) cs.back()["alias"] = alias;
      if (c.gps_lat || c.gps_lon) cs.back()["pos"] = { c.gps_lat / 1e6, c.gps_lon / 1e6 };
      if (h != _heard.end()) cs.back()["heard"] = heardJson(h->second.how, h->second.time);
    });
    for (auto& c : _cfg["channels"]) {
      std::vector<uint8_t> s;
      if (!fromHex(str(c, "secret"), s) || s.size() != 32) continue;
      bool k128 = std::all_of(s.begin() + 16, s.end(), [](uint8_t b) { return b == 0; });
      chs.push_back({ {"conv", channelConv(s.data())}, {"name", str(c, "name")}, {"key", toHex(s.data(), k128 ? 16 : 32)} });
    }
    for (auto x : _cfg["rules"]) {
      auto& st = _rule_state[str(x, "id")];
      x["state"] = { {"last", st.last}, {"ok", st.ok}, {"error", st.error} };
      rules.push_back(x);
    }
    json s = _cfg;
    s["tile_url"] = tileUrl();
    s.erase("channels"); s.erase("rules"); s.erase("read"); s.erase("aliases");
    r["meta"] = { {"public_key", _pubkey}, {"contacts", cs}, {"channels", chs}, {"rules", rules}, {"settings", s}, {"mail", mailStatus()}, {"read", _cfg.value("read", json::object())} };
  }
  return r;
}

json Node::packets(bool all) {
  std::lock_guard<std::recursive_mutex> l(_m);
  auto a = json::array();
  for (auto it = _packets.rbegin(); it != _packets.rend() && (all || a.size() < 200); ++it) {
    json j = { {"time", it->time}, {"dir", it->dir}, {"link", it->link}, {"type", it->type}, {"route", it->route}, {"len", it->len}, {"hops", it->hops} };
    if (it->has_signal) { j["snr"] = it->snr; j["rssi"] = it->rssi; }
    if (all) {
      auto hex = [](const std::string& s) { return toHex((const uint8_t*) s.data(), s.size()); };
      j.update({ {"number", it->number}, {"time_ms", it->time_ms}, {"raw", hex(it->raw)}, {"hash", hex(it->hash)} });
      if (!it->from.empty()) j["from"] = it->from;
      if (it->airtime) j["airtime"] = it->airtime;
      if (it->signature >= 0) j["signature"] = it->signature == 1;
      if (!it->plain.empty()) j["plain"] = hex(it->plain);
      if (!it->channel.empty()) j["channel"] = channelConv((const uint8_t*) it->channel.data());
      if (!it->contact.empty()) { j["contact"] = "c:" + hex(it->contact); j["from_us"] = it->from_us; }
    }
    a.push_back(j);
  }
  return { {"packets", a}, {"total", _packets.size()}, {"sent", _mesh->getNumSentFlood() + _mesh->getNumSentDirect()}, {"received", _mesh->getNumRecvFlood() + _mesh->getNumRecvDirect()},
           {"tx_air_ms", _mesh->getTotalAirTime()}, {"tx_budget_ms", _mesh->getRemainingTxBudget()} };
}

json Node::repeaters() {
  std::lock_guard<std::recursive_mutex> l(_m);
  return _repeaters->list();
}

void Node::queryRepeaters(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  if (!_radio.anyUp()) throw UserError("Keine Verbindung aktiv. Prüfe die Einstellungen unter Verbindungen.");
  std::vector<std::string> keys;
  if (q.contains("convs") && q["convs"].is_array()) for (auto& c : q["convs"]) {
    std::string s = c.is_string() ? c.get<std::string>() : "";
    if (!contact(s)) throw UserError("Unbekannter Repeater");
    keys.push_back(s.substr(2));
  }
  if (keys.empty()) throw UserError("Bitte einen Repeater auswählen");
  std::string pw = str(q, "password");
  if (pw.size() > 15 || pw.find('\0') != std::string::npos) throw UserError("Passwörter von Repeatern haben höchstens 15 Zeichen");
  if (!pw.empty() && keys.size() > 1) throw UserError("Ein Passwort gilt immer nur für einen Repeater");
  _repeaters->query(keys, pw);
}

void Node::searchRepeaters() {
  std::lock_guard<std::recursive_mutex> l(_m);
  if (!_radio.anyUp()) throw UserError("Keine Verbindung aktiv. Prüfe die Einstellungen unter Verbindungen.");
  _repeaters->discover();
}

void Node::stopRepeaters() {
  std::lock_guard<std::recursive_mutex> l(_m);
  _repeaters->stop();
}

json Node::send(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string to = str(q, "to");
  if (to.rfind("c:", 0) != 0 && to.rfind("ch:", 0) != 0) {      // convenience for scripts: address by name
    std::vector<std::string> hits;
    _mesh->forEachContact([&](const ContactInfo& c) { if (to == c.name) hits.push_back("c:" + toHex(c.id.pub_key, 32)); });
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) { ChannelDetails d; if (_mesh->getChannel(i, d) && d.name[0] && to == d.name) hits.push_back(channelConv(d.channel.secret)); }
    if (hits.empty()) throw UserError("Unbekannter Empfänger");
    if (hits.size() > 1) throw UserError("Der Name ist nicht eindeutig, bitte die Kennung verwenden");
    to = hits[0];
  }
  return { {"id", sendText(to, trim(str(q, "text")))} };
}

json Node::advert(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  if (!_radio.anyUp()) throw UserError("Keine Verbindung aktiv. Prüfe die Einstellungen unter Verbindungen.");
  if (!_mesh->sendAdvert(_cfg["name"], flag(q, "flood", true))) throw UserError("Senden fehlgeschlagen, bitte erneut versuchen");
  return { {"ok", true} };
}

json Node::card() {
  std::lock_guard<std::recursive_mutex> l(_m);
  return { {"card", _mesh->businessCard(_cfg["name"])} };
}

void Node::importCard(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string s = trim(str(q, "card"));
  std::vector<uint8_t> raw;
  if (s.rfind("meshcore://", 0) != 0 || !fromHex(s.substr(11), raw) || raw.empty() || raw.size() > MAX_TRANS_UNIT) throw UserError("Das ist kein gültiger Kontakt-Link (meshcore://…)");
  auto count = [&] { return _mesh->getNumContacts(); };
  int before = count();
  uint64_t rev = _meta_rev;
  if (!_mesh->importContact(raw.data(), (uint8_t) raw.size())) throw UserError("Das ist kein gültiger Kontakt-Link (meshcore://…)");
  _mesh->importing = true;
  _mesh->loop();        // the core processes it like a received advert, including the signature check
  _mesh->importing = false;
  if (count() == before && _meta_rev == rev) throw UserError("Der Kontakt ist schon bekannt oder der Link ist ungültig");
}

// Adds a contact whose public key was passed on some other way. It is not verified by an advert yet.
json Node::addContact(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string hex, name = trim(str(q, "name"));
  for (char c : str(q, "key")) if (!isspace((unsigned char) c)) hex += c;
  std::vector<uint8_t> key;
  if (!fromHex(hex, key) || key.size() != PUB_KEY_SIZE) throw UserError("Der öffentliche Schlüssel muss aus 64 Zeichen bestehen (0 bis 9, A bis F)");
  ge_p3 point;
  if (ge_frombytes_negate_vartime(&point, key.data()) != 0 || std::all_of(key.begin(), key.end(), [](uint8_t b) { return b == 0; }))
    throw UserError("Das ist kein gültiger öffentlicher Schlüssel. Bitte auf Tippfehler prüfen.");
  if (toHex(key.data(), key.size()) == _pubkey) throw UserError("Das ist dein eigener Schlüssel");
  if (auto c = _mesh->lookupContactByPubKey(key.data(), PUB_KEY_SIZE)) throw UserError(std::string("Diesen Kontakt gibt es schon: ") + c->name);
  if (name.empty() || name.size() > 31 || mesh::validUtf8PrefixLength(name.c_str(), name.size()) != name.size() || std::any_of(name.begin(), name.end(), [](unsigned char x) { return x < 32; }))
    throw UserError("Der Name muss 1 bis 31 Zeichen lang sein (Umlaute zählen doppelt)");
  ContactInfo ci{};
  ci.id = mesh::Identity(key.data());
  StrHelper::strncpy(ci.name, name.c_str(), sizeof(ci.name));
  ci.type = (uint8_t) num(q, "type", ADV_TYPE_CHAT, ADV_TYPE_CHAT, ADV_TYPE_SENSOR, "Die Art");
  ci.out_path_len = OUT_PATH_UNKNOWN;       // the first message floods and learns the route
  if (!_mesh->addContact(ci)) throw UserError("Es ist kein Platz für weitere Kontakte");
  saveContacts();
  _meta_rev = ++_rev;
  return { {"conv", "c:" + toHex(key.data(), key.size())} };
}

std::string Node::tileUrl() {
  std::lock_guard<std::recursive_mutex> l(_m);
  return str(_cfg, "tile_url", "https://tile.openstreetmap.org/{z}/{x}/{y}.png");
}

void Node::applyPosition() {
  json p = _cfg.value("position", json::object());
  double f = pow(10.0, p.value("decimals", 5));
  _mesh->send_position = p.value("enabled", false);
  _mesh->lat = round(p.value("lat", 0.0) * f) / f;
  _mesh->lon = round(p.value("lon", 0.0) * f) / f;
}

void Node::saveSettings(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  json c = _cfg;
  if (q.contains("name")) {
    std::string n = trim(str(q, "name"));
    if (n.empty() || n.size() > 23 || n.find(':') != std::string::npos || mesh::validUtf8PrefixLength(n.c_str(), n.size()) != n.size()
        || std::any_of(n.begin(), n.end(), [](unsigned char x) { return x < 32; })) throw UserError("Der Name muss 1 bis 23 Zeichen lang sein und darf keinen Doppelpunkt enthalten (Umlaute zählen doppelt)");
    c["name"] = n;
  }
  if (q.contains("lan") && q["lan"].is_object()) {
    auto& s = q["lan"];
    auto& d = c["lan"];
    d["enabled"] = flag(s, "enabled", d.value("enabled", true));
    d["port"] = (int) num(s, "port", d.value("port", 47360), 1024, 65535, "Der UDP-Port");
    if (s.contains("peers") && s["peers"].is_array()) {
      auto peers = json::array();
      for (auto& p : s["peers"]) {
        std::string x = p.is_string() ? trim(p.get<std::string>()) : "";
        if (x.empty()) continue;
        if (x.size() > 200 || x.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:") != std::string::npos) throw UserError("Ungültige Gegenstelle: " + x);
        peers.push_back(x);
      }
      if (peers.size() > 16) throw UserError("Höchstens 16 Gegenstellen");
      d["peers"] = peers;
    }
  }
  if (q.contains("lora") && q["lora"].is_object()) {
    auto& s = q["lora"];
    auto& d = c["lora"];
    d["enabled"] = flag(s, "enabled", d.value("enabled", false));
    d["port"] = str(s, "port", str(d, "port"));
    if (d["enabled"] && str(d, "port").empty()) throw UserError("Bitte den Anschluss des Funkmodems auswählen");
#ifdef _WIN32
    std::string p = d["port"];
    if (!p.empty() && (p.rfind("COM", 0) != 0 || p.size() > 6 || p.find_first_not_of("0123456789", 3) != std::string::npos)) throw UserError("Ungültiger Anschluss");
#endif
    d["freq_mhz"] = num(s, "freq_mhz", d.value("freq_mhz", 869.618), 150, 960, "Die Frequenz");
    d["bw_khz"] = num(s, "bw_khz", d.value("bw_khz", 62.5), 7.8, 500, "Die Bandbreite");
    d["sf"] = (int) num(s, "sf", d.value("sf", 8), 5, 12, "Der Spreizfaktor");
    d["cr"] = (int) num(s, "cr", d.value("cr", 8), 5, 8, "Die Coderate");
    d["tx_dbm"] = (int) num(s, "tx_dbm", d.value("tx_dbm", 22), 0, 22, "Die Sendeleistung");
    d["duty_percent"] = num(s, "duty_percent", d.value("duty_percent", 10.0), 0.1, 100, "Die Sendezeit");
    double size = num(s, "path_hash_size", d.value("path_hash_size", 1), 1, 3, "Die Kennungslänge");
    if (size != (int) size) throw UserError("Die Kennungslänge muss 1, 2 oder 3 Byte sein");
    d["path_hash_size"] = (int) size;
  }
  c["repeat"] = flag(q, "repeat", c.value("repeat", false));
  c["max_hops"] = (int) num(q, "max_hops", c.value("max_hops", 8), 1, 63, "Die Zahl der Stationen");
  c["advert_hours"] = (int) num(q, "advert_hours", c.value("advert_hours", 0), 0, 168, "Das Intervall");
  if (q.contains("accent")) {
    std::string a = str(q, "accent");
    if (a.size() != 7 || a[0] != '#' || a.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) throw UserError("Bitte einen Farbcode wie #0B5D3B angeben");
    c["accent"] = a;
  }
  if (q.contains("hide_parts")) {       // parts of names left out on the network map
    auto parts = json::array();
    if (q["hide_parts"].is_array()) for (auto& p : q["hide_parts"]) {
      std::string x = p.is_string() ? trim(p.get<std::string>()) : "";
      if (x.empty() || std::find(parts.begin(), parts.end(), json(x)) != parts.end()) continue;
      if (x.size() > 32 || parts.size() >= 50) throw UserError("Höchstens 50 Wortteile mit je 32 Zeichen");
      parts.push_back(x);
    }
    c["hide_parts"] = parts;
  }
  if (q.contains("position") && q["position"].is_object()) {
    auto& s = q["position"];
    json p = { {"enabled", flag(s, "enabled", false)}, {"decimals", (int) num(s, "decimals", 5, 2, 5, "Die Genauigkeit")} };
    bool set = s.contains("lat") && s["lat"].is_number() && s.contains("lon") && s["lon"].is_number();
    if (set) {
      p["lat"] = num(s, "lat", 0, -90, 90, "Der Breitengrad");
      p["lon"] = num(s, "lon", 0, -180, 180, "Der Längengrad");
    } else if (p["enabled"]) throw UserError("Bitte erst eine Position auswählen");
    c["position"] = p;
  }
  if (q.contains("theme")) {
    std::string t = str(q, "theme");
    if (t != "auto" && t != "light" && t != "dark") throw UserError("Unbekannte Darstellung");
    c["theme"] = t;
  }
  c["keep_awake"] = flag(q, "keep_awake", c.value("keep_awake", false));
  if (!keepAwake(c["keep_awake"])) throw UserError("Standby lässt sich auf diesem System nicht verhindern");
  json radio = c["lora"], radio_before = _cfg["lora"];       // the path hash size needs no reconnect
  radio.erase("path_hash_size");
  radio_before.erase("path_hash_size");
  bool links = c["lan"] != _cfg["lan"] || radio != radio_before;
  _cfg = c;
  save();
  if (links) applySettings();
  applyPosition();
  _mesh->path_hash_size = _cfg["lora"].value("path_hash_size", 1);
  _mesh->repeat = _cfg["repeat"];
  _mesh->max_hops = _cfg["max_hops"];
  _meta_rev = ++_rev;
}

json Node::addChannel(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string name = trim(str(q, "name")), key = trim(str(q, "key"));
  if (name.empty() || name.size() > 31) throw UserError("Der Kanalname muss 1 bis 31 Zeichen lang sein");
  if (_cfg["channels"].size() >= MAX_GROUP_CHANNELS) throw UserError("Es sind schon alle Kanalplätze belegt");
  uint8_t secret[32] = {};
  if (key.empty()) {
    if (name[0] == '#') mesh::Utils::sha256(secret, 16, (const uint8_t*) name.data(), (int) name.size());   // public hashtag channel
    else osRandom(secret, 16);
  } else {
    std::vector<uint8_t> raw;
    if (!fromHex(key, raw)) {
      raw.assign(key.size(), 0);
      raw.resize(decode_base64((const unsigned char*) key.data(), (unsigned) key.size(), raw.data()));
    }
    if (raw.size() != 16 && raw.size() != 32) throw UserError("Der Schlüssel muss 16 oder 32 Byte lang sein (Hex oder Base64)");
    memcpy(secret, raw.data(), raw.size());
    if (std::all_of(secret, secret + 32, [](uint8_t b) { return b == 0; })) throw UserError("Dieser Schlüssel ist nicht zulässig");
  }
  std::string conv = channelConv(secret);
  if (channelIndex(conv) >= 0) throw UserError("Diesen Kanal gibt es schon");
  _cfg["channels"].push_back({ {"name", name}, {"secret", toHex(secret, 32)} });
  save();
  ChannelDetails d{};
  memcpy(d.channel.secret, secret, 32);
  StrHelper::strncpy(d.name, name.c_str(), sizeof(d.name));
  _mesh->setChannel((int) _cfg["channels"].size() - 1, d);
  _meta_rev = ++_rev;
  return { {"conv", conv} };
}

void Node::removeChannel(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  int i = channelIndex(str(q, "conv"));
  if (i < 0) throw UserError("Unbekannter Kanal");
  auto rules = json::array();       // forwarding from this channel ends with it
  for (auto& r : _cfg["rules"]) if (str(r, "source") != str(q, "conv")) rules.push_back(r);
  _cfg["rules"] = rules;
  _cfg["channels"].erase(i);
  save();
  for (int k = i; k < MAX_GROUP_CHANNELS; k++) {
    ChannelDetails d{};
    if (k + 1 < MAX_GROUP_CHANNELS) _mesh->getChannel(k + 1, d);
    _mesh->setChannel(k, d);
  }
  _meta_rev = ++_rev;
}

void Node::removeContact(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  auto c = contact(str(q, "conv"));
  if (!c) throw UserError("Unbekannter Kontakt");
  ContactInfo copy = *c;
  _mesh->removeContact(copy);
  _heard.erase(toHex(copy.id.pub_key, 32));
  _repeaters->forget(toHex(copy.id.pub_key, 32));
  if (_cfg.contains("aliases") && _cfg["aliases"].is_object() && _cfg["aliases"].erase(toHex(copy.id.pub_key, 32))) save();
  saveContacts();
  _meta_rev = ++_rev;
}

void Node::resetPath(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  auto c = contact(str(q, "conv"));
  if (!c) throw UserError("Unbekannter Kontakt");
  _mesh->resetPathTo(*c);
  _contacts_dirty = true;
  _meta_rev = ++_rev;
}

// Own name for a contact. Kept by key in the settings, the name the device announces stays untouched.
void Node::setAlias(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string conv = str(q, "conv"), a = trim(str(q, "alias"));
  auto c = contact(conv);
  if (!c) throw UserError("Unbekannter Kontakt");
  if (a.size() > 60 || mesh::validUtf8PrefixLength(a.c_str(), a.size()) != a.size() || std::any_of(a.begin(), a.end(), [](unsigned char x) { return x < 32; }))
    throw UserError("Der Anzeigename darf höchstens 60 Zeichen lang sein (Umlaute zählen doppelt)");
  json cfg = _cfg;
  auto& list = cfg["aliases"];
  if (!list.is_object()) list = json::object();
  std::string key = toHex(c->id.pub_key, 32);
  if (a.empty()) list.erase(key); else list[key] = a;
  _cfg = cfg;
  save();
  _meta_rev = ++_rev;
}

// "a@x.de, b@y.de" -> list without duplicates
static std::vector<std::string> splitAddresses(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  auto lower = [](std::string x) { for (auto& c : x) c = (char) tolower((unsigned char) c); return x; };
  for (size_t i = 0; i <= s.size(); i++) {
    if (i < s.size() && !strchr(",; \t\r\n", s[i])) { cur += s[i]; continue; }
    if (!cur.empty() && std::none_of(out.begin(), out.end(), [&](const std::string& o) { return lower(o) == lower(cur); })) out.push_back(cur);
    cur.clear();
  }
  return out;
}

json Node::saveRule(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  json r = { {"id", str(q, "id")}, {"enabled", flag(q, "enabled", true)}, {"source", str(q, "source", "any")}, {"contains", utf8Cut(str(q, "contains"), 100)},
             {"action", str(q, "action")}, {"target", trim(str(q, "target"))}, {"format", str(q, "format") == "text" ? "text" : "json"} };
  std::string action = r["action"], target = r["target"], source = r["source"];
  if (source != "any" && source != "contacts" && source != "channels" && !contact(source) && channelIndex(source) < 0) throw UserError("Unbekannte Quelle");
  if (action == "webhook") {
    if ((target.rfind("http://", 0) != 0 && target.rfind("https://", 0) != 0) || target.size() > 1000 || target.find_first_of(" \r\n\t") != std::string::npos) throw UserError("Bitte eine Adresse mit http:// oder https:// angeben");
  } else if (action == "mail") {
    auto list = splitAddresses(target);
    if (list.empty()) throw UserError("Bitte mindestens eine Mailadresse angeben");
    if (list.size() > 20) throw UserError("Höchstens 20 Mailadressen pro Weiterleitung");
    std::string joined;
    for (auto& a : list) {
      if (!isMailAddress(a)) throw UserError("Ungültige Mailadresse: " + utf8Cut(a, 100));
      joined += (joined.empty() ? "" : ", ") + a;
    }
    r["target"] = joined;
  } else if (action == "mesh") {
    if (!contact(target) && channelIndex(target) < 0) throw UserError("Bitte ein Ziel auswählen");
    if (target == source) throw UserError("Quelle und Ziel sind gleich");
  } else throw UserError("Unbekannte Aktion");
  bool found = false;
  for (auto& x : _cfg["rules"]) if (!r["id"].get<std::string>().empty() && x["id"] == r["id"]) { x = r; found = true; }
  if (!found) {
    if (_cfg["rules"].size() >= 1000) throw UserError("Höchstens 1000 Weiterleitungen");
    uint8_t b[6];
    osRandom(b, 6);
    r["id"] = toHex(b, 6);
    _cfg["rules"].push_back(r);
  }
  save();
  _meta_rev = ++_rev;
  return r;
}

void Node::removeRule(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  auto& a = _cfg["rules"];
  for (size_t i = 0; i < a.size(); i++) if (a[i]["id"] == str(q, "id")) { a.erase(i); break; }
  save();
  _meta_rev = ++_rev;
}

void Node::markRead(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  json items = q.value("items", json::object());
  auto& r = _cfg["read"];
  if (!r.is_object()) r = json::object();
  bool changed = false;
  for (auto& e : items.items()) {
    if (!e.value().is_number_unsigned() || (!contact(e.key()) && channelIndex(e.key()) < 0)) continue;
    if (r.value(e.key(), (uint64_t) 0) >= e.value().get<uint64_t>()) continue;
    r[e.key()] = e.value();
    changed = true;
  }
  if (changed) save();
}

// ---- Mail ----

// Up to version 1.2 there was one recipient and a list of channels; both are ordinary forwarding rules now.
void Node::migrateMail() {
  if (!_mail.contains("to") && !_mail.contains("channels")) return;
  std::string to = str(_mail, "to"), rule;
  auto channels = _mail.value("channels", json::array());
  if (isMailAddress(to)) {
    bool active = !channels.empty();
    if (!active && !_cfg["channels"].empty()) {       // keep the address, switched off
      std::vector<uint8_t> s;
      if (fromHex(str(_cfg["channels"][0], "secret"), s) && s.size() == 32) channels.push_back(channelConv(s.data()));
    }
    for (auto& c : channels) {
      bool known = false;
      for (auto& r : _cfg["rules"]) if (r["action"] == "mail" && r["target"] == to && r["source"] == c) known = true;
      if (known) continue;
      uint8_t b[6];
      osRandom(b, 6);
      _cfg["rules"].push_back({ {"id", toHex(b, 6)}, {"enabled", active}, {"source", c}, {"contains", ""}, {"action", "mail"}, {"target", to}, {"format", "json"} });
    }
    save();
  }
  auto queue = json::array();
  for (auto& id : _mail["queue"]) if (id.is_number_unsigned() && isMailAddress(to)) {
    queue.push_back({ {"id", id}, {"to", to}, {"rule", ""} });
    if (auto m = find(id)) for (auto& f : m->fwd) if (f["kind"] == "mail" && f["state"] == "wait") f["target"] = to;
  }
  _mail["queue"] = queue;
  _mail.erase("to");
  _mail.erase("channels");
  writeJson(_dir / "mail.json", _mail);
}

bool Node::mailReady() {
  return !str(_mail, "host").empty() && !str(_mail, "user").empty() && !str(_mail, "password").empty() && isMailAddress(str(_mail, "from"));
}

MailAccount Node::mailAccount(const std::string& to) {
  MailAccount a;
  a.host = str(_mail, "host"); a.port = _mail.value("port", 465); a.user = str(_mail, "user");
  a.from = str(_mail, "from"); a.to = to; a.password = unprotectSecret(str(_mail, "password"));
  return a;
}

void Node::saveMailState() {
  auto queue = json::array();
  for (auto& e : _mail_queue) queue.push_back({ {"id", e.id}, {"to", e.to}, {"rule", e.rule} });
  _mail["queue"] = queue;
  writeJson(_dir / "mail.json", _mail);
#ifndef _WIN32
  fs::permissions(_dir / "mail.json", fs::perms::owner_read | fs::perms::owner_write);
#endif
}

json Node::mailStatus() {
  return { {"host", str(_mail, "host")}, {"port", _mail.value("port", 465)}, {"user", str(_mail, "user")}, {"from", str(_mail, "from")},
           {"has_password", !str(_mail, "password").empty()}, {"ready", mailReady()}, {"queued", _mail_queue.size()},
           {"paused", _mail_paused}, {"sent", _mail_sent}, {"last", _mail_last}, {"error", _mail_error}, {"testing", _mail_testing}, {"test", _mail_test} };
}

static std::string localTime(uint32_t t) {
  time_t x = t;
  char b[64];
  tm* l = localtime(&x);
  return l && strftime(b, sizeof(b), "%d.%m.%Y, %H:%M:%S", l) ? b : "unbekannt";
}

// Packets carry only the first byte(s) of a repeater's key, so the name is a lookup among known repeaters and rooms.
std::string Node::repeaterName(const std::string& hash) {
  json aliases = _cfg.value("aliases", json::object());
  std::vector<std::string> names;
  _mesh->forEachContact([&](const ContactInfo& c) {
    std::string key = toHex(c.id.pub_key, 32);
    if ((c.type != ADV_TYPE_REPEATER && c.type != ADV_TYPE_ROOM) || key.rfind(hash, 0) != 0) return;
    std::string alias = str(aliases, key.c_str());
    names.push_back(alias.empty() ? c.name : alias + " (" + c.name + ")");
  });
  if (names.empty()) return "Unbekannter Repeater, Kennung " + hash;
  if (names.size() == 1) return names[0];
  std::string s = "Nicht eindeutig, Kennung " + hash + ": ";
  for (size_t i = 0; i < names.size() && i < 4; i++) s += (i ? " oder " : "") + names[i];
  return names.size() > 4 ? s + " oder weitere" : s;
}

Mail Node::composeMail(const Message& m) {
  bool direct = m.conv.rfind("c:", 0) == 0;
  std::string channel = direct ? "Direktnachricht" : convName(m.conv), sender = m.sender.empty() ? "Unbekannt" : m.sender;
  Mail out;
  out.time = m.time;
  out.id = "meshcore." + std::to_string(m.id) + "." + std::to_string(m.time) + "." + _pubkey.substr(0, 12);
  out.subject = "[MeshCore] " + channel + ": " + sender;
  std::string& b = out.body;
  b = m.text + "\r\n\r\n----------------------------------------\r\n";
  b += direct ? "Art:          Direktnachricht\r\n" : "Kanal:        " + channel + "\r\n";
  b += "Absender:     " + sender + "\r\n";
  std::string key;
  int hits = 0;
  _mesh->forEachContact([&](const ContactInfo& c) { if (m.sender == c.name) { hits++; key = toHex(c.id.pub_key, 32); } });
  if (direct) b += "Schlüssel:    " + m.conv.substr(2) + "\r\n";
  else if (hits == 1) b += "Kontakt:      gleichnamiger Kontakt mit Schlüssel " + key + "\r\n";
  b += "Gesendet:     " + localTime(m.sender_time) + " (Uhr des Absenders)\r\n";
  b += "Empfangen:    " + localTime(m.time) + "\r\n";
  b += "Verbindung:   " + m.link + (m.hops > 0 ? ", über " + std::to_string(m.hops) + " Repeater" : m.hops == 0 ? ", direkt" : "") + "\r\n";
  if (m.has_signal) {
    char s[64];
    snprintf(s, sizeof(s), "SNR %.1f dB, RSSI %.0f dBm", m.snr, m.rssi);
    b += std::string("Signal:       ") + s + "\r\n";
  }
  auto stations = [&](const std::vector<std::string>& path) {
    int n = 1;
    b += "  " + std::to_string(n++) + ". " + sender + " (Absender)\r\n";
    for (auto& hash : path) b += "  " + std::to_string(n++) + ". " + repeaterName(hash) + "\r\n";
    b += "  " + std::to_string(n) + ". " + _cfg["name"].get<std::string>() + " (dieser Knoten)\r\n";
  };
  b += "\r\nStationen:\r\n";
  if (m.hops >= 0) {
    stations(m.path);
  } else {      // a packet on a fixed route uses up its path on the way
    b += "  Nicht erkennbar, die Nachricht kam auf einem festgelegten Weg.\r\n";
    auto h = direct ? _heard.find(m.conv.substr(2)) : _heard.end();
    if (h != _heard.end()) {
      b += "  Zuletzt bekannter Weg dieses Kontakts (" + localTime(h->second.time) + "):\r\n";
      stations(h->second.how.path);
    }
  }
  if (!direct) b += "\r\nDer Absendername in Kanälen ist frei wählbar und nicht geprüft.";
  b += "\r\nWeitergeleitet von MeshCore Hub \"" + _cfg["name"].get<std::string>() + "\".\r\n";
  return out;
}

void Node::queueMail(uint64_t id, const std::string& rule, const std::string& addresses) {
  bool ready = mailReady();
  if (!ready) ruleResult(rule, "Mailpostfach ist noch nicht eingerichtet");
  for (auto& to : splitAddresses(addresses)) {
    auto m = find(id);
    if (!m) return;
    bool known = false;       // another rule already sends this message to the same address
    for (auto& f : m->fwd) if (f["kind"] == "mail" && f["target"] == to) known = true;
    if (known) continue;
    if (!ready) { setForward(id, "mail", to, "error"); continue; }
    if (_mail_queue.size() >= 2000) {
      auto old = _mail_queue.front();
      _mail_queue.pop_front();
      _mail_error = "Warteschlange voll, älteste Mail verworfen";
      setForward(old.id, "mail", old.to, "error");
    }
    _mail_queue.push_back({ id, to, rule, 0, millis() });
    setForward(id, "mail", to, "wait");
  }
  if (ready) saveMailState();
  _meta_rev = ++_rev;
}

void Node::pumpMail() {
  unsigned long now = millis();
  if (_mail_busy || _mail_paused || _mail_queue.empty() || (long) (now - _mail_next) < 0 || !mailReady()) return;
  auto it = std::find_if(_mail_queue.begin(), _mail_queue.end(), [&](const QueuedMail& e) { return e.tries == 0 || (long) (now - e.next) >= 0; });
  if (it == _mail_queue.end()) return;
  uint64_t id = it->id;
  std::string to = it->to, rule = it->rule;
  auto same = [id, to](const QueuedMail& e) { return e.id == id && e.to == to; };
  auto m = find(id);
  bool wanted = false;        // the rule may have been switched off or changed since
  if (m) for (auto& r : _cfg["rules"]) {
    if (str(r, "action") != "mail" || !ruleMatches(r, *m)) continue;
    auto list = splitAddresses(str(r, "target"));
    if (std::find(list.begin(), list.end(), to) != list.end()) wanted = true;
  }
  if (!wanted) {
    _mail_queue.erase(it);
    saveMailState();
    setForward(id, "mail", to, "");
    _meta_rev = ++_rev;
    return;
  }
  _mail_busy = true;
  _mailer.send(mailAccount(to), composeMail(*m), [this, id, to, rule, same](MailResult r, const std::string& error) {
    std::lock_guard<std::recursive_mutex> l(_m);
    _mail_busy = false;
    auto e = std::find_if(_mail_queue.begin(), _mail_queue.end(), same);
    bool single = r == MailResult::Deferred || r == MailResult::Rejected;      // concerns this address only
    _mail_error = single ? "" : error;
    if (r == MailResult::Ok) { _mail_sent++; _mail_last = (uint32_t) time(nullptr); }
    if (r == MailResult::Setup) _mail_paused = true;      // repeated failed logins could lock the mailbox
    if (r == MailResult::Temporary) {
      _mail_next = millis() + std::min(30ul, 1ul << std::min(_mail_tries, 5)) * 60000ul;
      _mail_tries++;
    } else {
      _mail_tries = 0;
    }
    if (r == MailResult::Ok || single) ruleResult(rule, error.empty() ? "" : to + ": " + error);
    bool retry = r == MailResult::Deferred && e != _mail_queue.end() && ++e->tries < 50;      // about a day
    if (retry) e->next = millis() + std::min(30ul, 1ul << std::min(e->tries, 5)) * 60000ul;
    if (r == MailResult::Ok || (single && !retry)) {
      setForward(id, "mail", to, r == MailResult::Ok ? "ok" : "error");
      if (e != _mail_queue.end()) _mail_queue.erase(e);
      try { saveMailState(); } catch (const std::exception& x) { _mail_error = x.what(); }
    }
    _meta_rev = ++_rev;
  });
}

void Node::saveMail(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  std::string host = trim(str(q, "host")), user = trim(str(q, "user")), from = trim(str(q, "from")), pw = str(q, "password");
  if (host.empty() || host.size() > 200 || host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) throw UserError("Bitte einen gültigen Postausgangsserver angeben");
  int port = (int) num(q, "port", 465, 1, 65535, "Der SMTP-Port");
  if (user.empty() || user.size() > 200 || user.find('\0') != std::string::npos) throw UserError("Bitte den Benutzernamen angeben");
  if (!isMailAddress(from)) throw UserError("Die Absenderadresse ist ungültig");
  if (pw.size() > 200 || pw.find('\0') != std::string::npos) throw UserError("Das Passwort ist ungültig");
  // A stored password is only ever sent to the server and account it was entered for.
  bool same = host == str(_mail, "host") && port == _mail.value("port", 465) && user == str(_mail, "user") && !str(_mail, "password").empty();
  if (pw.empty() && !same) throw UserError("Bitte das Passwort eingeben");
  if (!pw.empty()) _mail["password"] = protectSecret(pw);
  _mail["host"] = host; _mail["port"] = port; _mail["user"] = user; _mail["from"] = from;
  _mail_paused = false;
  _mail_tries = 0;
  _mail_next = millis();
  _mail_error.clear();
  _mail_test.clear();
  saveMailState();
  _meta_rev = ++_rev;
}

void Node::testMail(const json& q) {
  std::lock_guard<std::recursive_mutex> l(_m);
  if (!mailReady()) throw UserError("Bitte zuerst das Postfach vollständig eintragen und speichern");
  std::string to = trim(str(q, "to"));
  if (!isMailAddress(to)) throw UserError("Bitte eine gültige Mailadresse für den Test angeben");
  if (_mail_testing) throw UserError("Der Test läuft schon");
  _mail_testing = true;
  _mail_test.clear();
  _meta_rev = ++_rev;
  uint8_t r[8];
  osRandom(r, 8);
  Mail m;
  m.time = (uint32_t) time(nullptr);
  m.id = "meshcore.test." + toHex(r, 8);
  m.subject = "[MeshCore] Testnachricht";
  m.body = "Der Mailversand von MeshCore Hub \"" + _cfg["name"].get<std::string>() + "\" funktioniert.\r\n";
  _mailer.send(mailAccount(to), m, [this, to](MailResult res, const std::string& error) {
    std::lock_guard<std::recursive_mutex> l(_m);
    _mail_testing = false;
    _mail_test = res == MailResult::Ok ? "Testmail verschickt an " + to : error;
    if (res == MailResult::Ok) { _mail_paused = false; _mail_error.clear(); _mail_next = millis(); }
    _meta_rev = ++_rev;
  });
}
