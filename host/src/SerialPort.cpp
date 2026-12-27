#include <algorithm>
#include "Radio.h"

#ifdef _WIN32
#include <windows.h>
#include <setupapi.h>

bool SerialPort::open(const std::string& name, std::string& error) {
  HANDLE h = CreateFileA(("\\\\.\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    DWORD e = GetLastError();
    error = e == ERROR_ACCESS_DENIED ? name + " wird von einem anderen Programm benutzt"
          : e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? name + " ist nicht angeschlossen"
          : name + " lässt sich nicht öffnen (Fehler " + std::to_string(e) + ")";
    return false;
  }
  DCB dcb{};
  dcb.DCBlength = sizeof(dcb);
  GetCommState(h, &dcb);
  dcb.BaudRate = 115200;
  dcb.ByteSize = 8;
  dcb.Parity = NOPARITY;
  dcb.StopBits = ONESTOPBIT;
  dcb.fBinary = TRUE;
  dcb.fParity = dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fDsrSensitivity = FALSE;
  dcb.fOutX = dcb.fInX = dcb.fNull = dcb.fAbortOnError = FALSE;
  dcb.fDtrControl = DTR_CONTROL_ENABLE;     // USB CDC devices only talk while DTR is set
  dcb.fRtsControl = RTS_CONTROL_ENABLE;
  COMMTIMEOUTS t{};
  t.ReadIntervalTimeout = MAXDWORD;         // return at once with whatever has arrived
  t.WriteTotalTimeoutConstant = 250;
  if (!SetCommState(h, &dcb) || !SetCommTimeouts(h, &t)) {
    CloseHandle(h);
    error = name + " lässt sich nicht einstellen";
    return false;
  }
  PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
  _h = (intptr_t) h;
  return true;
}

void SerialPort::close() {
  if (_h != -1) CloseHandle((HANDLE) _h);
  _h = -1;
}

int SerialPort::read(uint8_t* buf, int max) {
  DWORD n = 0;
  return ReadFile((HANDLE) _h, buf, (DWORD) max, &n, NULL) ? (int) n : -1;
}

bool SerialPort::write(const uint8_t* buf, int len) {
  DWORD n = 0;
  return WriteFile((HANDLE) _h, buf, (DWORD) len, &n, NULL) && (int) n == len;
}

static std::string utf8(const wchar_t* w) {
  char buf[512];
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf), NULL, NULL);
  return n > 0 ? std::string(buf) : std::string();
}

nlohmann::json SerialPort::list() {
  auto out = nlohmann::json::array();
  static const GUID PORTS = { 0x4d36e978, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
  HDEVINFO set = SetupDiGetClassDevsW(&PORTS, NULL, NULL, DIGCF_PRESENT);
  if (set == INVALID_HANDLE_VALUE) return out;
  SP_DEVINFO_DATA dev{};
  dev.cbSize = sizeof(dev);
  for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
    HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) continue;
    wchar_t name[64] = L"", label[256] = L"", hwid[256] = L"";
    DWORD size = sizeof(name) - sizeof(wchar_t);
    RegQueryValueExW(key, L"PortName", NULL, NULL, (BYTE*) name, &size);
    RegCloseKey(key);
    if (wcsncmp(name, L"COM", 3) != 0) continue;    // printers live in the same class
    SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, NULL, (BYTE*) label, sizeof(label) - 2, NULL);
    SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID, NULL, (BYTE*) hwid, sizeof(hwid) - 4, NULL);
    bool seeed = utf8(hwid).find("VID_2886") != std::string::npos;
    out.push_back({ {"port", utf8(name)}, {"label", label[0] ? utf8(label) : utf8(name)}, {"seeed", seeed} });
  }
  SetupDiDestroyDeviceInfoList(set);
  return out;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <termios.h>
#include <unistd.h>

bool SerialPort::open(const std::string& name, std::string& error) {
  int fd = ::open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) { error = name + ": " + strerror(errno); return false; }
  termios t{};
  tcgetattr(fd, &t);
  cfmakeraw(&t);
  cfsetspeed(&t, B115200);
  tcsetattr(fd, TCSANOW, &t);
  _h = fd;
  return true;
}

void SerialPort::close() {
  if (_h != -1) ::close((int) _h);
  _h = -1;
}

int SerialPort::read(uint8_t* buf, int max) {
  int n = (int) ::read((int) _h, buf, max);
  if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
  return n;
}

bool SerialPort::write(const uint8_t* buf, int len) {
  for (int tries = 0; len > 0 && tries < 100; tries++) {
    int n = (int) ::write((int) _h, buf, len);
    if (n > 0) { buf += n; len -= n; }
    else if (errno == EAGAIN) usleep(2000);
    else return false;
  }
  return len == 0;
}

nlohmann::json SerialPort::list() {
  auto out = nlohmann::json::array();
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator("/dev", ec)) {
    auto n = e.path().string();
    if (n.rfind("/dev/ttyACM", 0) == 0 || n.rfind("/dev/ttyUSB", 0) == 0 || n.rfind("/dev/cu.usb", 0) == 0)
      out.push_back({ {"port", n}, {"label", n}, {"seeed", false} });
  }
  return out;
}
#endif
