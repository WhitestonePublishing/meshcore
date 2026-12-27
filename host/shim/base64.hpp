#pragma once
// Only the decoder that BaseChatMesh::addChannel() needs.
inline unsigned int decode_base64(const unsigned char* in, unsigned int len, unsigned char* out) {
  unsigned int acc = 0, bits = 0, n = 0;
  for (unsigned int i = 0; i < len; i++) {
    unsigned char c = in[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
          : (c == '+' || c == '-') ? 62 : (c == '/' || c == '_') ? 63 : -1;
    if (v < 0) break;
    acc = (acc << 6) | (unsigned) v;
    bits += 6;
    if (bits >= 8) { bits -= 8; out[n++] = (unsigned char) (acc >> bits); }
  }
  return n;
}
