#include "httplib.h"      // must precede windows.h
#ifdef _WIN32
  #include <windows.h>
  #include <shellapi.h>
#endif
#include <atomic>
#include <csignal>
#include <iostream>
#include "Node.h"
#include "ui_files.h"
#include "version.h"

namespace fs = std::filesystem;
static std::atomic<bool> g_stop{ false };
static std::atomic<bool> g_done{ false };

#ifdef _WIN32
static BOOL WINAPI onConsole(DWORD) {
  g_stop = true;
  for (int i = 0; i < 40 && !g_done; i++) Sleep(100);     // closing the window kills us once this returns
  return TRUE;
}
static fs::path defaultDir(bool old = false) {
  const wchar_t* a = _wgetenv(L"APPDATA");
  return fs::path(a ? a : L".") / (old ? L"MeshCore Node" : L"MeshCore Hub");
}
static fs::path programDir() {
  wchar_t p[1024];
  DWORD n = GetModuleFileNameW(NULL, p, 1024);
  return n > 0 && n < 1024 ? fs::path(p).parent_path() : fs::path(L".");
}
static void openUi(const std::string& url) {
  // Edge's app mode gives a plain window without browser controls; fall back to the default browser.
  if ((INT_PTR) ShellExecuteA(NULL, "open", "msedge.exe", ("--app=" + url).c_str(), NULL, SW_SHOWNORMAL) <= 32)
    ShellExecuteA(NULL, "open", url.c_str(), NULL, NULL, SW_SHOWNORMAL);
}
static void fatal(const std::string& text) {
  std::cerr << text << std::endl;
  wchar_t w[1024];
  if (MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, w, 1024) > 0 && !getenv("MESHCORE_NO_DIALOG")) MessageBoxW(NULL, w, L"MeshCore Hub", MB_ICONERROR);
}
#else
static fs::path defaultDir(bool old = false) {
  const char* h = getenv("HOME");
  return fs::path(h ? h : ".") / (old ? ".meshcore-node" : ".meshcore-hub");
}
static fs::path programDir() { return "."; }
static void openUi(const std::string&) {}
static void fatal(const std::string& text) { std::cerr << text << std::endl; }
#endif

// "https://tile.example.org/{z}/{x}/{y}.png" -> "https://tile.example.org"
static std::string origin(const std::string& url) {
  auto p = url.find('/', 8);
  std::string o = url.substr(0, p);
  bool ok = url.rfind("https://", 0) == 0 && p != std::string::npos
         && o.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:/") == std::string::npos;
  return ok ? o : "";
}

// The program was called "MeshCore Node" until 1.6: take its data over once.
static fs::path adoptOldData() {
  const fs::path dir = defaultDir(), old = defaultDir(true);
  std::error_code ec;
  if (fs::exists(dir / "identity.json", ec) || !fs::exists(old / "identity.json", ec)) return dir;
  fs::remove(dir, ec);              // only succeeds if it is empty
  fs::rename(old, dir, ec);
  if (!ec) return dir;
  std::cerr << "Der Datenordner lässt sich nicht umbenennen und bleibt unter dem alten Namen." << std::endl;
  return old;
}

static void serve(httplib::Server& s, Node& node, int port) {
  using httplib::Request; using httplib::Response;
  // Only this PC may use the API: the server binds to 127.0.0.1, the Host check stops DNS rebinding,
  // and requiring JSON stops foreign web pages from posting (they would need a CORS preflight).
  const std::string h1 = "127.0.0.1:" + std::to_string(port), h2 = "localhost:" + std::to_string(port);
  s.set_pre_routing_handler([=](const Request& q, Response& r) {
    std::string host = q.get_header_value("Host");
    bool ok = host == h1 || host == h2;
    if (q.method != "GET" && q.get_header_value("Content-Type").rfind("application/json", 0) != 0) ok = false;
    if (ok) return httplib::Server::HandlerResponse::Unhandled;
    r.status = 403;
    r.set_content("{\"error\":\"Zugriff verweigert\"}", "application/json");
    return httplib::Server::HandlerResponse::Handled;
  });
  s.set_payload_max_length(64 * 1024);
  s.set_default_headers({ {"X-Content-Type-Options", "nosniff"}, {"X-Frame-Options", "DENY"}, {"Cache-Control", "no-store"},
    {"Content-Security-Policy", "default-src 'none'; style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'; connect-src 'self'; font-src 'self'; img-src 'self' data: " + origin(node.tileUrl())} });

  for (auto& f : UI_FILES)
    s.Get(f.path, [&f](const Request&, Response& r) { r.set_content((const char*) f.data, f.size, f.type); });
  auto wrap = [](std::function<json(const Request&)> f) {
    return [f](const Request& q, Response& r) {
      try {
        json j = f(q);
        r.set_content(dump(j.is_null() ? json{ {"ok", true} } : j), "application/json");
      } catch (const UserError& e) {
        r.status = 400;
        r.set_content(dump({ {"error", e.what()} }), "application/json");
      } catch (const json::exception&) {
        r.status = 400;
        r.set_content("{\"error\":\"Ungültige Anfrage\"}", "application/json");
      } catch (const std::exception& e) {
        std::cerr << "API: " << e.what() << std::endl;
        r.status = 500;
        r.set_content("{\"error\":\"Interner Fehler\"}", "application/json");
      }
    };
  };
  auto get = [&](const char* p, std::function<json(const Request&)> f) { s.Get(p, wrap(f)); };
  auto post = [&](const char* p, std::function<json(const json&)> f) {
    s.Post(p, wrap([f](const Request& q) {
      json j = json::parse(q.body);
      if (!j.is_object()) throw UserError("Ungültige Anfrage");
      return f(j);
    }));
  };
  get("/api/updates", [&](const Request& q) { return node.updates(strtoull(q.get_param_value("since").c_str(), nullptr, 10)); });
  get("/api/packets", [&](const Request& q) { return node.packets(q.has_param("all")); });
  get("/api/repeaters", [&](const Request&) { return node.repeaters(); });
  get("/api/version", [](const Request&) { return json{ {"version", HUB_VERSION} }; });
  get("/api/ports", [](const Request&) { return SerialPort::list(); });
  get("/api/card", [&](const Request&) { return node.card(); });
  post("/api/send", [&](const json& j) { return node.send(j); });
  post("/api/advert", [&](const json& j) { return node.advert(j); });
  post("/api/channels", [&](const json& j) { return node.addChannel(j); });
  post("/api/rules", [&](const json& j) { return node.saveRule(j); });
  post("/api/settings", [&](const json& j) { node.saveSettings(j); return json(); });
  post("/api/contacts/add", [&](const json& j) { return node.addContact(j); });
  post("/api/contacts/import", [&](const json& j) { node.importCard(j); return json(); });
  post("/api/contacts/remove", [&](const json& j) { node.removeContact(j); return json(); });
  post("/api/contacts/reset-path", [&](const json& j) { node.resetPath(j); return json(); });
  post("/api/contacts/alias", [&](const json& j) { node.setAlias(j); return json(); });
  post("/api/repeaters/query", [&](const json& j) { node.queryRepeaters(j); return json(); });
  post("/api/repeaters/search", [&](const json&) { node.searchRepeaters(); return json(); });
  post("/api/repeaters/stop", [&](const json&) { node.stopRepeaters(); return json(); });
  post("/api/channels/remove", [&](const json& j) { node.removeChannel(j); return json(); });
  post("/api/rules/remove", [&](const json& j) { node.removeRule(j); return json(); });
  post("/api/mail/settings", [&](const json& j) { node.saveMail(j); return json(); });
  post("/api/mail/test", [&](const json& j) { node.testMail(j); return json(); });
  post("/api/read", [&](const json& j) { node.markRead(j); return json(); });
}

int main(int argc, char** argv) {
  int port = 8095;
  bool browser = true;
  fs::path dir;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--port" && i + 1 < argc) port = atoi(argv[++i]);
    else if (a == "--data" && i + 1 < argc) dir = fs::path(argv[++i]);
    else if (a == "--no-browser") browser = false;
    else if (a == "--version") { std::cout << HUB_VERSION << std::endl; return 0; }
    else {
      std::cout << "meshcore-hub [--port 8095] [--data ORDNER] [--no-browser] [--version]\n";
      return a == "--help" ? 0 : 1;
    }
  }
  const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCtrlHandler(onConsole, TRUE);
#else
  signal(SIGINT, [](int) { g_stop = true; });
  signal(SIGTERM, [](int) { g_stop = true; });
#endif

  int rc = 0;
  try {
    httplib::Server server;
    // Exclusive bind: also guarantees that only one instance uses a data directory by default.
    server.set_socket_options([](socket_t sock) {
      int on = 1;
#ifdef _WIN32
      setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*) &on, sizeof(on));
#else
      setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
    });
    if (!server.bind_to_port("127.0.0.1", port)) {
      httplib::Client c("127.0.0.1", port);
      c.set_connection_timeout(2);
      c.set_read_timeout(2);
      auto r = c.Get("/api/card");
      if (r && r->status == 200 && r->body.find("meshcore://") != std::string::npos) {
        auto v = c.Get("/api/version");
        if (!v || v->body.find("\"" HUB_VERSION "\"") == std::string::npos) {
          fatal("Eine andere Version des Programms läuft noch. Schließe zuerst ihr Konsolenfenster und starte MeshCore Hub dann erneut.");
          return 1;
        }
        std::cout << "MeshCore Hub läuft bereits: " << url << std::endl;
        if (browser) openUi(url);
        return 0;
      }
      fatal("Port " + std::to_string(port) + " ist belegt. Starte das Programm mit --port und einer anderen Nummer.");
      return 1;
    }
    if (dir.empty()) dir = adoptOldData();
    Node node(dir, programDir() / "mail-voreinstellung.json");
    serve(server, node, port);
    std::thread web([&] { server.listen_after_bind(); });
    std::cout << "MeshCore Hub " HUB_VERSION " läuft: " << url << "\nZum Beenden dieses Fenster schließen." << std::endl;
    if (browser) openUi(url);
    try {
      while (!g_stop) {
        node.loop();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    } catch (const std::exception& e) {
      fatal(std::string("Schwerer Fehler: ") + e.what());
      rc = 1;
    }
    server.stop();
    web.join();
  } catch (const std::exception& e) {
    fatal(e.what());
    rc = 1;
  }
  g_done = true;
  return rc;
}
