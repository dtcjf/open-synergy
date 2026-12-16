#include "Config.h"
#include "Engine.h"
#include "Logger.h"
#include "KeyMap.h"
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {
std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

void printHelp() {
  std::printf(
      "OpenSynergy CLI\n"
      "Usage: open-synergy-cli [options]\n"
      "  --config <path>        config file (default: open-synergy.conf; created if missing)\n"
      "  --role server|client   override config role\n"
      "  --name <name>          this machine's screen name\n"
      "  --port <n>             listen port (server) / server port (client)\n"
      "  --server-host <ip>     server address (client role)\n"
      "  --listen-host <ip>     listen address (server role)\n"
      "  --backend real|null    input backend (null = no real capture/inject, for testing)\n"
      "  --client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]   add a client screen at layout coords\n"
      "  --demo                 synthesize mouse/keyboard events (null backend integration demo)\n"
      "  --help                 this message\n");
}

bool parseClient(const char* text, osyn::ScreenRect& out) {
  // name=x,y,w,h@ip[:port]
  std::string s(text);
  auto eq = s.find('=');
  auto at = s.find('@');
  if (eq == std::string::npos || at == std::string::npos || at <= eq) return false;
  out.name = s.substr(0, eq);
  std::string nums = s.substr(eq + 1, at - eq - 1);
  std::string hostport = s.substr(at + 1);
  int vals[4] = {0, 0, 0, 0};
  size_t start = 0; int idx = 0;
  while (idx < 4) {
    size_t comma = nums.find(',', start);
    std::string part = nums.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    vals[idx++] = std::atoi(part.c_str());
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  if (idx != 4) return false;
  out.x = vals[0]; out.y = vals[1]; out.w = vals[2]; out.h = vals[3];
  auto colon = hostport.rfind(':');
  if (colon != std::string::npos) {
    out.ip = hostport.substr(0, colon);
    out.port = std::atoi(hostport.substr(colon + 1).c_str());
  } else {
    out.ip = hostport;
  }
  out.isHost = false;
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  std::string configPath = "open-synergy.conf";
  bool demo = false;
  std::vector<osyn::ScreenRect> extraClients;
  osyn::AppConfig cfg = osyn::defaultConfig();
  bool haveConfig = false;

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](const char* what) -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", what); std::exit(2); }
      return argv[++i];
    };
    if (a == "--help" || a == "-h") { printHelp(); return 0; }
    else if (a == "--config") configPath = next("--config");
    else if (a == "--role") cfg.role = osyn::roleFromString(next("--role"));
    else if (a == "--name") cfg.name = next("--name");
    else if (a == "--port") cfg.port = cfg.serverPort = std::atoi(next("--port"));
    else if (a == "--server-host") cfg.serverHost = next("--server-host");
    else if (a == "--listen-host") cfg.listenHost = next("--listen-host");
    else if (a == "--backend") cfg.backend = (std::string(next("--backend")) == "null") ? osyn::Backend::Null : osyn::Backend::Real;
    else if (a == "--client") { osyn::ScreenRect s; if (!parseClient(next("--client"), s)) { std::fprintf(stderr, "bad --client format\n"); return 2; } extraClients.push_back(s); }
    else if (a == "--demo") demo = true;
    else { std::fprintf(stderr, "unknown option: %s\n", a.c_str()); printHelp(); return 2; }
  }

  // Load config if present; CLI overrides win because they were applied above
  // to a default base only when the file is missing. When the file exists we
  // reload it and then re-apply simple overrides is overkill — load first if
  // --role etc were not specified is handled by documenting precedence:
  // file values are the base; explicit flags encountered before load are lost,
  // so instead: if file exists, load it, then nothing else to do.
  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig(configPath, loaded, err)) {
      // Re-apply the flag-driven cfg fields that differ from defaults is
      // ambiguous; simplest correct rule: file wins unless a flag was given.
      // We track that by checking argc for the flag names.
      bool hasRole = false, hasName = false, hasPort = false, hasServer = false, hasListen = false, hasBackend = false;
      for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--role") hasRole = true;
        else if (a == "--name") hasName = true;
        else if (a == "--port") hasPort = true;
        else if (a == "--server-host") hasServer = true;
        else if (a == "--listen-host") hasListen = true;
        else if (a == "--backend") hasBackend = true;
      }
      if (hasRole) loaded.role = cfg.role;
      if (hasName) loaded.name = cfg.name;
      if (hasPort) { loaded.port = cfg.port; loaded.serverPort = cfg.serverPort; }
      if (hasServer) loaded.serverHost = cfg.serverHost;
      if (hasListen) loaded.listenHost = cfg.listenHost;
      if (hasBackend) loaded.backend = cfg.backend;
      cfg = loaded;
      haveConfig = true;
    } else {
      std::string err2;
      osyn::saveConfig(configPath, cfg, err2);
      OSYN_LOGI("wrote default config to " + configPath);
    }
  }
  for (auto& s : cfg.screens) if (s.isHost) s.name = cfg.name;
  if (cfg.hostScreen() == nullptr) cfg.screens.push_back(osyn::ScreenRect{cfg.name, 0, 0, 1920, 1080, "", cfg.port, true});
  for (auto& c : extraClients) {
    bool replaced = false;
    for (auto& s : cfg.screens) if (!s.isHost && s.name == c.name) { s = c; replaced = true; }
    if (!replaced) cfg.screens.push_back(c);
  }
  (void)haveConfig;

  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);

  osyn::Engine engine(cfg);
  if (demo) engine.config().backend = osyn::Backend::Null;
  if (!engine.start()) { std::fprintf(stderr, "failed to start\n"); return 1; }
  std::printf("OpenSynergy running as %s (%s), Ctrl+C to stop\n",
              osyn::roleToString(engine.config().role).c_str(), engine.config().name.c_str());

  std::thread demoThread;
  if (demo && engine.config().role == osyn::Role::Server) {
    demoThread = std::thread([&engine]() {
      const osyn::ScreenRect* host = engine.config().hostScreen();
      int hx = host ? host->x : 0, hy = host ? host->y : 0;
      int hw = host ? host->w : 1920, hh = host ? host->h : 1080;
      using namespace std::chrono_literals;
      while (!g_stop.load()) {
        std::this_thread::sleep_for(400ms);
        // Walk right in host-screen coords; crossing the edge hands over to the client.
        for (int step = 0; step < 5 && !g_stop.load(); ++step) {
          engine.localMouseMove(hw - 200 + step * 60, hh / 2);
          std::this_thread::sleep_for(200ms);
        }
        engine.localKey(osyn::hid::kA, true);
        engine.localKey(osyn::hid::kA, false);
        auto [px, py] = std::pair<int,int>{hw / 2, hh / 2};
        // Move back left in client space: big negative delta crosses back to host.
        engine.localMouseMove(px - 2000, py);
        (void)hx; (void)hy;
      }
    });
  }

  while (!g_stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  if (demoThread.joinable()) demoThread.join();
  engine.stop();
  return 0;
}
