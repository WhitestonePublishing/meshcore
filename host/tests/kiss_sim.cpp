// Two virtual LoRa modems on pseudo terminals that hear each other.
// Runs the real firmware code from examples/kiss_modem, only the radio chip is simulated.
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#include <deque>
#include <vector>
#include <Arduino.h>
#include "platform.h"
#include "KissModem.h"

struct PtyStream : Stream {
  int fd;
  PtyStream(const char* link) {
    fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    grantpt(fd); unlockpt(fd);
    unlink(link);
    if (symlink(ptsname(fd), link) != 0) abort();
    int keep = ::open(ptsname(fd), O_RDWR | O_NOCTTY);    // keeps the pty alive between connections
    termios t; tcgetattr(keep, &t); cfmakeraw(&t); tcsetattr(keep, TCSANOW, &t);
  }
  std::deque<uint8_t> in;
  int available() override { uint8_t b[256]; int n = ::read(fd, b, sizeof(b)); if (n > 0) in.insert(in.end(), b, b + n); return (int) in.size(); }
  int read() override { if (in.empty()) return -1; int b = in.front(); in.pop_front(); return b; }
  int availableForWrite() override { return 256; }
  size_t write(uint8_t b) override { return ::write(fd, &b, 1) == 1; }
  size_t write(const uint8_t* b, size_t n) override { int r = ::write(fd, b, n); return r > 0 ? r : 0; }
};

struct SimRadio : mesh::Radio {
  SimRadio* other = nullptr;
  std::deque<std::vector<uint8_t>> air;
  unsigned long until = 0; bool sending = false; std::vector<uint8_t> cur;
  int recvRaw(uint8_t* b, int sz) override { if (air.empty()) return 0; auto p = air.front(); air.pop_front(); memcpy(b, p.data(), p.size()); return (int) p.size(); }
  uint32_t getEstAirtimeFor(int len) override { return 100 + len * 2; }
  float packetScore(float, int) override { return 1; }
  bool startSendRaw(const uint8_t* b, int len) override { cur.assign(b, b + len); sending = true; until = millis() + getEstAirtimeFor(len); return true; }
  bool isSendComplete() override { return millis() >= until; }
  void onSendFinished() override { sending = false; other->air.push_back(cur); }
  bool isInRecvMode() const override { return !sending; }
  float getLastRSSI() const override { return -87; }
  float getLastSNR() const override { return 6.25f; }
};
struct SimBoard : mesh::MainBoard {
  uint16_t getBattMilliVolts() override { return 4012; }
  const char* getManufacturerName() const override { return "Simulated Wio Tracker"; }
  void reboot() override {}
  uint8_t getStartupReason() const override { return 0; }
};
struct SimRNG : mesh::RNG { void random(uint8_t* d, size_t n) override { osRandom(d, n); } };

int main(int argc, char** argv) {
  if (argc < 3) return 1;
  signal(SIGPIPE, SIG_IGN);
  SimRNG rng; SimBoard board; SensorManager sensors;
  mesh::LocalIdentity id(&rng);
  PtyStream s[2] = { argv[1], argv[2] };
  SimRadio r[2];
  r[0].other = &r[1]; r[1].other = &r[0];
  KissModem* m[2];
  for (int i = 0; i < 2; i++) {
    m[i] = new KissModem(s[i], id, rng, r[i], board, sensors);
    m[i]->setRadioCallback([](float f, float bw, uint8_t sf, uint8_t cr) { fprintf(stderr, "radio %.3f MHz %.1f kHz SF%d CR%d\n", f, bw, sf, cr); });
    m[i]->setTxPowerCallback([](uint8_t p) { fprintf(stderr, "power %d dBm\n", p); });
    m[i]->begin();
  }
  while (true) {
    for (int i = 0; i < 2; i++) {
      m[i]->loop();
      if (m[i]->isActuallyTransmitting()) continue;
      uint8_t b[256];
      int n = r[i].recvRaw(b, sizeof(b));
      if (n > 0) m[i]->onPacketReceived((int8_t) (r[i].getLastSNR() * 4), (int8_t) r[i].getLastRSSI(), b, n);
    }
    usleep(500);
  }
}
