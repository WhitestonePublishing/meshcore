#include <algorithm>
#include <vector>
#include "Mailer.h"
#include "TlsSocket.h"
#include "Util.h"
#ifdef _WIN32
  #include <windows.h>
  #include <wincrypt.h>
#endif

static std::string base64(const std::string& s, size_t wrap = 0) {
  static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  size_t col = 0;
  for (size_t i = 0; i < s.size(); i += 3) {
    uint32_t v = (uint8_t) s[i] << 16;
    if (i + 1 < s.size()) v |= (uint8_t) s[i + 1] << 8;
    if (i + 2 < s.size()) v |= (uint8_t) s[i + 2];
    o += A[v >> 18]; o += A[(v >> 12) & 63];
    o += i + 1 < s.size() ? A[(v >> 6) & 63] : '=';
    o += i + 2 < s.size() ? A[v & 63] : '=';
    if (wrap && (col += 4) >= wrap) { o += "\r\n"; col = 0; }
  }
  return o;
}

bool isMailAddress(const std::string& s) {
  size_t at = s.find('@');
  if (at == std::string::npos || at == 0 || at + 1 >= s.size() || s.find('@', at + 1) != std::string::npos || s.size() > 200) return false;
  return std::all_of(s.begin(), s.end(), [](unsigned char c) { return c > 32 && c < 127 && !strchr("<>()[],;:\\\"", c); });
}

// Encoding the whole subject also makes header injection through message text impossible.
static std::string encodeSubject(const std::string& s) {
  std::string out;
  for (size_t pos = 0; pos < s.size();) {
    std::string part = utf8Cut(s.substr(pos), 42);
    if (part.empty()) break;
    if (!out.empty()) out += "\r\n ";
    out += "=?UTF-8?B?" + base64(part) + "?=";
    pos += part.size();
  }
  return out;
}

static std::string mailDate(time_t t) {
  static const char* D[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
  static const char* M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
  tm g = *gmtime(&t);
  char b[64];
  snprintf(b, sizeof(b), "%s, %02d %s %d %02d:%02d:%02d +0000", D[g.tm_wday], g.tm_mday, M[g.tm_mon], g.tm_year + 1900, g.tm_hour, g.tm_min, g.tm_sec);
  return b;
}

struct SmtpError { MailResult kind; std::string text; };

static int reply(TlsSocket& s, std::string& text) {
  text.clear();
  for (int i = 0; i < 100; i++) {
    std::string l = s.readLine();
    if (l.size() < 3 || !isdigit((unsigned char) l[0]) || !isdigit((unsigned char) l[1]) || !isdigit((unsigned char) l[2])) break;
    text += (text.empty() ? "" : "\n") + (l.size() > 4 ? l.substr(4) : "");
    if (l.size() == 3 || l[3] == ' ') return atoi(l.substr(0, 3).c_str());
  }
  throw SmtpError{ MailResult::Temporary, "Unerwartete Antwort des Mailservers" };
}

// hard: how a permanent (5xx) answer to this command is to be treated
static std::string command(TlsSocket& s, const std::string& line, int expect, MailResult hard, const char* what, MailResult soft = MailResult::Temporary) {
  if (!line.empty()) s.write(line + "\r\n");
  std::string text;
  int code = reply(s, text);
  if (code / 100 != expect) {
    std::string flat = utf8Cut(text, 200);
    std::replace(flat.begin(), flat.end(), '\n', ' ');
    throw SmtpError{ code / 100 == 5 ? hard : soft, std::string(what) + " (" + std::to_string(code) + " " + flat + ")" };
  }
  return text;
}

static void deliver(const MailAccount& a, const Mail& m) {
  TlsSocket s(a.host, a.port);
  command(s, "", 2, MailResult::Temporary, "Mailserver lehnt die Verbindung ab");
  std::string caps = "\n" + command(s, "EHLO " + s.localAddress(), 2, MailResult::Setup, "Mailserver lehnt die Verbindung ab") + "\n";
  std::transform(caps.begin(), caps.end(), caps.begin(), [](unsigned char c) { return (char) toupper(c); });
  size_t p = caps.find("\nAUTH ");
  std::string auth = p == std::string::npos ? "" : caps.substr(p + 1, caps.find('\n', p + 1) - p - 1) + " ";
  const char* LOGIN = "Anmeldung abgelehnt. Bitte Benutzername und Passwort prüfen";
  if (auth.find(" PLAIN ") != std::string::npos) {
    command(s, "AUTH PLAIN " + base64(std::string(1, '\0') + a.user + std::string(1, '\0') + a.password), 2, MailResult::Setup, LOGIN);
  } else if (auth.find(" LOGIN ") != std::string::npos) {
    command(s, "AUTH LOGIN", 3, MailResult::Setup, LOGIN);
    command(s, base64(a.user), 3, MailResult::Setup, LOGIN);
    command(s, base64(a.password), 2, MailResult::Setup, LOGIN);
  } else {
    throw SmtpError{ MailResult::Setup, "Der Mailserver bietet keine unterstützte Anmeldung an" };
  }
  command(s, "MAIL FROM:<" + a.from + ">", 2, MailResult::Setup, "Absenderadresse abgelehnt");
  command(s, "RCPT TO:<" + a.to + ">", 2, MailResult::Rejected, "Empfängeradresse abgelehnt", MailResult::Deferred);
  command(s, "DATA", 3, MailResult::Rejected, "Mail abgelehnt", MailResult::Deferred);
  std::string domain = a.from.substr(a.from.find('@') + 1);
  s.write("Date: " + mailDate(m.time) + "\r\nFrom: MeshCore <" + a.from + ">\r\nTo: <" + a.to + ">\r\nSubject: " + encodeSubject(m.subject)
        + "\r\nMessage-ID: <" + m.id + "@" + domain + ">\r\nAuto-Submitted: auto-generated\r\nMIME-Version: 1.0\r\n"
          "Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n" + base64(m.body, 76) + "\r\n");
  command(s, ".", 2, MailResult::Rejected, "Mail abgelehnt", MailResult::Deferred);
  try { s.write("QUIT\r\n"); } catch (const TlsError&) {}     // already accepted
}

Mailer::~Mailer() {
  { std::lock_guard<std::mutex> l(_m); _stop = true; }
  _cv.notify_all();
  _thread.join();
}

void Mailer::send(const MailAccount& account, const Mail& mail, Done done) {
  { std::lock_guard<std::mutex> l(_m); _jobs.push_back({ account, mail, std::move(done) }); }
  _cv.notify_all();
}

void Mailer::run() {
  std::unique_lock<std::mutex> l(_m);
  while (true) {
    _cv.wait(l, [this] { return _stop || !_jobs.empty(); });
    if (_stop) return;
    Job j = std::move(_jobs.front());
    _jobs.pop_front();
    l.unlock();
    MailResult r = MailResult::Ok;
    std::string error;
    try { deliver(j.account, j.mail); }
    catch (const SmtpError& e) { r = e.kind; error = e.text; }
    catch (const TlsError& e) { r = e.certificate ? MailResult::Setup : MailResult::Temporary; error = e.what(); }
    catch (const std::exception& e) { r = MailResult::Temporary; error = e.what(); }
    j.done(r, error);
    l.lock();
  }
}

#ifdef _WIN32
std::string protectSecret(const std::string& secret) {
  DATA_BLOB in{ (DWORD) secret.size(), (BYTE*) secret.data() }, out{};
  if (!CryptProtectData(&in, L"MeshCore Node", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) throw UserError("Das Passwort konnte nicht verschlüsselt werden");
  std::string s = "dpapi:" + toHex(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return s;
}
std::string unprotectSecret(const std::string& stored) {
  std::vector<uint8_t> raw;
  if (stored.rfind("dpapi:", 0) != 0 || !fromHex(stored.substr(6), raw) || raw.empty()) return "";
  DATA_BLOB in{ (DWORD) raw.size(), raw.data() }, out{};
  if (!CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
  std::string s((char*) out.pbData, out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return s;
}
#else
std::string protectSecret(const std::string& s) { return "hex:" + toHex((const uint8_t*) s.data(), s.size()); }
std::string unprotectSecret(const std::string& stored) {
  std::vector<uint8_t> raw;
  if (stored.rfind("hex:", 0) != 0 || !fromHex(stored.substr(4), raw)) return "";
  return std::string(raw.begin(), raw.end());
}
#endif
