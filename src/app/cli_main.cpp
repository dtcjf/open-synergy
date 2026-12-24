#include "Config.h"
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include "windows/WinService.h"
#endif
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

void printHelp() {
  std::printf(
      "OpenSynergy CLI (v0.0.2)\n"
      "Usage: open-synergy-cli [options]\n"
      "  --config <path>        config file (default: open-synergy.conf; created if missing)\n"
      "  --role server|client   override config role\n"
      "  --name <name>          this machine's screen name\n"
      "  --port <n>             listen port (server) / server port (client)\n"
      "  --server-host <ip>     server address (client role)\n"
      "  --listen-host <ip>     listen address (server role)\n"
      "  --backend real|null    input backend (null = no real capture/inject, for testing)\n"
      "  --no-clipboard         disable clipboard sync (text / images / files)\n"
      "  --no-encryption        disable Noise_XX E2E encryption (plaintext debug mode)\n"
      "  --require-pairing      require PIN or trusted peer fingerprint\n"
      "  --pin <6-digits>       pairing PIN (server expected PIN / client PIN)\n"
      "  --no-discovery         disable UDP LAN auto-discovery\n"
      "  --dead-corner <px>     dead corner pixels at screen edges (default 32)\n"
      "  --switch-delay <ms>    dwell delay before edge switching (ms)\n"
      "  --client <name>=<x>,<y>,<w>,<h>@<ip>[:<port>]   add a client screen at layout coords\n"
      "  --demo                 synthesize mouse/keyboard events (null backend integration demo)\n"
#ifdef _WIN32
      "  --install-service      install & start Windows LocalSystem service (lock-screen/UAC support)\n"
      "  --uninstall-service    stop & remove Windows service\n"
      "  --start-service        start installed Windows service\n"
      "  --stop-service         stop installed Windows service\n"
      "  --restart-service      restart installed Windows service\n"
      "  --service              run as Windows Service (invoked by SCM)\n"
      "  --service-worker       run engine worker inside active console session (invoked by service)\n"
#endif
      "  --help                 this message\n");
}

bool parseClient(const char* text, osyn::ScreenRect& out) {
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
#ifdef _WIN32
  SetProcessDPIAware();
#endif
  std::string configPath = "open-synergy.conf";
  bool hasConfigArg = false;
  bool demo = false;
  std::vector<osyn::ScreenRect> extraClients;
  osyn::AppConfig cfg = osyn::defaultConfig();
  bool hasRole = false, hasName = false, hasPort = false, hasServer = false, hasListen = false, hasBackend = false;
  bool noClipboard = false, noEnc = false, reqPair = false, noDisc = false;
  bool hasPin = false, hasDeadCorner = false, hasDelay = false;
#ifdef _WIN32
  bool runService = false, runServiceWorker = false;
  bool installSvc = false, uninstallSvc = false, startSvc = false, stopSvc = false, restartSvc = false;
  std::string stopEventName;
#endif

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](const char* what) -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", what); std::exit(2); }
      return argv[++i];
    };
    if (a == "--help" || a == "-h") { printHelp(); return 0; }
    else if (a == "--config") { configPath = next("--config"); hasConfigArg = true; }
    else if (a == "--role") { cfg.role = osyn::roleFromString(next("--role")); hasRole = true; }
    else if (a == "--name") { cfg.name = next("--name"); hasName = true; }
    else if (a == "--port") { cfg.port = cfg.serverPort = std::atoi(next("--port")); hasPort = true; }
    else if (a == "--server-host") { cfg.serverHost = next("--server-host"); hasServer = true; }
    else if (a == "--listen-host") { cfg.listenHost = next("--listen-host"); hasListen = true; }
    else if (a == "--backend") { cfg.backend = (std::string(next("--backend")) == "null") ? osyn::Backend::Null : osyn::Backend::Real; hasBackend = true; }
    else if (a == "--client") { osyn::ScreenRect s; if (!parseClient(next("--client"), s)) { std::fprintf(stderr, "bad --client format\n"); return 2; } extraClients.push_back(s); }
    else if (a == "--demo") demo = true;
    else if (a == "--no-clipboard") noClipboard = true;
    else if (a == "--no-encryption") noEnc = true;
    else if (a == "--require-pairing") reqPair = true;
    else if (a == "--pin") { cfg.pairingPin = next("--pin"); hasPin = true; }
    else if (a == "--no-discovery") noDisc = true;
    else if (a == "--dead-corner") { cfg.deadCornerPx = std::atoi(next("--dead-corner")); hasDeadCorner = true; }
    else if (a == "--switch-delay") { cfg.switchDelayMs = std::atoi(next("--switch-delay")); hasDelay = true; }
#ifdef _WIN32
    else if (a == "--service") runService = true;
    else if (a == "--service-worker") runServiceWorker = true;
    else if (a == "--stop-event") stopEventName = next("--stop-event");
    else if (a == "--install-service") installSvc = true;
    else if (a == "--uninstall-service") uninstallSvc = true;
    else if (a == "--start-service") startSvc = true;
    else if (a == "--stop-service") stopSvc = true;
    else if (a == "--restart-service") restartSvc = true;
#endif
    else { std::fprintf(stderr, "unknown option: %s\n", a.c_str()); printHelp(); return 2; }
  }

#ifdef _WIN32
  if (runService) return osyn::runWindowsServiceMain();
  if (installSvc || uninstallSvc || startSvc || stopSvc || restartSvc) {
    std::string err;
    bool ok = false;
    if (installSvc) {
      std::string cfgArg;
      int wargc = 0;
      LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
      if (wargv) {
        for (int wi = 1; wi + 1 < wargc; ++wi) {
          if (wcscmp(wargv[wi], L"--config") == 0) {
            wchar_t fullW[MAX_PATH] = {};
            const wchar_t* src = wargv[wi + 1];
            if (GetFullPathNameW(src, MAX_PATH, fullW, nullptr) > 0) src = fullW;
            int need = WideCharToMultiByte(CP_UTF8, 0, src, -1, nullptr, 0, nullptr, nullptr);
            if (need > 1) {
              cfgArg.resize(size_t(need - 1));
              WideCharToMultiByte(CP_UTF8, 0, src, -1, &cfgArg[0], need, nullptr, nullptr);
            }
            break;
          }
        }
        LocalFree(wargv);
      }
      ok = osyn::installWindowsService("", cfgArg, err);
    } else if (uninstallSvc) {
      ok = osyn::uninstallWindowsService(err);
    } else if (startSvc) {
      ok = osyn::startWindowsService(err);
    } else if (stopSvc) {
      ok = osyn::stopWindowsService(err);
    } else if (restartSvc) {
      ok = osyn::restartWindowsService(err);
    }
    if (!ok) {
      std::fprintf(stderr, "service operation failed: %s\n", err.c_str());
      return 1;
    }
    std::printf("ok\n");
    return 0;
  }
  HANDLE workerStopHandle = nullptr;
  if (runServiceWorker) {
    osyn::setupServiceFileLogging("worker");
    if (!hasConfigArg) configPath = osyn::loadServiceConfigPath();
    if (!stopEventName.empty()) {
      workerStopHandle = OpenEventA(SYNCHRONIZE, FALSE, stopEventName.c_str());
    }
    OSYN_LOGI("service worker starting with config: " + configPath);
  }
#endif

  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig(configPath, loaded, err)) {
      if (hasRole) loaded.role = cfg.role;
      if (hasName) loaded.name = cfg.name;
      if (hasPort) { loaded.port = cfg.port; loaded.serverPort = cfg.serverPort; }
      if (hasServer) loaded.serverHost = cfg.serverHost;
      if (hasListen) loaded.listenHost = cfg.listenHost;
      if (hasBackend) loaded.backend = cfg.backend;
      if (hasPin) loaded.pairingPin = cfg.pairingPin;
      if (hasDeadCorner) loaded.deadCornerPx = cfg.deadCornerPx;
      if (hasDelay) loaded.switchDelayMs = cfg.switchDelayMs;
      cfg = loaded;
    } else {
      for (auto& s : cfg.screens) if (s.isHost) s.name = cfg.name;
      std::string err2;
      osyn::saveConfig(configPath, cfg, err2);
      OSYN_LOGI("wrote default config to " + configPath);
    }
  }
  for (auto& s : cfg.screens) if (s.isHost) s.name = cfg.name;
  if (noClipboard) cfg.clipboardSync = false;
  if (noEnc) cfg.encryptionEnabled = false;
  if (reqPair) cfg.requirePairing = true;
  if (noDisc) cfg.discoveryEnabled = false;
  if (cfg.hostScreen() == nullptr) cfg.screens.push_back(osyn::ScreenRect{cfg.name, 0, 0, 1920, 1080, "", cfg.port, true});
  for (auto& c : extraClients) {
    bool replaced = false;
    for (auto& s : cfg.screens) if (!s.isHost && s.name == c.name) { s = c; replaced = true; }
    if (!replaced) cfg.screens.push_back(c);
  }

  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);

  osyn::Engine engine(cfg);
  if (demo) engine.config().backend = osyn::Backend::Null;
  if (!engine.start()) { std::fprintf(stderr, "failed to start\n"); return 1; }
  std::printf("OpenSynergy running as %s (%s), FP=%s, Ctrl+C to stop\n",
              osyn::roleToString(engine.config().role).c_str(),
              engine.config().name.c_str(),
              engine.localFingerprint().c_str());

  std::thread demoThread;
  if (demo && engine.config().role == osyn::Role::Server) {
    demoThread = std::thread([&engine]() {
      const osyn::ScreenRect* host = engine.config().hostScreen();
      int hw = host ? host->w : 1920, hh = host ? host->h : 1080;
      using namespace std::chrono_literals;
      while (!g_stop.load()) {
        std::this_thread::sleep_for(400ms);
        for (int step = 0; step < 5 && !g_stop.load(); ++step) {
          engine.localMouseMove(hw - 200 + step * 60, hh / 2);
          std::this_thread::sleep_for(200ms);
        }
        engine.localKey(osyn::hid::kA, true);
        engine.localKey(osyn::hid::kA, false);
        engine.localMouseMove(hw / 2 - 2000, hh / 2);
      }
    });
  }

  while (!g_stop.load()) {
#ifdef _WIN32
    if (workerStopHandle) {
      if (WaitForSingleObject(workerStopHandle, 100) == WAIT_OBJECT_0) break;
      continue;
    }
#endif
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (demoThread.joinable()) demoThread.join();
  engine.stop();
#ifdef _WIN32
  if (workerStopHandle) CloseHandle(workerStopHandle);
#endif
  return 0;
}
