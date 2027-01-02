#pragma once
// Application state: settings, channels, contacts, history and forwarding rules.
// All public methods lock; the mesh runs on the thread that calls loop().
#include <atomic>
#include <deque>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include "HostMesh.h"
#include "Mailer.h"
#include "Repeaters.h"
#include "Webhook.h"

class Node {
public:
  Node(const std::filesystem::path& dir, const std::filesystem::path& presets);
  ~Node();
  void loop();

  json updates(uint64_t since);
  json packets(bool all);
  json send(const json& req);
  json advert(const json& req);
  json card();
  void importCard(const json& req);
  json addContact(const json& req);
  std::string tileUrl();
  void saveSettings(const json& req);
  json addChannel(const json& req);
  void removeChannel(const json& req);
  void removeContact(const json& req);
  void resetPath(const json& req);
  void setAlias(const json& req);
  json repeaters();
  void queryRepeaters(const json& req);
  void searchRepeaters();
  void stopRepeaters();
  json saveRule(const json& req);
  void removeRule(const json& req);
  void markRead(const json& req);
  void saveMail(const json& req);
  void testMail(const json& req);

private:
  struct Message { uint64_t id, rev; std::string conv, sender, text, status, link; bool out; uint32_t time, sender_time; int hops; bool has_signal; float snr, rssi; std::vector<std::string> path; json fwd; };
  struct HeardAt { Heard how; uint32_t time; };
  struct Pending { uint64_t id; std::vector<uint8_t> key; std::string text; uint32_t timestamp; int attempt; std::vector<uint32_t> acks; unsigned long deadline; };

  static json toJson(const Message& m);
  void applySettings();
  void applyPosition();
  void save();                                   // config.json
  void saveContacts();
  void saveRepeaters();
  void append(const Message& m);
  Message& addMessage(Message m);
  void touch(Message& m, const std::string& status);
  Message* find(uint64_t id);
  void onText(const IncomingText& in);
  void onAck(uint32_t ack);
  uint64_t sendText(const std::string& conv, const std::string& text);
  bool transmit(Pending& p);
  bool ruleMatches(const json& rule, const Message& m);
  void runRules(const Message& m);
  void migrateMail();
  // Forwarding state shown per message. kind: mail|web|mesh, state: wait|ok|error, "" removes the entry
  void setForward(uint64_t id, const std::string& kind, const std::string& target, const std::string& state);
  void ruleResult(const std::string& id, const std::string& error);
  bool mailReady();
  MailAccount mailAccount(const std::string& to);
  std::string repeaterName(const std::string& hash);
  Mail composeMail(const Message& m);
  void queueMail(uint64_t id, const std::string& rule, const std::string& addresses);
  void pumpMail();
  void saveMailState();                          // mail.json: account and unsent mails
  json mailStatus();
  static std::string channelConv(const uint8_t* secret);
  int channelIndex(const std::string& conv);
  std::string convName(const std::string& conv);
  ContactInfo* contact(const std::string& conv);

  std::recursive_mutex _m;
  std::filesystem::path _dir;
  json _cfg;
  HostRadio _radio;
  std::unique_ptr<HostMesh> _mesh;
  std::unique_ptr<Repeaters> _repeaters;
  unsigned long _repeaters_at = 0;
  std::string _pubkey;
  std::deque<Message> _msgs;
  std::list<Pending> _pending;
  std::deque<PacketLog> _packets;
  std::map<std::string, HeardAt> _heard;         // by public key
  struct RuleState { uint32_t last = 0, ok = 0, minute = 0, count = 0; std::string error; };
  std::map<std::string, RuleState> _rule_state;  // not persisted
  std::ofstream _history;
  uint64_t _next_id = 1, _rev = 1;
  uint64_t _meta_rev = 1;                        // contacts/channels/settings/rules changed
  bool _contacts_dirty = false;
  unsigned long _contacts_at = 0, _next_advert = 0;
  json _mail;
  struct QueuedMail { uint64_t id; std::string to, rule; int tries; unsigned long next; };
  std::deque<QueuedMail> _mail_queue;            // one entry per message and address
  bool _mail_busy = false, _mail_testing = false, _mail_paused = false;
  int _mail_tries = 0;
  unsigned long _mail_next = 0;
  uint32_t _mail_sent = 0, _mail_last = 0;
  std::string _mail_error, _mail_test;           // last delivery problem, result of the last test
  Mailer _mailer;
  Webhook _webhook;                              // last: stops before anything it reports to is gone
};
