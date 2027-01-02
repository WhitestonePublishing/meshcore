#pragma once
// The "hardware" of the simulated repeater: a network link that pretends to be a radio.
#include <Mesh.h>
#include <helpers/KeyValueStore.h>
#include <helpers/SensorManager.h>
#include <helpers/ArduinoHelpers.h>
#include "Radio.h"

struct SimRadio : HostRadio {
  float snr = 0;
  uint32_t received = 0, sent = 0;
  int recvRaw(uint8_t* b, int sz) override { int n = HostRadio::recvRaw(b, sz); if (n > 0) received++; return n; }
  void onSendFinished() override { sent++; HostRadio::onSendFinished(); }
  float getLastSNR() const override { return last().has_signal ? last().snr : snr; }
  float getLastRSSI() const override { return last().has_signal ? last().rssi : -100 + snr; }
  int getNoiseFloor() const override { return -117; }
  uint32_t getPacketsRecv() const { return received; }
  uint32_t getPacketsSent() const { return sent; }
  uint32_t getPacketsRecvErrors() const { return 0; }
  void resetStats() { received = sent = 0; }
  void setParams(float, float, uint8_t, uint8_t) {}
  void setTxPower(int8_t) {}
  bool setRxBoostedGainMode(bool) { return false; }
  bool getRxBoostedGainMode() const { return false; }
};
struct SimBoard : mesh::MainBoard {
  uint16_t getBattMilliVolts() override { return 4012; }
  const char* getManufacturerName() const override { return "Simulated Repeater"; }
  void reboot() override {}
  uint8_t getStartupReason() const override { return 0; }
  void attachDynamicPrefs(KeyValueStore*) {}
};
extern SimRadio radio_driver;
extern SimBoard board;
extern SensorManager sensors;
extern VolatileRTCClock rtc_clock;
