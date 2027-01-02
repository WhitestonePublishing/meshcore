#pragma once
// Everything the page "Repeater" shows: how well each repeater is heard, and what it tells about its configuration.
// Not thread-safe, Node calls it while holding its lock.
#include <deque>
#include <functional>
#include <map>
#include "HostMesh.h"
#include "Util.h"

class Repeaters {
public:
  /** Last known route of a contact to us, nullptr if it was never heard. */
  std::function<const Heard*(const std::string& key, uint32_t& time)> heard;
  std::function<void()> on_contact_changed;     // a route was learned or a contact was added

  Repeaters(HostMesh& mesh, HostRadio& radio) : _mesh(mesh), _radio(radio) {}
  void load(const json& j);
  json save();
  bool dirty = false;

  void loop();
  json list();
  void query(const std::vector<std::string>& keys, const std::string& password);
  void discover();
  void stop();
  void forget(const std::string& key) { _all.erase(key); dirty = true; }

  // Reports from the mesh
  void onHeard(const std::string& key, const Heard& h);
  void onRoute(const uint8_t* path, uint8_t path_len);
  void onResponse(const std::string& key, const uint8_t* data, size_t len);
  void onCommandReply(const std::string& key, const std::string& text);
  void onTrace(uint32_t tag, const std::vector<float>& snrs);
  void onControl(const uint8_t* data, size_t len);

private:
  struct Entry {
    uint32_t seen = 0;          // last sign of life
    json rx, tx, trace;         // {snr, rssi, time, link}: received by us; {snr, time}: how it receives us; {path, snr, time}
    json config = json::object();
    uint32_t config_time = 0;   // last answer to a query
    uint32_t asked = 0;
    std::string state, step, error;   // state: "" | wait | run | ok | error
  };
  enum Kind { OWNER, BASIC, REGIONS, TRACE, LOGIN, VERSION, STATUS, COMMAND };
  struct Step { Kind kind; std::string name; };
  struct Route { uint8_t len; std::vector<uint8_t> path; };
  struct Job {
    std::string key, password;
    std::deque<Step> steps;
    std::vector<Route> routes;
    int attempt = 0, silent = 0, number = 0;
    size_t route = 0;
    uint32_t tag = 0;
    bool waiting = false, answered = false;
    std::vector<std::string> trace_path;
    unsigned long deadline = 0, next = 0;
  };

  ContactInfo* contact(const std::string& key);
  static Route reversed(const std::vector<std::string>& hashes);
  bool begin(Job& j);
  bool send(Job& j);
  void done(bool answered);
  void finish();
  void signal(Entry& e);

  HostMesh& _mesh;
  HostRadio& _radio;
  std::map<std::string, Entry> _all;     // by public key
  std::deque<Job> _jobs;                 // the first one is running
  uint32_t _discover_tag = 0, _discover_time = 0;
  unsigned long _discover_until = 0;
  int _discover_found = 0;
  int _number = 0;
};
