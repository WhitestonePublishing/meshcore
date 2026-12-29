#pragma once
// The PC has no radio chip. HostRadio presents one mesh::Radio to the core and
// distributes packets over any number of links (LAN, KISS modem, ...).
#include <deque>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <Dispatcher.h>
#include "json.hpp"

struct RawPacket {
  std::vector<uint8_t> data;
  float snr = 0, rssi = 0;
  bool has_signal = false;      // snr/rssi are only known for real radio links
  const char* link = "";
  std::string from;             // network address of the neighbour (LAN only)
};

struct RadioParams {
  uint32_t freq_hz = 869618000;
  uint32_t bw_hz = 62500;
  int sf = 8, cr = 8;
  int tx_dbm = 22;
};

class Link {
public:
  virtual ~Link() = default;
  virtual void loop() = 0;
  virtual bool isUp() const = 0;
  virtual const char* name() const = 0;
  virtual bool send(const uint8_t* data, int len) = 0;
  virtual bool receive(RawPacket& dest) = 0;
  virtual nlohmann::json status() const = 0;
};

/** Mesh packets over UDP: multicast in the local network plus optional fixed peers. */
class LanLink : public Link {
public:
  LanLink(int port, const std::vector<std::string>& peers);
  ~LanLink() override;
  void loop() override;
  bool isUp() const override { return _error.empty(); }
  const char* name() const override { return "LAN"; }
  bool send(const uint8_t* data, int len) override;
  bool receive(RawPacket& dest) override;
  nlohmann::json status() const override;
private:
  intptr_t _sock = -1;
  int _port;
  uint8_t _instance[8];
  uint32_t _seq = 0;
  std::string _error;
  std::vector<uint32_t> _ifaces;      // local IPv4 addresses, network order
  struct Peer { std::string name; uint32_t ip; uint16_t port; };
  std::vector<Peer> _peers;
  std::deque<std::string> _seen;      // instance+seq; a frame can arrive on several interfaces
  std::deque<RawPacket> _rx;
  uint64_t _sent = 0, _received = 0;
};

/** Non-blocking serial port. */
class SerialPort {
public:
  ~SerialPort() { close(); }
  bool open(const std::string& name, std::string& error);
  void close();
  int read(uint8_t* buf, int max);          // 0 = nothing available, -1 = port lost
  bool write(const uint8_t* buf, int len);
  static nlohmann::json list();             // [{port, label, seeed}]
private:
  intptr_t _h = -1;
};

/** LoRa over a device running the MeshCore KISS modem firmware (docs/kiss_modem_protocol.md). */
class KissLink : public Link {
public:
  KissLink(const std::string& port, const RadioParams& params) : _port_name(port), _params(params) {}
  void loop() override;
  bool isUp() const override { return _state == READY; }
  const char* name() const override { return "LoRa"; }
  bool send(const uint8_t* data, int len) override;
  bool receive(RawPacket& dest) override;
  nlohmann::json status() const override;
private:
  enum State { CLOSED, OPENING, SETUP, READY };
  struct OpenResult { std::unique_ptr<SerialPort> port; std::string error; };
  void drop(const std::string& why);
  bool writeFrame(uint8_t type, const std::vector<uint8_t>& data);
  void hw(uint8_t sub, const std::vector<uint8_t>& data = {});
  void nextSetupStep();
  void onFrame(const std::vector<uint8_t>& f);
  void onHardware(uint8_t sub, const uint8_t* d, size_t len);

  std::string _port_name;
  RadioParams _params;
  State _state = CLOSED;
  std::unique_ptr<SerialPort> _serial;
  std::future<OpenResult> _opening;
  std::string _error, _device;
  int _step = 0;
  unsigned long _next_open = 0, _step_at = 0, _last_heard = 0, _next_poll = 0;
  std::vector<uint8_t> _frame;
  bool _escaped = false;

  struct Rx { RawPacket pkt; unsigned long at; bool complete; };
  std::deque<Rx> _rx;
  std::deque<std::vector<uint8_t>> _tx;
  bool _tx_active = false;
  int _tx_tries = 0;
  unsigned long _tx_at = 0;             // time of transmit start, or earliest retry
  int _battery_mv = 0, _noise = 0;
  uint64_t _sent = 0, _received = 0, _failed = 0;
};

class HostRadio : public mesh::Radio {
public:
  RadioParams params;
  bool lora = false;                    // a LoRa link is configured: account real air time

  void setLinks(std::vector<std::unique_ptr<Link>> links) { _links = std::move(links); }
  bool anyUp() const;
  nlohmann::json status() const;
  const RawPacket& last() const { return _last; }
  const std::string& sentOver() const { return _sent_over; }     // links that took the latest transmission, e.g. "LAN+LoRa"

  int recvRaw(uint8_t* bytes, int sz) override;
  uint32_t getEstAirtimeFor(int len) override;
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t* bytes, int len) override;
  bool isSendComplete() override;
  void onSendFinished() override { _sending = false; }
  void loop() override { for (auto& l : _links) l->loop(); }
  bool isInRecvMode() const override { return !_sending; }
  float getLastRSSI() const override { return _last.rssi; }
  float getLastSNR() const override { return _last.snr; }
private:
  std::vector<std::unique_ptr<Link>> _links;
  RawPacket _last;
  std::string _sent_over;
  bool _sending = false;
  unsigned long _send_start = 0;
  uint32_t _send_time = 0;
};
