#include <Arduino.h>
#include "Radio.h"

enum : uint8_t {
  FEND = 0xC0, FESC = 0xDB, TFEND = 0xDC, TFESC = 0xDD,
  CMD_DATA = 0x00, CMD_TXDELAY = 0x01, CMD_HARDWARE = 0x06,
  HW_SET_RADIO = 0x09, HW_SET_TX_POWER = 0x0A, HW_GET_RADIO = 0x0B, HW_GET_NOISE = 0x10, HW_GET_VERSION = 0x11,
  HW_GET_BATTERY = 0x13, HW_GET_NAME = 0x16, HW_SET_SIGNAL_REPORT = 0x19,
  RESP_RADIO = 0x8B, RESP_NOISE = 0x90, RESP_VERSION = 0x91, RESP_BATTERY = 0x93, RESP_NAME = 0x96, RESP_SIGNAL_REPORT = 0x9A,
  RESP_OK = 0xF0, RESP_ERROR = 0xF1, RESP_TX_DONE = 0xF8, RESP_RX_META = 0xF9, ERR_TX_BUSY = 0x07
};

static const size_t MAX_TX_QUEUE = 32;

static void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((uint8_t) (x >> (8 * i))); }
static uint32_t get32(const uint8_t* d) { return d[0] | (d[1] << 8) | (d[2] << 16) | ((uint32_t) d[3] << 24); }

void KissLink::drop(const std::string& why) {
  _serial.reset();
  _state = CLOSED;
  _error = why;
  _next_open = millis() + 3000;
  _frame.clear();
  _escaped = false;
  _tx.clear();              // do not send stale packets after a reconnect
  _tx_active = false;
  _tx_tries = 0;
}

bool KissLink::writeFrame(uint8_t type, const std::vector<uint8_t>& data) {
  std::vector<uint8_t> out = { FEND };
  auto add = [&](uint8_t b) {
    if (b == FEND) { out.push_back(FESC); out.push_back(TFEND); }
    else if (b == FESC) { out.push_back(FESC); out.push_back(TFESC); }
    else out.push_back(b);
  };
  add(type);
  for (auto b : data) add(b);
  out.push_back(FEND);
  if (_serial && _serial->write(out.data(), (int) out.size())) return true;
  drop("Verbindung zum Modem unterbrochen");
  return false;
}

void KissLink::hw(uint8_t sub, const std::vector<uint8_t>& data) {
  std::vector<uint8_t> d = { sub };
  d.insert(d.end(), data.begin(), data.end());
  writeFrame(CMD_HARDWARE, d);
}

// The modem answers from a small queue, so configuration goes one step at a time.
void KissLink::nextSetupStep() {
  _step_at = millis();
  switch (_step) {
    case 0: hw(HW_GET_VERSION); break;
    case 1: hw(HW_GET_NAME); break;
    case 2: {
      std::vector<uint8_t> d;
      put32(d, _params.freq_hz);
      put32(d, _params.bw_hz);
      d.push_back((uint8_t) _params.sf);
      d.push_back((uint8_t) _params.cr);
      hw(HW_SET_RADIO, d);
      break;
    }
    case 3: hw(HW_SET_TX_POWER, { (uint8_t) _params.tx_dbm }); break;
    case 4: hw(HW_GET_RADIO); break;            // verified before anything is transmitted
    case 5: hw(HW_SET_SIGNAL_REPORT, { 1 }); break;
    default:
      if (!writeFrame(CMD_TXDELAY, { 2 })) return;    // 20 ms; the modem default is 500 ms
      _state = READY;
      _error.clear();
      _next_poll = millis();
  }
}

void KissLink::loop() {
  unsigned long now = millis();

  if (_state == CLOSED) {
    if ((long) (now - _next_open) < 0) return;
    // Opening e.g. a Bluetooth COM port can block for seconds, so it must not run on the mesh thread.
    std::string name = _port_name;
    _opening = std::async(std::launch::async, [name] {
      OpenResult r;
      r.port = std::make_unique<SerialPort>();
      if (!r.port->open(name, r.error)) r.port.reset();
      return r;
    });
    _state = OPENING;
    return;
  }
  if (_state == OPENING) {
    if (_opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    auto r = _opening.get();
    if (!r.port) { drop(r.error); return; }
    _serial = std::move(r.port);
    _state = SETUP;
    _step = 0;
    _last_heard = now;
    nextSetupStep();
    return;
  }

  uint8_t buf[1024];
  int n = _serial->read(buf, sizeof(buf));
  if (n < 0) { drop("Verbindung zum Modem unterbrochen"); return; }
  for (int i = 0; i < n && _serial; i++) {
    uint8_t b = buf[i];
    if (b == FEND) {
      auto f = std::move(_frame);
      _frame.clear();
      _escaped = false;
      if (!f.empty()) onFrame(f);
    } else if (b == FESC) {
      _escaped = true;
    } else {
      if (_escaped) { b = b == TFEND ? (uint8_t) FEND : b == TFESC ? (uint8_t) FESC : b; _escaped = false; }
      if (_frame.size() < 600) _frame.push_back(b);
    }
  }
  if (!_serial) return;
  now = millis();       // onFrame() may have set _last_heard later than the old value; the unsigned differences below would wrap

  if (_state == SETUP) {
    if (now - _last_heard > 12000) {
      drop("Gerät an " + _port_name + " antwortet nicht. Ist die KISS-Modem-Firmware installiert?");
    } else if (now - _step_at > 2000) {
      nextSetupStep();      // repeat the current step
    }
    return;
  }

  if ((long) (now - _next_poll) >= 0) {
    _next_poll = now + 20000;
    hw(HW_GET_BATTERY);
    hw(HW_GET_NOISE);
  }
  if (now - _last_heard > 70000) { drop("Modem antwortet nicht mehr"); return; }

  if (_tx_active && now - _tx_at > 15000) {   // no TxDone: give up on this packet
    _tx_active = false;
    _tx_tries = 0;
    _failed++;
    if (!_tx.empty()) _tx.pop_front();
  }
  if (!_tx_active && !_tx.empty() && (long) (now - _tx_at) >= 0) {
    if (writeFrame(CMD_DATA, _tx.front())) { _tx_active = true; _tx_at = now; }
  }
}

void KissLink::onFrame(const std::vector<uint8_t>& f) {
  _last_heard = millis();
  if (f[0] == CMD_DATA && f.size() > 1) {
    if (_state != READY || _rx.size() >= 64) return;
    Rx r;
    r.pkt.data.assign(f.begin() + 1, f.end());
    r.pkt.link = "LoRa";
    r.at = millis();
    r.complete = false;       // the RxMeta frame with SNR/RSSI follows
    _rx.push_back(std::move(r));
    _received++;
  } else if (f[0] == CMD_HARDWARE && f.size() > 1) {
    onHardware(f[1], f.data() + 2, f.size() - 2);
  }
}

void KissLink::onHardware(uint8_t sub, const uint8_t* d, size_t len) {
  if (sub == RESP_RX_META && len >= 2) {
    if (!_rx.empty() && !_rx.back().complete) {
      auto& r = _rx.back();
      r.pkt.snr = (int8_t) d[0] / 4.0f;
      r.pkt.rssi = (int8_t) d[1];
      r.pkt.has_signal = r.complete = true;
    }
    return;
  }
  if (sub == RESP_BATTERY && len >= 2) _battery_mv = d[0] | (d[1] << 8);
  if (sub == RESP_NOISE && len >= 2) _noise = (int16_t) (d[0] | (d[1] << 8));
  if (sub == RESP_NAME) _device.assign((const char*) d, len);

  if (_state == SETUP) {
    bool ok = (_step == 0 && sub == RESP_VERSION) || (_step == 1 && sub == RESP_NAME)
           || ((_step == 2 || _step == 3) && sub == RESP_OK) || (_step == 5 && sub == RESP_SIGNAL_REPORT);
    if (_step == 4 && sub == RESP_RADIO && len >= 10) {
      ok = get32(d) == _params.freq_hz && get32(d + 4) == _params.bw_hz && d[8] == _params.sf && d[9] == _params.cr;
      if (!ok) { drop("Modem hat die Funkeinstellungen nicht übernommen"); return; }
    }
    if (sub == RESP_ERROR && (_step == 2 || _step == 3) && len >= 1 && d[0] != ERR_TX_BUSY) {
      drop("Modem lehnt die Funkeinstellungen ab");
      return;
    }
    if (ok) { _step++; nextSetupStep(); }
    return;
  }

  if (!_tx_active) return;
  if (sub == RESP_TX_DONE && len >= 1) {
    _tx_active = false;
    _tx_tries = 0;
    _tx_at = millis();
    if (d[0]) _sent++; else _failed++;
    _tx.pop_front();
  } else if (sub == RESP_ERROR && len >= 1 && d[0] == ERR_TX_BUSY) {
    _tx_active = false;
    _tx_at = millis() + 400;
    if (++_tx_tries > 10) { _tx.pop_front(); _tx_tries = 0; _failed++; }
  }
}

bool KissLink::send(const uint8_t* data, int len) {
  if (_state != READY || _tx.size() >= MAX_TX_QUEUE) return false;
  _tx.emplace_back(data, data + len);
  if (_tx.size() == 1 && !_tx_active) _tx_at = millis();
  return true;
}

bool KissLink::receive(RawPacket& dest) {
  if (_rx.empty()) return false;
  auto& r = _rx.front();
  if (!r.complete && _rx.size() == 1 && millis() - r.at < 150) return false;
  dest = std::move(r.pkt);
  _rx.pop_front();
  return true;
}

nlohmann::json KissLink::status() const {
  return { {"type", "kiss"}, {"up", isUp()}, {"error", _error}, {"detail", _device.empty() ? _port_name : _device + " an " + _port_name},
           {"connecting", _state == SETUP || _state == OPENING}, {"battery_mv", _battery_mv}, {"noise", _noise},
           {"queued", _tx.size()}, {"failed", _failed}, {"sent", _sent}, {"received", _received} };
}
