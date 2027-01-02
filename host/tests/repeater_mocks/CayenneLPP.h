#pragma once
#include <stddef.h>
#include <stdint.h>
struct CayenneLPP {
  explicit CayenneLPP(size_t) {}
  void reset() {}
  void addVoltage(uint8_t, float) {}
  void addTemperature(uint8_t, float) {}
  uint8_t* getBuffer() { return buf; }
  uint8_t getSize() { return 0; }
  uint8_t buf[4];
};
