#include "Repeaters.h"
#include <algorithm>

// Requests every repeater with a current firmware answers without a password, see examples/simple_repeater/MyMesh.cpp
static const uint8_t ANON_REGIONS = 1, ANON_OWNER = 2, ANON_BASIC = 3;
static const uint8_t REQ_STATUS = 1, REQ_OWNER_INFO = 7;
static const uint8_t DISCOVER_REQ = 0x80, DISCOVER_RESP = 0x90;
static const int ROLE_MASK = 3, ROLE_READ_ONLY = 1;

// Settings only administrators may read. Passwords and keys are deliberately not among them.
static const char* const COMMANDS[] = { "ver", "board", "radio", "tx", "dutycycle", "repeat", "path.hash.mode", "loop.detect", "flood.max",
                                        "advert.interval", "flood.advert.interval", "rxdelay", "txdelay", "direct.txdelay", "lat", "lon" };

static uint32_t u32(const uint8_t* d) { uint32_t v; memcpy(&v, d, 4); return v; }
static uint16_t u16(const uint8_t* d) { uint16_t v; memcpy(&v, d, 2); return v; }
static std::string text(const uint8_t* d, size_t n) { return std::string((const char*) d, strnlen((const char*) d, n)); }
static std::string unnamed(const std::string& key) { return "Repeater " + key.substr(0, 8); }

void Repeaters::load(const json& j) {
  if (!j.is_object()) return;
  for (auto& x : j.items()) {
    auto& v = x.value();
    if (!v.is_object()) continue;
    Entry e;
    e.seen = v.value("seen", 0u);
    for (auto p : { std::make_pair("rx", &e.rx), std::make_pair("tx", &e.tx), std::make_pair("trace", &e.trace), std::make_pair("config", &e.config) })
      if (v.contains(p.first) && v[p.first].is_object()) *p.second = v[p.first];
    e.config_time = v.value("config_time", 0u);
    _all[x.key()] = e;
  }
}

json Repeaters::save() {
  json j = json::object();
  for (auto& x : _all) {
    auto& e = x.second;
    json v = { {"seen", e.seen}, {"config", e.config}, {"config_time", e.config_time} };
    if (e.rx.is_object()) v["rx"] = e.rx;
    if (e.tx.is_object()) v["tx"] = e.tx;
    if (e.trace.is_object()) v["trace"] = e.trace;
    j[x.first] = v;
  }
  dirty = false;
  return j;
}

json Repeaters::list() {
  auto a = json::array();
  _mesh.forEachContact([&](const ContactInfo& c) {
    if (c.type != ADV_TYPE_REPEATER) return;
    std::string key = toHex(c.id.pub_key, 32);
    auto& e = _all[key];
    uint32_t t = 0;
    if (heard(key, t)) e.seen = std::max(e.seen, t);
    json j = { {"conv", "c:" + key}, {"seen", e.seen}, {"config", e.config}, {"config_time", e.config_time}, {"state", e.state}, {"step", e.step}, {"error", e.error} };
    if (e.rx.is_object()) j["rx"] = e.rx;
    if (e.tx.is_object()) j["tx"] = e.tx;
    if (e.trace.is_object()) j["trace"] = e.trace;
    a.push_back(j);
  });
  bool searching = _discover_tag && (long) (millis() - _discover_until) < 0;
  return { {"repeaters", a}, {"queue", _jobs.size()}, {"search", { {"running", searching}, {"time", _discover_time}, {"found", _discover_found} }} };
}

ContactInfo* Repeaters::contact(const std::string& key) {
  std::vector<uint8_t> k;
  return fromHex(key, k) && k.size() == PUB_KEY_SIZE ? _mesh.lookupContactByPubKey(k.data(), PUB_KEY_SIZE) : nullptr;
}

// ---- What the normal traffic tells ----

void Repeaters::signal(Entry& e) {
  auto& r = _radio.last();
  e.seen = _mesh.clock().getCurrentTime();
  e.rx = { {"time", e.seen}, {"link", r.link} };
  if (r.has_signal) { e.rx["snr"] = r.snr; e.rx["rssi"] = r.rssi; }
  dirty = true;
}

void Repeaters::onHeard(const std::string& key, const Heard& h) {
  auto c = contact(key);
  if (c && c->type == ADV_TYPE_REPEATER && h.path.empty()) signal(_all[key]);
}

// Each repeater a packet passed is alive, and the last one is the one we received.
void Repeaters::onRoute(const uint8_t* path, uint8_t path_len) {
  if (!mesh::Packet::isValidPathLen(path_len)) return;
  int size = (path_len >> 6) + 1, n = path_len & 63;
  for (int i = 0; i < n; i++) {
    const uint8_t* hash = path + i * size;
    std::string key;
    int hits = 0;
    _mesh.forEachContact([&](const ContactInfo& c) {
      if ((c.type == ADV_TYPE_REPEATER || c.type == ADV_TYPE_ROOM) && memcmp(c.id.pub_key, hash, size) == 0 && ++hits == 1 && c.type == ADV_TYPE_REPEATER) key = toHex(c.id.pub_key, 32);
    });
    if (hits != 1 || key.empty()) continue;
    if (i == n - 1) signal(_all[key]);
    else { _all[key].seen = _mesh.clock().getCurrentTime(); dirty = true; }
  }
}

// ---- Search for direct neighbours ----

void Repeaters::discover() {
  do osRandom((uint8_t*) &_discover_tag, 4); while (!_discover_tag);
  uint8_t d[10] = { DISCOVER_REQ, 1 << ADV_TYPE_REPEATER };
  memcpy(d + 2, &_discover_tag, 4);
  if (!_mesh.sendNearby(d, sizeof(d))) throw UserError("Senden fehlgeschlagen, bitte erneut versuchen");
  _discover_until = millis() + 30000;
  _discover_time = _mesh.clock().getCurrentTime();
  _discover_found = 0;
}

void Repeaters::onControl(const uint8_t* d, size_t len) {
  if (len < 6 + PUB_KEY_SIZE || d[0] != (DISCOVER_RESP | ADV_TYPE_REPEATER)) return;
  if (!_discover_tag || u32(d + 2) != _discover_tag || (long) (millis() - _discover_until) >= 0) return;
  std::string key = toHex(d + 6, PUB_KEY_SIZE);
  auto c = contact(key);
  if (!c) {
    ContactInfo ci{};
    ci.id = mesh::Identity(d + 6);
    StrHelper::strncpy(ci.name, unnamed(key).c_str(), sizeof(ci.name));     // the real name follows with the next query or advert
    ci.type = ADV_TYPE_REPEATER;
    ci.out_path_len = 0;
    ci.lastmod = _mesh.clock().getCurrentTime();
    if (!_mesh.addContact(ci)) return;
  } else if (c->type != ADV_TYPE_REPEATER) {
    return;
  } else {
    c->out_path_len = 0;          // it just proved to be in direct reach
  }
  on_contact_changed();
  auto& e = _all[key];
  signal(e);
  if (_radio.last().has_signal) e.tx = { {"snr", (int8_t) d[1] / 4.0f}, {"time", e.seen} };
  _discover_found++;
}

// ---- Query ----

void Repeaters::query(const std::vector<std::string>& keys, const std::string& password) {
  for (auto& key : keys) {
    auto c = contact(key);
    if (!c || c->type != ADV_TYPE_REPEATER) throw UserError("Unbekannter Repeater");
  }
  for (auto& key : keys) {
    if (std::any_of(_jobs.begin(), _jobs.end(), [&](const Job& j) { return j.key == key; })) continue;
    Job j;
    j.key = key;
    j.password = password;
    _jobs.push_back(j);
    auto& e = _all[key];
    e.state = "wait"; e.step.clear(); e.error.clear();
  }
}

void Repeaters::stop() {
  for (auto& j : _jobs) { auto& e = _all[j.key]; e.state = e.step = e.error = ""; }
  _jobs.clear();
}

Repeaters::Route Repeaters::reversed(const std::vector<std::string>& hashes) {
  Route r{ 0, {} };
  for (auto it = hashes.rbegin(); it != hashes.rend(); ++it) {
    std::vector<uint8_t> h;
    if (!fromHex(*it, h) || h.empty() || h.size() > 3) return { OUT_PATH_UNKNOWN, {} };
    r.path.insert(r.path.end(), h.begin(), h.end());
    r.len = (uint8_t) (((h.size() - 1) << 6) | ((r.len & 63) + 1));
  }
  return r;
}

bool Repeaters::begin(Job& j) {
  auto c = contact(j.key);
  if (!c) return false;
  auto add = [&](const Route& r) {
    if (!mesh::Packet::isValidPathLen(r.len) || r.len == OUT_PATH_UNKNOWN) return;
    for (auto& x : j.routes) if (x.len == r.len && x.path == r.path) return;
    j.routes.push_back(r);
  };
  if (c->out_path_len != OUT_PATH_UNKNOWN) add({ c->out_path_len, std::vector<uint8_t>(c->out_path, c->out_path + (c->out_path_len & 63) * ((c->out_path_len >> 6) + 1)) });
  uint32_t t;
  if (auto h = heard(j.key, t)) add(reversed(h->path));      // the way its announcement came, backwards
  // With a password the login comes first, so that a wrong one shows at once. Without any route it also has to find the way.
  bool login_first = !j.password.empty() || j.routes.empty();
  if (login_first) j.steps.push_back({ LOGIN, "" });
  for (auto k : { OWNER, BASIC, REGIONS, TRACE }) j.steps.push_back({ k, "" });
  if (!login_first) j.steps.push_back({ LOGIN, "" });
  auto& e = _all[j.key];
  e.state = "run";
  e.asked = _mesh.clock().getCurrentTime();
  return true;
}

bool Repeaters::send(Job& j) {
  auto p = contact(j.key);
  if (!p) return false;
  ContactInfo c = *p;
  j.route = j.routes.empty() ? 0 : j.attempt % j.routes.size();
  c.out_path_len = OUT_PATH_UNKNOWN;
  std::vector<std::string> hashes;
  if (!j.routes.empty()) {
    auto& r = j.routes[j.route];
    c.out_path_len = r.len;
    std::copy(r.path.begin(), r.path.end(), c.out_path);
    hashes = HostMesh::pathHashes(r.path.data(), r.len);
  }
  auto& s = j.steps.front();
  uint32_t timeout = 0;
  int rc = MSG_SEND_FAILED;
  switch (s.kind) {
    case OWNER: case BASIC: case REGIONS: {
      if (j.routes.empty()) return false;
      Route back = reversed(hashes);
      std::vector<uint8_t> d = { s.kind == OWNER ? ANON_OWNER : s.kind == BASIC ? ANON_BASIC : ANON_REGIONS, back.len };
      d.insert(d.end(), back.path.begin(), back.path.end());
      rc = _mesh.sendAnonReq(c, d.data(), (uint8_t) d.size(), j.tag, timeout);
      break;
    }
    case TRACE: {       // there and back again: every station on the way notes how well it received the one before
      if (j.routes.empty()) return false;
      std::vector<std::string> way = hashes;
      way.push_back(j.key);
      way.insert(way.end(), hashes.rbegin(), hashes.rend());
      int size = hashes.empty() || hashes[0].size() == 2 ? 1 : 2;      // traces know entries of 1 or 2 bytes
      if (hashes.empty()) size = 2;
      if (way.size() * size > MAX_PATH_SIZE) return false;
      std::vector<uint8_t> d;
      for (auto& h : way) { std::vector<uint8_t> b; fromHex(h.substr(0, size * 2), b); d.insert(d.end(), b.begin(), b.end()); }
      osRandom((uint8_t*) &j.tag, 4);
      j.trace_path = way;
      if (!_mesh.sendTraceAlong(j.tag, size, d)) return false;
      timeout = _mesh.calcDirectTimeoutMillisFor(_radio.getEstAirtimeFor(20 + (int) d.size()), (uint8_t) way.size());
      rc = MSG_SEND_SENT_DIRECT;
      break;
    }
    case LOGIN: rc = _mesh.sendLogin(c, j.password.c_str(), timeout); break;
    case VERSION: rc = _mesh.sendRequest(c, REQ_OWNER_INFO, j.tag, timeout); break;
    case STATUS: rc = _mesh.sendRequest(c, REQ_STATUS, j.tag, timeout); break;
    case COMMAND: {
      j.number = (_number = _number % 99 + 1);
      char id[8];
      snprintf(id, sizeof(id), "%02d|", j.number);
      std::string t = s.name == "ver" || s.name == "board" ? s.name : "get " + s.name;
      // A new time stamp for every attempt: the repeater answers a repeated one with silence.
      rc = _mesh.sendCommandData(c, _mesh.clock().getCurrentTimeUnique(), 0, TXT_TYPE_CLI_DATA, (id + t).c_str(), timeout);
      break;
    }
  }
  if (rc == MSG_SEND_FAILED) return false;
  j.waiting = true;
  j.deadline = millis() + timeout + 3000;     // repeaters take a moment before they answer
  return true;
}

void Repeaters::loop() {
  if (_jobs.empty()) return;
  unsigned long now = millis();
  auto& j = _jobs.front();
  if (!contact(j.key)) { finish(); return; }
  if (j.waiting) { if ((long) (now - j.deadline) >= 0) done(false); return; }
  if (j.next && (long) (now - j.next) < 0) return;
  auto& e = _all[j.key];
  if (e.state == "wait" && !begin(j)) { finish(); return; }
  if (j.steps.empty()) { finish(); return; }
  static const char* const NAMES[] = { "Name", "Zustand", "Regionen", "Empfang", "Anmeldung", "Firmware", "Messwerte", "Einstellungen" };
  e.step = NAMES[j.steps.front().kind];
  if (!_radio.anyUp()) { e.error = "Keine Verbindung aktiv"; _jobs.pop_front(); e.state = "error"; return; }
  if (_radio.lora && _mesh.getRemainingTxBudget() < 5000) { e.step = "Wartet auf freie Sendezeit"; j.next = now + 5000; return; }
  if (!send(j)) { j.steps.pop_front(); j.attempt = 0; }
}

// The current step got its answer, or its time is up.
void Repeaters::done(bool answered) {
  auto& j = _jobs.front();
  auto& e = _all[j.key];
  auto kind = j.steps.front().kind;
  j.waiting = false;
  j.next = millis() + 400;
  if (answered) {
    j.answered = true;
    j.silent = 0;
    e.seen = e.config_time = _mesh.clock().getCurrentTime();
    dirty = true;
    auto c = contact(j.key);
    if (c && !j.routes.empty()) {       // this route works: keep to it
      Route r = j.routes[j.route];
      j.routes = { r };
      size_t n = (c->out_path_len & 63) * ((c->out_path_len >> 6) + 1);
      if (c->out_path_len != r.len || memcmp(c->out_path, r.path.data(), n) != 0) {
        c->out_path_len = r.len;
        std::copy(r.path.begin(), r.path.end(), c->out_path);
        on_contact_changed();
      }
    } else if (c && c->out_path_len != OUT_PATH_UNKNOWN) {     // the answer to a flooded login brought the route
      j.routes.push_back({ c->out_path_len, std::vector<uint8_t>(c->out_path, c->out_path + (c->out_path_len & 63) * ((c->out_path_len >> 6) + 1)) });
    }
  } else {
    j.silent++;
    int tries = j.answered || kind == OWNER || kind == LOGIN ? std::max<int>(2, (int) j.routes.size()) : 1;
    if (++j.attempt < tries) return;
    if (kind == LOGIN && !j.password.empty()) {
      e.state = "error";
      e.error = "Keine Antwort auf die Anmeldung. Das Passwort ist falsch oder der Repeater nicht erreichbar.";
      _jobs.pop_front();
      return;
    }
    if (kind == OWNER)        // an older firmware does not know these requests
      j.steps.erase(std::remove_if(j.steps.begin(), j.steps.end(), [](const Step& s) { return s.kind == BASIC || s.kind == REGIONS; }), j.steps.end());
    if (kind == LOGIN && j.answered) { e.config["role"] = "none"; dirty = true; }
    if (kind == COMMAND && j.silent >= 6) { finish(); return; }
  }
  j.attempt = 0;
  j.steps.pop_front();
}

void Repeaters::finish() {
  auto j = _jobs.front();
  _jobs.pop_front();
  auto it = _all.find(j.key);
  if (it == _all.end()) return;
  auto& e = it->second;
  e.step.clear();
  e.state = j.answered ? "ok" : "error";
  e.error = j.answered ? (j.silent >= 6 ? "Die Verbindung brach ab, die Angaben sind unvollständig." : "") : j.routes.empty() ? "Keine Antwort. Der Weg zu diesem Repeater ist noch nicht bekannt." : "Keine Antwort";
}

void Repeaters::onResponse(const std::string& key, const uint8_t* d, size_t len) {
  if (_jobs.empty() || _jobs.front().key != key || !_jobs.front().waiting || len < 5) return;
  auto& j = _jobs.front();
  auto& e = _all[key];
  auto kind = j.steps.front().kind;
  uint32_t now = _mesh.clock().getCurrentTime();
  if (kind == LOGIN) {
    bool old = len >= 6 && memcmp(d + 4, "OK", 2) == 0;
    if (!old && (len < 8 || d[4] != 0)) return;
    bool admin = !old && (d[6] == 1);
    e.config["role"] = admin ? "admin" : !old && (d[7] & ROLE_MASK) == ROLE_READ_ONLY ? "read" : "guest";
    if (!old && len >= 13 && d[12] >= 2 && !admin) j.steps.push_back({ VERSION, "" });
    j.steps.push_back({ STATUS, "" });
    if (admin) for (auto c : COMMANDS) j.steps.push_back({ COMMAND, c });
    return done(true);
  }
  if (kind == COMMAND || kind == TRACE || u32(d) != j.tag) return;
  if (kind == OWNER || kind == BASIC || kind == REGIONS) {
    if (len < 8) return;
    e.config["clock"] = (int64_t) u32(d + 4) - (int64_t) now;
    if (kind == BASIC) {
      if (len < 9) return;
      e.config["forwards"] = (d[8] & 0x80) == 0;
      e.config["bridge"] = (d[8] & 3) == 3 ? "ESP-NOW" : (d[8] & 1) ? "RS232" : "";
    } else if (kind == REGIONS) {
      e.config["regions"] = text(d + 8, len - 8);
    } else {
      std::string t = text(d + 8, len - 8);
      auto n = t.find('\n');
      std::string name = t.substr(0, n);
      e.config["owner"] = n == std::string::npos ? "" : t.substr(n + 1);
      auto c = contact(key);
      if (c && !name.empty() && unnamed(key) == c->name) { StrHelper::strncpy(c->name, name.c_str(), sizeof(c->name)); on_contact_changed(); }
    }
  } else if (kind == VERSION) {
    std::string t = text(d + 4, len - 4);
    e.config["version"] = t.substr(0, t.find('\n'));
  } else if (kind == STATUS) {
    if (len < 4 + 24) return;
    d += 4;
    e.config["status"] = { {"battery_mv", u16(d)}, {"noise", (int16_t) u16(d + 4)}, {"received", u32(d + 8)}, {"sent", u32(d + 12)}, {"airtime", u32(d + 16)}, {"uptime", u32(d + 20)},
                           {"queue", u16(d + 2)}, {"last_rssi", (int16_t) u16(d + 6)} };
    if (len >= 4 + 56) e.config["status"].update({ {"sent_flood", u32(d + 24)}, {"sent_direct", u32(d + 28)}, {"received_flood", u32(d + 32)}, {"received_direct", u32(d + 36)},
      {"events", u16(d + 40)}, {"last_snr", (int16_t) u16(d + 42) / 4.0f}, {"double_direct", u16(d + 44)}, {"double_flood", u16(d + 46)}, {"airtime_rx", u32(d + 48)}, {"errors", u32(d + 52)} });
  }
  done(true);
}

void Repeaters::onCommandReply(const std::string& key, const std::string& reply) {
  if (_jobs.empty() || _jobs.front().key != key || !_jobs.front().waiting) return;
  auto& j = _jobs.front();
  auto& s = j.steps.front();
  if (s.kind != COMMAND || reply.size() < 3 || reply[2] != '|' || atoi(reply.c_str()) != j.number) return;
  std::string v = reply.substr(3);
  auto& c = _all[key].config;
  if (s.name == "ver") {
    auto n = v.find(" (Build: ");
    c["version"] = v.substr(0, n);
    if (n != std::string::npos) { v = v.substr(n + 9); c["build"] = v.substr(0, v.rfind(')')); }
  } else if (s.name == "board") {
    c["board"] = v;
  } else if (v.rfind("> ", 0) == 0) {       // anything else means that this firmware does not know the setting
    c["settings"][s.name] = v.substr(2);
    c["settings_time"] = _mesh.clock().getCurrentTime();
  }
  done(true);
}

void Repeaters::onTrace(uint32_t tag, const std::vector<float>& snrs) {
  if (_jobs.empty()) return;
  auto& j = _jobs.front();
  if (!j.waiting || j.steps.front().kind != TRACE || tag != j.tag || snrs.size() != j.trace_path.size()) return;
  auto& e = _all[j.key];
  auto& r = _radio.last();
  uint32_t now = _mesh.clock().getCurrentTime();
  json t = { {"path", j.trace_path}, {"time", now}, {"snr", json::array()} };
  for (auto s : snrs) t["snr"].push_back(s);
  t["snr"].push_back(r.has_signal ? json(r.snr) : json());      // the last leg is the one we received ourselves
  if (!r.has_signal) t["snr"][0] = json();                      // and a network link has no signal in the other direction either
  e.trace = t;
  if (snrs.size() == 1) {
    signal(e);
    if (r.has_signal) e.tx = { {"snr", snrs[0]}, {"time", now} };
  }
  done(true);
}
