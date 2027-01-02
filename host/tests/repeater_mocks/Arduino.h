#pragma once
// What the repeater firmware needs beyond host/shim.
#include <algorithm>
#include <string>
#include_next <Arduino.h>
#include "platform.h"

#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
template <class A, class B> auto min(A a, B b) { return a < b ? a : b; }
template <class A, class B> auto max(A a, B b) { return a > b ? a : b; }
inline long random(long lo, long hi) { uint32_t v; osRandom((uint8_t*) &v, 4); return lo + (long) (v % (uint32_t) (hi - lo)); }
inline void randomSeed(long) {}

struct HostSerial : Stream {
  size_t write(uint8_t) override { return 1; }
  int available() override { return 0; }
  int read() override { return -1; }
};
extern HostSerial Serial;
