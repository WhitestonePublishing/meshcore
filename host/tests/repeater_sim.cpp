// A repeater without hardware: the real firmware from examples/simple_repeater on a network or modem link.
//   repeater-sim [--lan PORT] [--peer HOST:PORT]... [--kiss PORT] [--snr DB] [--do COMMAND]... [--no-advert]
// --snr: how well it claims to receive packets from the network. --do: command as on its serial console.
#include <signal.h>
#include <unistd.h>
#include <iostream>
#include "MyMesh.h"

HostSerial Serial;
fs::FS LittleFS;
SimRadio radio_driver;
SimBoard board;
SensorManager sensors;
VolatileRTCClock rtc_clock;
struct OsRng : mesh::RNG { void random(uint8_t* d, size_t n) override { osRandom(d, n); } } rng;
static SimpleMeshTables tables;
static MyMesh the_mesh(board, radio_driver, *new ArduinoMillis(), rng, rtc_clock, tables);

int main(int argc, char** argv) {
  signal(SIGPIPE, SIG_IGN);
  int lan = 0;
  bool advert = true;
  std::string kiss;
  std::vector<std::string> peers, commands;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i], v = i + 1 < argc ? argv[i + 1] : "";
    if (a == "--no-advert") { advert = false; continue; }
    if (a == "--lan") lan = atoi(v.c_str()); else if (a == "--peer") peers.push_back(v); else if (a == "--kiss") kiss = v;
    else if (a == "--snr") radio_driver.snr = (float) atof(v.c_str()); else if (a == "--do") commands.push_back(v); else return 1;
    i++;
  }
  std::vector<std::unique_ptr<Link>> links;
  if (lan) links.push_back(std::make_unique<LanLink>(lan, peers));
  if (!kiss.empty()) links.push_back(std::make_unique<KissLink>(kiss, RadioParams()));
  radio_driver.setLinks(std::move(links));
  rtc_clock.setCurrentTime((uint32_t) time(nullptr));
  do the_mesh.self_id = mesh::LocalIdentity(&rng); while (the_mesh.self_id.pub_key[0] == 0 || the_mesh.self_id.pub_key[0] == 0xFF);
  the_mesh.begin(&LittleFS);
  for (auto& c : commands) {
    char cmd[160], reply[200] = "";
    snprintf(cmd, sizeof(cmd), "%s", c.c_str());
    the_mesh.handleCommand(0, cmd, reply);
    std::cerr << c << " -> " << reply << std::endl;
  }
  char hex[65];
  mesh::Utils::toHex(hex, the_mesh.self_id.pub_key, PUB_KEY_SIZE);
  std::cout << hex << std::endl;
  unsigned long next = millis() + 2500;
  while (true) {
    the_mesh.loop();
    rtc_clock.tick();
    if (advert && millis() >= next) { the_mesh.sendSelfAdvertisement(0, true); next = millis() + 600000; }
    usleep(1000);
  }
}
