#include <Arduino.h>
#include "Radio.h"

bool HostRadio::anyUp() const {
  for (auto& l : _links) if (l->isUp()) return true;
  return false;
}

nlohmann::json HostRadio::status() const {
  auto a = nlohmann::json::array();
  for (auto& l : _links) a.push_back(l->status());
  return a;
}

int HostRadio::recvRaw(uint8_t* bytes, int sz) {
  for (auto& l : _links) {
    RawPacket p;
    if (!l->receive(p)) continue;
    if (p.data.size() < 2 || (int) p.data.size() > sz) continue;
    memcpy(bytes, p.data.data(), p.data.size());
    _last = std::move(p);
    return (int) _last.data.size();
  }
  return 0;
}

// Semtech SX126x/SX127x time-on-air formula, explicit header, CRC on, 16 symbol preamble.
uint32_t HostRadio::getEstAirtimeFor(int len) {
  if (!lora) return 2;
  double sym = pow(2.0, params.sf) / params.bw_hz * 1000.0;
  int de = sym > 16.0 ? 1 : 0;
  double n = ceil((8.0 * len - 4.0 * params.sf + 28 + 16) / (4.0 * (params.sf - 2 * de)));
  if (n < 0) n = 0;
  return (uint32_t) ceil((16 + 4.25 + 8 + n * params.cr) * sym);
}

bool HostRadio::startSendRaw(const uint8_t* bytes, int len) {
  _sent_over.clear();
  for (auto& l : _links) if (l->isUp() && l->send(bytes, len)) _sent_over += (_sent_over.empty() ? "" : "+") + std::string(l->name());
  if (_sent_over.empty()) return false;
  // Links queue on their own (the modem adds carrier-sense delays), so the core
  // is charged exactly the air time instead of the time the modem took.
  _sending = true;
  _send_start = millis();
  _send_time = getEstAirtimeFor(len);
  return true;
}

bool HostRadio::isSendComplete() { return millis() - _send_start >= _send_time; }
