#pragma once
// Minimal Arduino Print/Stream for building the MeshCore core on a PC.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DEC 10
#define HEX 16

class Print {
public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t b) = 0;
  virtual size_t write(const uint8_t* buf, size_t len) {
    size_t n = 0;
    while (n < len && write(buf[n]) == 1) n++;
    return n;
  }
  size_t print(char c) { return write((uint8_t) c); }
  size_t print(const char* s) { return write((const uint8_t*) s, strlen(s)); }
  size_t print(int v) { char t[16]; snprintf(t, sizeof(t), "%d", v); return print(t); }
  size_t print(unsigned v) { char t[16]; snprintf(t, sizeof(t), "%u", v); return print(t); }
  size_t print(int v, int) { return print(v); }             // only base 10 is used
  size_t print(unsigned v, int) { return print(v); }
  size_t print(double v, int digits) { char t[64]; snprintf(t, sizeof(t), "%.*f", digits, v); return print(t); }
  template <class... A> size_t printf(const char* f, A... a) { char t[256]; snprintf(t, sizeof(t), f, a...); return print(t); }
  size_t println() { return print("\r\n"); }
  size_t println(const char* s) { return print(s) + println(); }
};

class Stream : public Print {
public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() { return -1; }
  virtual int availableForWrite() { return 0; }
  virtual void flush() {}
  virtual size_t readBytes(uint8_t* buf, size_t len) {
    size_t n = 0;
    while (n < len && available() > 0) buf[n++] = (uint8_t) read();
    return n;
  }
};
