#pragma once
#include <memory>
#include <stdexcept>
#include <string>

struct TlsError : std::runtime_error {
  bool certificate;     // the server's identity could not be verified
  TlsError(const std::string& m, bool cert = false) : std::runtime_error(m), certificate(cert) {}
};

/** Blocking TLS client connection with certificate and host name verification. Throws TlsError. */
class TlsSocket {
public:
  TlsSocket(const std::string& host, int port);
  ~TlsSocket();
  void write(const std::string& data);
  std::string readLine();                   // without CRLF
  std::string localAddress() const;         // SMTP address literal, e.g. "[192.168.1.5]"
private:
  struct Tls;
  std::unique_ptr<Tls> _tls;
  intptr_t _sock = -1;
  std::string _buf;
};
