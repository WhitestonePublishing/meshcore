#ifdef _WIN32
  #define SECURITY_WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <security.h>
  #include <schannel.h>
  #include <schnlsp.h>
  typedef int socklen_t;
#else
  #include <arpa/inet.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <unistd.h>
  #define closesocket ::close
  #ifdef HAVE_OPENSSL
    #include <openssl/err.h>
    #include <openssl/ssl.h>
    #include <openssl/x509v3.h>
  #endif
#endif
#include <string.h>
#include <vector>
#include "TlsSocket.h"

static const int CONNECT_SECONDS = 10, IO_SECONDS = 20;

static bool connectTimeout(intptr_t s, const sockaddr* a, socklen_t len) {
#ifdef _WIN32
  u_long nb = 1;
  ioctlsocket(s, FIONBIO, &nb);
#else
  int fl = fcntl(s, F_GETFL);
  fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
  bool ok = connect(s, a, len) == 0;
  if (!ok) {
    fd_set w, e;
    FD_ZERO(&w); FD_ZERO(&e);
    FD_SET(s, &w); FD_SET(s, &e);
    timeval t{ CONNECT_SECONDS, 0 };
    if (select((int) s + 1, nullptr, &w, &e, &t) > 0 && FD_ISSET(s, &w)) {
      int err = 0;
      socklen_t n = sizeof(err);
      ok = getsockopt(s, SOL_SOCKET, SO_ERROR, (char*) &err, &n) == 0 && err == 0;
    }
  }
#ifdef _WIN32
  nb = 0;
  ioctlsocket(s, FIONBIO, &nb);
  DWORD ms = IO_SECONDS * 1000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*) &ms, sizeof(ms));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*) &ms, sizeof(ms));
#else
  fcntl(s, F_SETFL, fl);
  timeval t{ IO_SECONDS, 0 };
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
#endif
  return ok;
}

static intptr_t dial(const std::string& host, int port) {
  addrinfo hints{}, *res = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0) throw TlsError("Mailserver " + host + " wurde nicht gefunden");
  intptr_t s = -1;
  for (auto p = res; p; p = p->ai_next) {
    s = (intptr_t) socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (s < 0) continue;
    if (connectTimeout(s, p->ai_addr, (socklen_t) p->ai_addrlen)) break;
    closesocket(s);
    s = -1;
  }
  freeaddrinfo(res);
  if (s < 0) throw TlsError("Mailserver " + host + " ist auf Port " + std::to_string(port) + " nicht erreichbar");
  return s;
}

#ifdef _WIN32
// ---- Windows: SChannel, uses the certificate store of the system ----

struct TlsSocket::Tls {
  CredHandle cred{};
  CtxtHandle ctx{};
  bool have_cred = false, have_ctx = false;
  SecPkgContext_StreamSizes sizes{};
  std::vector<char> in;       // received, still encrypted

  ~Tls() {
    if (have_ctx) DeleteSecurityContext(&ctx);
    if (have_cred) FreeCredentialsHandle(&cred);
  }
  static void sendAll(intptr_t s, const char* d, size_t n) {
    while (n > 0) {
      int r = ::send(s, d, (int) n, 0);
      if (r <= 0) throw TlsError("Verbindung zum Mailserver unterbrochen");
      d += r;
      n -= r;
    }
  }
  void receive(intptr_t s) {
    char b[8192];
    int r = recv(s, b, sizeof(b), 0);
    if (r <= 0) throw TlsError("Verbindung zum Mailserver unterbrochen");
    in.insert(in.end(), b, b + r);
  }
  void keepExtra(const SecBuffer* bufs, int n) {
    size_t extra = 0;
    for (int i = 0; i < n; i++) if (bufs[i].BufferType == SECBUFFER_EXTRA) extra = bufs[i].cbBuffer;
    in.erase(in.begin(), in.end() - extra);
  }
  static TlsError error(SECURITY_STATUS st) {
    switch (st) {
      case SEC_E_UNTRUSTED_ROOT: return TlsError("Das Zertifikat des Mailservers ist nicht vertrauenswürdig", true);
      case SEC_E_WRONG_PRINCIPAL: return TlsError("Das Zertifikat des Mailservers gehört zu einem anderen Namen", true);
      case SEC_E_CERT_EXPIRED: return TlsError("Das Zertifikat des Mailservers ist abgelaufen", true);
      case SEC_E_CERT_UNKNOWN: return TlsError("Das Zertifikat des Mailservers ist ungültig", true);
    }
    char code[16];
    snprintf(code, sizeof(code), "0x%08lX", (unsigned long) st);
    return TlsError(std::string("Verschlüsselte Verbindung zum Mailserver fehlgeschlagen (") + code + ")");
  }

  void handshake(intptr_t s, const std::string& host) {
    SCHANNEL_CRED c{};
    c.dwVersion = SCHANNEL_CRED_VERSION;
    c.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    c.dwFlags = SCH_CRED_AUTO_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    SECURITY_STATUS st = AcquireCredentialsHandleA(NULL, (LPSTR) UNISP_NAME_A, SECPKG_CRED_OUTBOUND, NULL, &c, NULL, NULL, &cred, NULL);
    if (st != SEC_E_OK) throw error(st);
    have_cred = true;

    const DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;
    bool need_data = false;
    while (true) {
      if (need_data) receive(s);
      SecBuffer ib[2] = { { (ULONG) in.size(), SECBUFFER_TOKEN, in.data() }, { 0, SECBUFFER_EMPTY, NULL } };
      SecBufferDesc id = { SECBUFFER_VERSION, 2, ib };
      SecBuffer ob[1] = { { 0, SECBUFFER_TOKEN, NULL } };
      SecBufferDesc od = { SECBUFFER_VERSION, 1, ob };
      DWORD attr = 0;
      st = InitializeSecurityContextA(&cred, have_ctx ? &ctx : NULL, (SEC_CHAR*) host.c_str(), flags, 0, 0,
                                      have_ctx ? &id : NULL, 0, &ctx, &od, &attr, NULL);
      if (st == SEC_E_INCOMPLETE_MESSAGE) { need_data = true; continue; }
      if (FAILED(st)) {
        if (ob[0].pvBuffer) FreeContextBuffer(ob[0].pvBuffer);
        throw error(st);
      }
      bool first = !have_ctx;
      have_ctx = true;
      if (ob[0].pvBuffer) {
        std::string token((char*) ob[0].pvBuffer, ob[0].cbBuffer);
        FreeContextBuffer(ob[0].pvBuffer);
        sendAll(s, token.data(), token.size());
      }
      if (!first) keepExtra(ib, 2);
      if (st == SEC_E_OK) break;
      if (st != SEC_I_CONTINUE_NEEDED) throw error(st);
      need_data = in.empty();
    }
    st = QueryContextAttributesA(&ctx, SECPKG_ATTR_STREAM_SIZES, &sizes);
    if (st != SEC_E_OK) throw error(st);
  }

  void write(intptr_t s, const std::string& data) {
    for (size_t pos = 0; pos < data.size();) {
      size_t n = std::min<size_t>(data.size() - pos, sizes.cbMaximumMessage);
      std::vector<char> b(sizes.cbHeader + n + sizes.cbTrailer);
      memcpy(&b[sizes.cbHeader], data.data() + pos, n);
      SecBuffer bufs[4] = { { sizes.cbHeader, SECBUFFER_STREAM_HEADER, b.data() }, { (ULONG) n, SECBUFFER_DATA, b.data() + sizes.cbHeader },
                            { sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, b.data() + sizes.cbHeader + n }, { 0, SECBUFFER_EMPTY, NULL } };
      SecBufferDesc d = { SECBUFFER_VERSION, 4, bufs };
      SECURITY_STATUS st = EncryptMessage(&ctx, 0, &d, 0);
      if (st != SEC_E_OK) throw error(st);
      sendAll(s, b.data(), bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer);
      pos += n;
    }
  }

  std::string read(intptr_t s) {
    while (true) {
      if (!in.empty()) {
        SecBuffer bufs[4] = { { (ULONG) in.size(), SECBUFFER_DATA, in.data() }, { 0, SECBUFFER_EMPTY, NULL }, { 0, SECBUFFER_EMPTY, NULL }, { 0, SECBUFFER_EMPTY, NULL } };
        SecBufferDesc d = { SECBUFFER_VERSION, 4, bufs };
        SECURITY_STATUS st = DecryptMessage(&ctx, &d, 0, NULL);
        if (st == SEC_E_OK) {
          std::string out;
          for (auto& b : bufs) if (b.BufferType == SECBUFFER_DATA && b.pvBuffer) out.append((char*) b.pvBuffer, b.cbBuffer);
          keepExtra(bufs, 4);
          if (!out.empty()) return out;
          continue;
        }
        if (st == SEC_I_CONTEXT_EXPIRED) throw TlsError("Mailserver hat die Verbindung beendet");
        if (st != SEC_E_INCOMPLETE_MESSAGE) throw error(st);
      }
      receive(s);
    }
  }
};

#elif defined(HAVE_OPENSSL)
struct TlsSocket::Tls {
  SSL_CTX* ctx = nullptr;
  SSL* ssl = nullptr;
  ~Tls() { if (ssl) SSL_free(ssl); if (ctx) SSL_CTX_free(ctx); }
  void handshake(intptr_t s, const std::string& host) {
    ctx = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
    ssl = SSL_new(ctx);
    SSL_set_tlsext_host_name(ssl, host.c_str());
    SSL_set1_host(ssl, host.c_str());
    SSL_set_fd(ssl, (int) s);
    if (SSL_connect(ssl) != 1) {
      long v = SSL_get_verify_result(ssl);
      if (v != X509_V_OK) throw TlsError(std::string("Das Zertifikat des Mailservers ist ungültig: ") + X509_verify_cert_error_string(v), true);
      throw TlsError("Verschlüsselte Verbindung zum Mailserver fehlgeschlagen");
    }
  }
  void write(intptr_t, const std::string& d) { if (SSL_write(ssl, d.data(), (int) d.size()) != (int) d.size()) throw TlsError("Verbindung zum Mailserver unterbrochen"); }
  std::string read(intptr_t) {
    char b[4096];
    int n = SSL_read(ssl, b, sizeof(b));
    if (n <= 0) throw TlsError("Verbindung zum Mailserver unterbrochen");
    return std::string(b, n);
  }
};
#else
struct TlsSocket::Tls {
  void handshake(intptr_t, const std::string&) { throw TlsError("Dieses Programm wurde ohne TLS gebaut", true); }
  void write(intptr_t, const std::string&) {}
  std::string read(intptr_t) { return ""; }
};
#endif

TlsSocket::TlsSocket(const std::string& host, int port) : _tls(new Tls) {
  _sock = dial(host, port);
  try { _tls->handshake(_sock, host); } catch (...) { closesocket(_sock); throw; }
}

TlsSocket::~TlsSocket() { closesocket(_sock); }

void TlsSocket::write(const std::string& data) { _tls->write(_sock, data); }

std::string TlsSocket::readLine() {
  size_t p;
  while ((p = _buf.find('\n')) == std::string::npos) {
    if (_buf.size() > 16384) throw TlsError("Unerwartete Antwort des Mailservers");
    _buf += _tls->read(_sock);
  }
  std::string line = _buf.substr(0, p);
  _buf.erase(0, p + 1);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

std::string TlsSocket::localAddress() const {
  sockaddr_storage a{};
  socklen_t n = sizeof(a);
  char ip[64] = "127.0.0.1";
  getsockname(_sock, (sockaddr*) &a, &n);
  getnameinfo((sockaddr*) &a, n, ip, sizeof(ip), nullptr, 0, NI_NUMERICHOST);
  std::string s = ip;
  s = s.substr(0, s.find('%'));
  return a.ss_family == AF_INET6 ? "[IPv6:" + s + "]" : "[" + s + "]";
}
