#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct MailAccount {
  std::string host, user, password, from, to;
  int port = 465;                 // implicit TLS (SMTPS)
};
struct Mail { std::string subject, body, id; uint32_t time = 0; };

enum class MailResult {
  Ok,
  Temporary,      // network or server busy: try again later
  Deferred,       // this recipient or message was refused for now, others may still go out
  Setup,          // login, address or certificate problem: pointless until the settings change
  Rejected        // the server refused this one message or its recipient
};

/** Delivers mails one after another over SMTP with TLS on its own thread. */
class Mailer {
public:
  using Done = std::function<void(MailResult, const std::string& error)>;     // called on the worker thread
  Mailer() : _thread([this] { run(); }) {}
  ~Mailer();
  void send(const MailAccount& account, const Mail& mail, Done done);
private:
  struct Job { MailAccount account; Mail mail; Done done; };
  void run();
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<Job> _jobs;
  bool _stop = false;
  std::thread _thread;
};

/** Protects a secret for storage: DPAPI (bound to the Windows user) or, elsewhere, plain hex in a private file. */
std::string protectSecret(const std::string& secret);
std::string unprotectSecret(const std::string& stored);     // "" if it cannot be decrypted
bool isMailAddress(const std::string& s);
