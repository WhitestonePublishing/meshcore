#pragma once
// A file system in memory: the simulated repeater forgets everything when it ends.
#include <map>
#include <memory>
#include <string>
#include <Arduino.h>

namespace fs {
struct File : Stream {
  std::shared_ptr<std::string> data;
  size_t at = 0;
  File(std::shared_ptr<std::string> d = nullptr) : data(d) {}
  operator bool() const { return !!data; }
  int available() override { return data ? (int) (data->size() - at) : 0; }
  int read() override { return available() > 0 ? (uint8_t) (*data)[at++] : -1; }
  int peek() override { return available() > 0 ? (uint8_t) (*data)[at] : -1; }
  size_t read(uint8_t* b, size_t n) { return readBytes(b, n); }
  size_t write(uint8_t b) override { data->push_back((char) b); return 1; }
  size_t write(const uint8_t* b, size_t n) override { data->append((const char*) b, n); return n; }
  void close() {}
};
struct FS {
  std::map<std::string, std::shared_ptr<std::string>> files;
  bool exists(const char* n) { return files.count(n) > 0; }
  bool remove(const char* n) { return files.erase(n) > 0; }
  bool mkdir(const char*) { return true; }
  bool format() { files.clear(); return true; }
  File open(const char* n, const char* mode = "r") {
    if (mode[0] == 'r') return exists(n) ? File(files[n]) : File();
    if (mode[0] == 'w' || !exists(n)) files[n] = std::make_shared<std::string>();
    return File(files[n]);
  }
};
}
using File = fs::File;
