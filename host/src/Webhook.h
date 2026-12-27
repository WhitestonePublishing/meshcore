#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

/** Sends HTTP POST requests one after another on its own thread. */
class Webhook {
public:
  using Done = std::function<void(const std::string& error)>;     // empty = delivered; called on the worker thread
  Webhook() : _thread([this] { run(); }) {}
  ~Webhook();
  void post(const std::string& url, const std::string& content_type, const std::string& body, Done done);
private:
  struct Job { std::string url, type, body; Done done; };
  void run();
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<Job> _jobs;
  bool _stop = false;
  std::thread _thread;
};
