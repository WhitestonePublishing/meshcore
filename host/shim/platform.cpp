// OS services behind the Arduino shim: clock and cryptographic randomness.
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <bcrypt.h>
#else
  #include <stdio.h>
#endif
#include <chrono>
#include <stdlib.h>
#include <thread>
#include <Arduino.h>
#include <RNG.h>
#include "platform.h"

unsigned long millis() {
  static const auto start = std::chrono::steady_clock::now();
  return (unsigned long) std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

void delay(unsigned long ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void osRandom(uint8_t* dest, size_t len) {
#ifdef _WIN32
  if (BCryptGenRandom(NULL, dest, (ULONG) len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) abort();
#else
  static FILE* f = fopen("/dev/urandom", "rb");
  if (!f || fread(dest, 1, len, f) != len) abort();
#endif
}

// Replaces the hardware noise RNG of the Crypto library.
RNGClass::RNGClass() {}
RNGClass::~RNGClass() {}
void RNGClass::rand(uint8_t* data, size_t len) { osRandom(data, len); }
RNGClass RNG;
