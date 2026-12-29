#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <mstcpip.h>
  typedef int socklen_t;
  #ifndef SIO_UDP_CONNRESET
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
  #endif
#else
  #include <arpa/inet.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
  #define closesocket ::close
#endif
#include <algorithm>
#include <Arduino.h>
#include "Radio.h"
#include "platform.h"

// Frame: "MCL1" | sender instance (8) | sequence (4) | raw MeshCore packet
static const char MAGIC[4] = { 'M', 'C', 'L', '1' };
static const size_t HEADER = 16;
static const char MCAST_GROUP[] = "239.192.77.67";     // organisation-local multicast scope

static std::vector<uint32_t> resolve(const std::string& host) {
  std::vector<uint32_t> out;
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0) {
    for (auto p = res; p; p = p->ai_next) {
      uint32_t ip = ((sockaddr_in*) p->ai_addr)->sin_addr.s_addr;
      if (std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
    }
    freeaddrinfo(res);
  }
  return out;
}

LanLink::LanLink(int port, const std::vector<std::string>& peers) : _port(port) {
  osRandom(_instance, sizeof(_instance));
  _sock = (intptr_t) socket(AF_INET, SOCK_DGRAM, 0);
  if (_sock < 0) { _error = "Netzwerk nicht verfügbar"; return; }

  int on = 1;
  setsockopt(_sock, SOL_SOCKET, SO_REUSEADDR, (const char*) &on, sizeof(on));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons((uint16_t) port);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(_sock, (sockaddr*) &a, sizeof(a)) != 0) { _error = "UDP-Port " + std::to_string(port) + " ist belegt"; return; }
#ifdef _WIN32
  u_long nb = 1;
  ioctlsocket(_sock, FIONBIO, &nb);
  BOOL report = FALSE;    // otherwise an unreachable peer makes recvfrom() fail
  DWORD n = 0;
  WSAIoctl(_sock, SIO_UDP_CONNRESET, &report, sizeof(report), NULL, 0, &n, NULL, NULL);
#else
  fcntl(_sock, F_SETFL, O_NONBLOCK);
#endif
  unsigned char ttl = 1, loop = 1;    // stay in this network; other instances on this PC may listen
#ifdef _WIN32
  DWORD v = ttl; setsockopt(_sock, IPPROTO_IP, IP_MULTICAST_TTL, (const char*) &v, sizeof(v));
  v = loop; setsockopt(_sock, IPPROTO_IP, IP_MULTICAST_LOOP, (const char*) &v, sizeof(v));
#else
  setsockopt(_sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, 1);
  setsockopt(_sock, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, 1);
#endif

  char host[256] = "";
  gethostname(host, sizeof(host) - 1);
  auto candidates = resolve(host);
  candidates.push_back(htonl(INADDR_LOOPBACK));
  for (uint32_t ip : candidates) {
    ip_mreq m{};
    m.imr_multiaddr.s_addr = inet_addr(MCAST_GROUP);
    m.imr_interface.s_addr = ip;
    if (std::find(_ifaces.begin(), _ifaces.end(), ip) == _ifaces.end()
        && setsockopt(_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*) &m, sizeof(m)) == 0) _ifaces.push_back(ip);
  }
  for (auto& p : peers) {
    auto c = p.rfind(':');
    std::string h = c == std::string::npos ? p : p.substr(0, c);
    int pp = c == std::string::npos ? port : atoi(p.c_str() + c + 1);
    auto ips = resolve(h);
    if (!ips.empty() && pp > 0 && pp < 65536) _peers.push_back({ p, ips[0], (uint16_t) pp });
  }
}

LanLink::~LanLink() { if (_sock >= 0) closesocket(_sock); }

bool LanLink::send(const uint8_t* data, int len) {
  std::vector<uint8_t> f(HEADER + len);
  memcpy(&f[0], MAGIC, 4);
  memcpy(&f[4], _instance, 8);
  _seq++;
  memcpy(&f[12], &_seq, 4);
  memcpy(&f[HEADER], data, len);

  sockaddr_in to{};
  to.sin_family = AF_INET;
  bool ok = false;
  to.sin_port = htons((uint16_t) _port);
  to.sin_addr.s_addr = inet_addr(MCAST_GROUP);
  for (uint32_t ip : _ifaces) {
    in_addr i{};
    i.s_addr = ip;
    setsockopt(_sock, IPPROTO_IP, IP_MULTICAST_IF, (const char*) &i, sizeof(i));
    if (sendto(_sock, (const char*) f.data(), (int) f.size(), 0, (sockaddr*) &to, sizeof(to)) > 0) ok = true;
  }
  for (auto& p : _peers) {
    to.sin_port = htons(p.port);
    to.sin_addr.s_addr = p.ip;
    if (sendto(_sock, (const char*) f.data(), (int) f.size(), 0, (sockaddr*) &to, sizeof(to)) > 0) ok = true;
  }
  if (ok) _sent++;
  return ok;
}

void LanLink::loop() {
  if (!_error.empty()) return;
  for (int i = 0; i < 32 && _rx.size() < 64; i++) {
    char buf[2048];
    sockaddr_in from{};
    socklen_t from_len = sizeof(from);
    int n = (int) recvfrom(_sock, buf, sizeof(buf), 0, (sockaddr*) &from, &from_len);
    if (n <= 0) break;
    if (n <= (int) HEADER || n > (int) HEADER + MAX_TRANS_UNIT || memcmp(buf, MAGIC, 4) != 0) continue;
    if (memcmp(buf + 4, _instance, 8) == 0) continue;     // our own transmission
    std::string id(buf + 4, 12);
    if (std::find(_seen.begin(), _seen.end(), id) != _seen.end()) continue;
    _seen.push_back(id);
    if (_seen.size() > 256) _seen.pop_front();
    RawPacket p;
    p.data.assign(buf + HEADER, buf + n);
    p.link = "LAN";
    p.from = std::string(inet_ntoa(from.sin_addr)) + ":" + std::to_string(ntohs(from.sin_port));
    _rx.push_back(std::move(p));
    _received++;
  }
}

bool LanLink::receive(RawPacket& dest) {
  if (_rx.empty()) return false;
  dest = std::move(_rx.front());
  _rx.pop_front();
  return true;
}

nlohmann::json LanLink::status() const {
  return { {"type", "lan"}, {"up", isUp()}, {"error", _error}, {"detail", "UDP-Port " + std::to_string(_port)},
           {"peers", _peers.size()}, {"sent", _sent}, {"received", _received} };
}
