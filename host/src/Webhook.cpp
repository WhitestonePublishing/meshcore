#include "version.h"
#include "Webhook.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

static std::wstring wide(const std::string& s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), NULL, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), &w[0], n);
  return w;
}

struct Handle {
  HINTERNET h;
  ~Handle() { if (h) WinHttpCloseHandle(h); }
};

static std::string httpPost(const std::string& url, const std::string& type, const std::string& body) {
  std::wstring u = wide(url);
  wchar_t host[256];
  URL_COMPONENTS c{};
  c.dwStructSize = sizeof(c);
  c.lpszHostName = host;
  c.dwHostNameLength = 256;
  c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD) -1;
  if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c)) return "Adresse ungültig";
  std::wstring path = c.lpszUrlPath && *c.lpszUrlPath ? c.lpszUrlPath : L"/";
  Handle session{ WinHttpOpen(L"MeshCore-Hub/" HUB_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0) };
  if (!session.h) session.h = WinHttpOpen(L"MeshCore-Hub/" HUB_VERSION, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
  if (!session.h) return "HTTP nicht verfügbar";
  WinHttpSetTimeouts(session.h, 5000, 5000, 10000, 10000);
  Handle conn{ WinHttpConnect(session.h, host, c.nPort, 0) };
  if (!conn.h) return "Verbindung fehlgeschlagen";
  Handle req{ WinHttpOpenRequest(conn.h, L"POST", path.c_str(), NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) };
  if (!req.h) return "Verbindung fehlgeschlagen";
  std::wstring head = L"Content-Type: " + wide(type);
  if (!WinHttpSendRequest(req.h, head.c_str(), (DWORD) -1, (LPVOID) body.data(), (DWORD) body.size(), (DWORD) body.size(), 0)
      || !WinHttpReceiveResponse(req.h, NULL)) return "Ziel nicht erreichbar (Fehler " + std::to_string(GetLastError()) + ")";
  DWORD status = 0, size = sizeof(status);
  WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL);
  return status >= 200 && status < 300 ? "" : "Ziel antwortet mit HTTP " + std::to_string(status);
}
#else
#include "httplib.h"

static std::string httpPost(const std::string& url, const std::string& type, const std::string& body) {
  auto s = url.find("://"), p = url.find('/', s + 3);
  if (url.rfind("https://", 0) == 0) return "HTTPS wird nur in der Windows-Version unterstützt";
  httplib::Client c(url.substr(0, p));
  c.set_connection_timeout(5);
  c.set_read_timeout(10);
  auto r = c.Post(p == std::string::npos ? "/" : url.substr(p), body, type);
  if (!r) return "Ziel nicht erreichbar";
  return r->status >= 200 && r->status < 300 ? "" : "Ziel antwortet mit HTTP " + std::to_string(r->status);
}
#endif

Webhook::~Webhook() {
  { std::lock_guard<std::mutex> l(_m); _stop = true; }
  _cv.notify_all();
  _thread.join();
}

void Webhook::post(const std::string& url, const std::string& type, const std::string& body, Done done) {
  {
    std::lock_guard<std::mutex> l(_m);
    if (_jobs.size() < 200) { _jobs.push_back({ url, type, body, std::move(done) }); done = nullptr; }
  }
  if (done) done("Warteschlange voll"); else _cv.notify_all();
}

void Webhook::run() {
  std::unique_lock<std::mutex> l(_m);
  while (true) {
    _cv.wait(l, [this] { return _stop || !_jobs.empty(); });
    if (_stop) return;
    Job j = std::move(_jobs.front());
    _jobs.pop_front();
    std::string error;
    for (int i = 0; i < 3 && !_stop; i++) {
      l.unlock();
      error = httpPost(j.url, j.type, j.body);
      l.lock();
      if (error.empty()) break;
      if (i < 2) _cv.wait_for(l, std::chrono::seconds(2 << i), [this] { return _stop; });
    }
    l.unlock();
    j.done(error);
    l.lock();
  }
}
