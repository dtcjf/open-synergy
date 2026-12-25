#include "Config.h"
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include "windows/WinService.h"
#endif
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

#ifdef _WIN32
std::atomic<bool> g_cliIsServiceRole{false};

LONG WINAPI cliUnhandledCrashFilter(EXCEPTION_POINTERS* ep) {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
  void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
  HMODULE mod = nullptr;
  char modUtf8[MAX_PATH] = "?";
  uintptr_t rva = 0;
  if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
    wchar_t modPath[MAX_PATH] = {};
    DWORD mn = GetModuleFileNameW(mod, modPath, MAX_PATH);
    if (mn > 0 && mn < MAX_PATH) {
      const wchar_t* leaf = modPath;
      for (DWORD i = 0; i < mn; ++i) {
        if (modPath[i] == L'\\' || modPath[i] == L'/') leaf = modPath + i + 1;
      }
      WideCharToMultiByte(CP_UTF8, 0, leaf, -1, modUtf8, sizeof(modUtf8), nullptr, nullptr);
    }
    rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
  }
  char extra[96] = "";
  if (ep && ep->ExceptionRecord && code == EXCEPTION_ACCESS_VIOLATION &&
      ep->ExceptionRecord->NumberParameters >= 2) {
    std::snprintf(extra, sizeof(extra), " av(op=%lu,target=%p)",
                  static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[0]),
                  reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
  }
  char buf[512];
  int len = std::snprintf(buf, sizeof(buf),
                          "%04u-%02u-%02u %02u:%02u:%02u [crash] open-synergy-cli.exe pid=%lu code=0x%08lX addr=%p mod=%s+0x%lX%s\r\n",
                          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                          static_cast<unsigned long>(GetCurrentProcessId()),
                          static_cast<unsigned long>(code), addr, modUtf8,
                          static_cast<unsigned long>(rva), extra);
  if (len > 0) {
    auto writeCrashLine = [&](const std::wstring& p) {
      HANDLE f = CreateFileW(p.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(f, buf, DWORD(len), &written, nullptr);
        CloseHandle(f);
      }
    };
    wchar_t tmpDir[MAX_PATH] = {};
    DWORD tn = GetTempPathW(MAX_PATH, tmpDir);
    if (tn > 0 && tn < MAX_PATH - 32) {
      writeCrashLine(std::wstring(tmpDir, tn) + L"OpenSynergy-cli-crash.log");
    }
    if (g_cliIsServiceRole.load(std::memory_order_acquire)) {
      wchar_t pd[MAX_PATH] = {};
      DWORD pn = GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
      std::wstring base = (pn > 0 && pn < MAX_PATH) ? std::wstring(pd, pn) : L"C:\\ProgramData";
      writeCrashLine(base + L"\\OpenSynergy\\service.log");
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

void printHelp() {
  std::printf(
      "OpenSynergy CLI (v0.0.6)\n"
      "Usage: open-synergy-cli [options]\n"
      "  --config <path>        config file (default: open-synergy.conf; created if missing)\n"
      "  --role server|client   override config role\n"
      "  --name <name>          this machine's screen name\n"
      "  --port <n>             listen port (server) / server port (client)\n"
      "  --server-host <ip>     server address (client; supports comma-separated fallback IPs)\n"
      "  --listen-host <ip>     listen address (server role, default 0.0.0.0)\n"
      "  --interface <nic|ip>   bind to a specific network interface ID/name/IP (or 'auto' for all)\n"
      "  --list-interfaces      list detected network interfaces with priority and exit\n"
      "  --backend real|null    input backend (null = no real capture/inject, for testing)\n"
      "  --no-clipboard         disable clipboard sync (text / images / files)\n"
      "  --no-encryption        disable OSE2/Noise_XX E2E encryption (plaintext debug mode)\n"
      "  --require-pairing      require PIN or trusted peer fingerprint\n"
      "  --pin <6-digits>       pairing PIN (server expected PIN / client PIN)\n"
      "  --no-discovery         disable UDP LAN auto-discovery\n"
      "  --dead-corner <px>     dead corner pixels at screen edges (default 32)\n"
      "  --switch-delay <ms>    dwell delay before edge switching (ms)\n"
      "  --language auto|zh|en  preferred UI language saved in config (default auto)\n"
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

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool parseStrictInt(const std::string& s, int minV, int maxV, int& out) {
  if (s.empty()) return false;
  errno = 0;
  char* end = nullptr;
  long v = std::strtol(s.c_str(), &end, 10);
  if (errno == ERANGE || end != s.c_str() + s.size()) return false;
  if (v < minV || v > maxV) return false;
  out = int(v);
  return true;
}

bool parseClient(const std::string& s, osyn::ScreenRect& out) {
  auto eq = s.find('=');
  auto at = s.find('@');
  if (eq == std::string::npos || at == std::string::npos || at <= eq) return false;
  out.name = s.substr(0, eq);
  if (!osyn::isValidScreenName(out.name)) return false;
  std::string nums = s.substr(eq + 1, at - eq - 1);
  std::string hostport = s.substr(at + 1);
  if (hostport.empty()) return false;

  int vals[4] = {0, 0, 0, 0};
  size_t start = 0;
  int idx = 0;
  while (idx < 4) {
    size_t comma = nums.find(',', start);
    if (idx < 3 && comma == std::string::npos) return false;
    if (idx == 3 && comma != std::string::npos) return false;
    std::string part = nums.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    int minV = (idx < 2) ? -1000000 : 1;
    int maxV = (idx < 2) ? 1000000 : 65535;
    if (!parseStrictInt(part, minV, maxV, vals[idx])) return false;
    ++idx;
    if (comma != std::string::npos) start = comma + 1;
  }
  out.x = vals[0];
  out.y = vals[1];
  out.w = vals[2];
  out.h = vals[3];

  // Support both IPv4/hostname[:port] and [IPv6][:port].
  if (hostport.front() == '[') {
    auto close = hostport.find(']');
    if (close == std::string::npos || close <= 1) return false;
    out.ip = hostport.substr(1, close - 1);
    if (close + 1 < hostport.size()) {
      if (hostport[close + 1] != ':') return false;
      int p = 0;
      if (!parseStrictInt(hostport.substr(close + 2), 1, 65535, p)) return false;
      out.port = p;
    }
  } else {
    auto firstColon = hostport.find(':');
    auto lastColon = hostport.rfind(':');
    if (firstColon != std::string::npos && firstColon == lastColon) {
      out.ip = hostport.substr(0, firstColon);
      int p = 0;
      if (!parseStrictInt(hostport.substr(firstColon + 1), 1, 65535, p)) return false;
      out.port = p;
    } else {
      out.ip = hostport;
    }
  }
  if (out.ip.empty()) return false;
  out.isHost = false;
  return true;
}

std::string defaultKeyPathForConfig(const std::string& configPathUtf8) {
  if (configPathUtf8.empty()) return ".open-synergy.key";
  try {
    std::filesystem::path p = std::filesystem::u8path(configPathUtf8);
    return (p.parent_path() / ".open-synergy.key").u8string();
  } catch (...) {
    return ".open-synergy.key";
  }
}

#ifdef _WIN32
std::string wideToUtf8(const wchar_t* w) {
  if (!w || !*w) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (need <= 1) return "";
  std::string out(size_t(need - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], need, nullptr, nullptr);
  return out;
}

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty() || s.size() > size_t(INT_MAX)) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::string resolveFullWinPathUtf8(const std::string& pathUtf8) {
  if (pathUtf8.empty()) return "";
  std::wstring w = utf8ToWide(pathUtf8);
  if (w.empty()) return pathUtf8;
  DWORD need = GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
  if (need == 0 || need > 32768) return pathUtf8;
  std::wstring full(need, L'\0');
  DWORD got = GetFullPathNameW(w.c_str(), need, &full[0], nullptr);
  if (got == 0 || got >= need) return pathUtf8;
  full.resize(got);
  return wideToUtf8(full.c_str());
}

std::vector<std::string> collectUtf8Args(int argc, char** argv) {
  std::vector<std::string> args;
  int wargc = 0;
  LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  if (wargv && wargc > 0) {
    args.reserve(size_t(wargc));
    for (int i = 0; i < wargc; ++i) args.push_back(wideToUtf8(wargv[i]));
    LocalFree(wargv);
    return args;
  }
  if (wargv) LocalFree(wargv);
  args.reserve(size_t(std::max(0, argc)));
  for (int i = 0; i < argc; ++i) args.emplace_back(argv[i] ? argv[i] : "");
  return args;
}
#else
std::vector<std::string> collectUtf8Args(int argc, char** argv) {
  std::vector<std::string> args;
  args.reserve(size_t(std::max(0, argc)));
  for (int i = 0; i < argc; ++i) args.emplace_back(argv[i] ? argv[i] : "");
  return args;
}
#endif
}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetUnhandledExceptionFilter(cliUnhandledCrashFilter);
#endif
  std::vector<std::string> args = collectUtf8Args(argc, argv);

  std::string configPath = "open-synergy.conf";
  bool hasConfigArg = false;
  bool demo = false;
  std::vector<osyn::ScreenRect> extraClients;
  osyn::AppConfig cfg = osyn::defaultConfig();
  bool hasRole = false, hasName = false, hasPort = false, hasServer = false, hasListen = false, hasInterface = false, hasBackend = false;
  bool listIfaces = false;
  bool noClipboard = false, noEnc = false, reqPair = false, noDisc = false;
  bool hasPin = false, hasDeadCorner = false, hasDelay = false, hasLang = false;
#ifdef _WIN32
  bool runService = false, runServiceWorker = false;
  bool installSvc = false, uninstallSvc = false, startSvc = false, stopSvc = false, restartSvc = false;
  std::string stopEventName;
#endif

  for (size_t i = 1; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto next = [&](const char* what) -> const std::string& {
      if (i + 1 >= args.size()) {
        std::fprintf(stderr, "missing value for %s\n", what);
        std::exit(2);
      }
      return args[++i];
    };
    if (a == "--help" || a == "-h") { printHelp(); return 0; }
    else if (a == "--config") { configPath = next("--config"); hasConfigArg = true; }
    else if (a == "--role") {
      std::string v = toLowerAscii(next("--role"));
      if (v == "server") cfg.role = osyn::Role::Server;
      else if (v == "client") cfg.role = osyn::Role::Client;
      else { std::fprintf(stderr, "invalid --role (expected server or client): %s\n", v.c_str()); return 2; }
      hasRole = true;
    } else if (a == "--name") {
      std::string v = next("--name");
      if (!osyn::isValidScreenName(v)) { std::fprintf(stderr, "invalid --name\n"); return 2; }
      cfg.name = std::move(v);
      hasName = true;
    } else if (a == "--port") {
      int p = 0;
      if (!parseStrictInt(next("--port"), 0, 65535, p)) {
        std::fprintf(stderr, "invalid --port (expected 0..65535)\n");
        return 2;
      }
      cfg.port = cfg.serverPort = p;
      hasPort = true;
    } else if (a == "--server-host") { cfg.serverHost = next("--server-host"); hasServer = true; }
    else if (a == "--listen-host") { cfg.listenHost = next("--listen-host"); hasListen = true; }
    else if (a == "--interface" || a == "--bind-interface") {
      std::string v = next("--interface");
      cfg.networkInterface = osyn::isWildcardInterfaceSelector(v) ? "" : v;
      hasInterface = true;
    } else if (a == "--list-interfaces") { listIfaces = true; }
    else if (a == "--backend") {
      std::string v = toLowerAscii(next("--backend"));
      if (v == "null") cfg.backend = osyn::Backend::Null;
      else if (v == "real") cfg.backend = osyn::Backend::Real;
      else { std::fprintf(stderr, "invalid --backend (expected real or null): %s\n", v.c_str()); return 2; }
      hasBackend = true;
    } else if (a == "--client") {
      osyn::ScreenRect s;
      if (!parseClient(next("--client"), s)) {
        std::fprintf(stderr, "bad --client format (expected name=x,y,w,h@ip[:port])\n");
        return 2;
      }
      extraClients.push_back(std::move(s));
    }
    else if (a == "--demo") demo = true;
    else if (a == "--no-clipboard") noClipboard = true;
    else if (a == "--no-encryption") noEnc = true;
    else if (a == "--require-pairing") reqPair = true;
    else if (a == "--pin") { cfg.pairingPin = next("--pin"); hasPin = true; }
    else if (a == "--no-discovery") noDisc = true;
    else if (a == "--dead-corner") {
      int v = 0;
      if (!parseStrictInt(next("--dead-corner"), 0, 300, v)) {
        std::fprintf(stderr, "invalid --dead-corner (expected 0..300)\n");
        return 2;
      }
      cfg.deadCornerPx = v;
      hasDeadCorner = true;
    } else if (a == "--switch-delay") {
      int v = 0;
      if (!parseStrictInt(next("--switch-delay"), 0, 2000, v)) {
        std::fprintf(stderr, "invalid --switch-delay (expected 0..2000)\n");
        return 2;
      }
      cfg.switchDelayMs = v;
      hasDelay = true;
    } else if (a == "--language") { cfg.language = osyn::normalizeLanguage(next("--language")); hasLang = true; }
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

  if (listIfaces) {
    osyn::netInit();
    auto nics = osyn::listNetworkInterfaces(true);
    if (nics.empty()) {
      std::printf("No active IPv4 network interfaces detected.\n");
      return 0;
    }
    auto kindName = [](osyn::InterfaceKind k) -> const char* {
      switch (k) {
        case osyn::InterfaceKind::Ethernet: return "Ethernet";
        case osyn::InterfaceKind::Wifi:     return "Wi-Fi";
        case osyn::InterfaceKind::Bridge:   return "Bridge";
        case osyn::InterfaceKind::Vpn:      return "VPN";
        case osyn::InterfaceKind::Virtual:  return "Virtual";
        default:                            return "Other";
      }
    };
    std::printf("%-10s %-18s %-16s %-5s %-6s %-6s %-16s %s\n",
                "TYPE", "IP/PREFIX", "BROADCAST", "GW", "METRIC", "SCORE", "ID", "NAME");
    for (const auto& ni : nics) {
      std::string ipCidr = ni.ip + "/" + std::to_string(ni.prefixLen);
      std::printf("%-10s %-18s %-16s %-5s %-6u %-6d %-16s %s%s\n",
                  kindName(ni.kind),
                  ipCidr.c_str(),
                  ni.broadcast.empty() ? "-" : ni.broadcast.c_str(),
                  ni.hasGateway ? "yes" : "no",
                  unsigned(ni.metric),
                  ni.priorityScore,
                  ni.id.c_str(),
                  ni.displayName.c_str(),
                  ni.isFakeIpTun ? " [Fake-IP]" : (ni.isLinkLocal ? " [Link-Local]" : ""));
    }
    return 0;
  }

#ifdef _WIN32
  if (runService) {
    g_cliIsServiceRole.store(true, std::memory_order_release);
    return osyn::runWindowsServiceMain();
  }
  if (installSvc || uninstallSvc || startSvc || stopSvc || restartSvc) {
    osyn::setupServiceFileLogging("svc-cmd");
    osyn::recordServiceLastError("");
    std::string err;
    bool ok = false;
    if (installSvc) {
      std::string cfgArg = hasConfigArg ? resolveFullWinPathUtf8(configPath) : "";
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
      osyn::recordServiceLastError(err);
      OSYN_LOGE("service operation failed: " + err);
      std::fprintf(stderr, "service operation failed: %s\n", err.c_str());
      return 1;
    }
    std::printf("ok\n");
    return 0;
  }
  HANDLE workerStopHandle = nullptr;
  if (runServiceWorker) {
    g_cliIsServiceRole.store(true, std::memory_order_release);
    osyn::setupServiceFileLogging("worker");
    if (!hasConfigArg) configPath = osyn::loadServiceConfigPath();
    if (!stopEventName.empty()) {
      std::wstring wEv = utf8ToWide(stopEventName);
      workerStopHandle = OpenEventW(SYNCHRONIZE, FALSE, wEv.c_str());
    }
    OSYN_LOGI("service worker starting with config: " + configPath);
  }
#else
  (void)hasConfigArg;
#endif

  bool loadedExisting = false;
  {
    osyn::AppConfig loaded;
    std::string err;
    if (osyn::loadConfig(configPath, loaded, err)) {
      loadedExisting = true;
      if (hasRole) loaded.role = cfg.role;
      if (hasName) loaded.name = cfg.name;
      if (hasPort) { loaded.port = cfg.port; loaded.serverPort = cfg.serverPort; }
      if (hasServer) loaded.serverHost = cfg.serverHost;
      if (hasListen) loaded.listenHost = cfg.listenHost;
      if (hasInterface) loaded.networkInterface = cfg.networkInterface;
      if (hasBackend) loaded.backend = cfg.backend;
      if (hasPin) loaded.pairingPin = cfg.pairingPin;
      if (hasDeadCorner) loaded.deadCornerPx = cfg.deadCornerPx;
      if (hasDelay) loaded.switchDelayMs = cfg.switchDelayMs;
      if (hasLang) loaded.language = cfg.language;
      cfg = loaded;
    }
  }
  for (auto& s : cfg.screens) if (s.isHost) s.name = cfg.name;
  if (noClipboard) cfg.clipboardSync = false;
  if (noEnc) cfg.encryptionEnabled = false;
  if (reqPair) cfg.requirePairing = true;
  if (noDisc) cfg.discoveryEnabled = false;
  if (cfg.identityKeyPath.empty()) cfg.identityKeyPath = defaultKeyPathForConfig(configPath);
  if (cfg.hostScreen() == nullptr) {
    osyn::ScreenRect hs;
    hs.name = cfg.name;
    hs.x = 0; hs.y = 0; hs.w = 1920; hs.h = 1080;
    hs.port = cfg.port;
    hs.isHost = true;
    cfg.screens.push_back(std::move(hs));
  }
  for (auto& c : extraClients) {
    bool replaced = false;
    for (auto& s : cfg.screens) if (!s.isHost && s.name == c.name) { s = c; replaced = true; }
    if (!replaced) cfg.screens.push_back(c);
  }
  if (!loadedExisting) {
    std::string err2;
    if (osyn::saveConfig(configPath, cfg, err2)) {
      OSYN_LOGI("wrote default config to " + configPath);
    } else {
      OSYN_LOGW("could not write default config to " + configPath + ": " + err2);
    }
  }

  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);

  if (demo) cfg.backend = osyn::Backend::Null;
  osyn::Engine engine(cfg);
  if (!engine.start()) { std::fprintf(stderr, "failed to start\n"); return 1; }
  std::printf("OpenSynergy running as %s (%s), FP=%s, Ctrl+C to stop\n",
              osyn::roleToString(cfg.role).c_str(),
              cfg.name.c_str(),
              engine.localFingerprint().c_str());

  std::thread demoThread;
  if (demo && cfg.role == osyn::Role::Server) {
    demoThread = std::thread([&engine]() {
      int hw = 1920, hh = 1080;
      for (const auto& sc : engine.screensSnapshot()) {
        if (sc.isHost) { hw = sc.w; hh = sc.h; break; }
      }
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

#ifdef _WIN32
  ULONGLONG lastStatusWrite = 0;
  auto publishWorkerStatus = [&]() {
    if (!runServiceWorker) return;
    osyn::ServiceRuntimeStatus st;
    st.valid = true;
    st.pid = uint32_t(GetCurrentProcessId());
    st.updatedTickMs = uint64_t(GetTickCount64());
    st.role = osyn::roleToString(cfg.role);
    st.name = cfg.name;
    st.connected = engine.connected();
    st.encrypted = engine.connectionEncrypted();
    st.captureActive = engine.captureActive();
    auto ep = engine.connectedServerEndpoint();
    st.serverHost = ep.first;
    st.serverPort = ep.second;
    st.boundPort = engine.boundPort();
    st.activeScreen = engine.activeScreen();
    st.clients = engine.connectedClients();
    st.fingerprint = engine.localFingerprint();
    st.pin = engine.activePairingPin();
    st.desktop = osyn::queryActiveInputDesktopNameUtf8();
    osyn::writeServiceRuntimeStatus(st);
    lastStatusWrite = GetTickCount64();
  };
  if (runServiceWorker) publishWorkerStatus();
#endif

  while (!g_stop.load()) {
#ifdef _WIN32
    if (runServiceWorker) {
      ULONGLONG nowTick = GetTickCount64();
      if (nowTick - lastStatusWrite >= 500) publishWorkerStatus();
    }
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
  if (runServiceWorker) osyn::clearServiceRuntimeStatus();
  if (workerStopHandle) CloseHandle(workerStopHandle);
#endif
  return 0;
}
