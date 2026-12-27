#pragma once
#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#include <Utils.h>
#include <helpers/UTF8Helpers.h>
#include "json.hpp"

using json = nlohmann::json;

/** An error whose text is shown to the user as is. */
struct UserError : std::runtime_error { using std::runtime_error::runtime_error; };

inline std::string toHex(const uint8_t* d, size_t n) {
  static const char* H = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) { s += H[d[i] >> 4]; s += H[d[i] & 15]; }
  return s;
}
inline bool fromHex(const std::string& s, std::vector<uint8_t>& out) {
  if (s.size() % 2) return false;
  out.clear();
  for (size_t i = 0; i < s.size(); i += 2) {
    int v = 0;
    for (int k = 0; k < 2; k++) {
      char c = s[i + k];
      int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return false;
      v = v * 16 + d;
    }
    out.push_back((uint8_t) v);
  }
  return true;
}
inline std::string utf8Cut(const std::string& s, size_t max) { return s.substr(0, mesh::validUtf8PrefixLength(s.c_str(), max)); }
/** Names and texts from the air may hold broken UTF-8; never let that throw. */
inline std::string dump(const json& j, int indent = -1) { return j.dump(indent, ' ', false, json::error_handler_t::replace); }

json readJson(const std::filesystem::path& p);
void writeJson(const std::filesystem::path& p, const json& j);    // atomic: temp file + rename
