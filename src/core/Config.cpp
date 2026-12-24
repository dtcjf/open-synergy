#include "Config.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace osyn {
namespace {

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

bool parseBool(const std::string& v, bool defVal = false) {
  if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
  if (v == "0" || v == "false" || v == "no" || v == "off") return false;
  return defVal;
}

std::string escapeSectionName(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '\\' || c == '"') { out.push_back('\\'); out.push_back(c); }
    else if (c != '\r' && c != '\n') out.push_back(c);
  }
  return out;
}

std::string unescapeSectionName(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) out.push_back(s[++i]);
    else out.push_back(s[i]);
  }
  return out;
}

}  // namespace

AppConfig defaultConfig() {
  AppConfig c;
#ifdef __APPLE__
  c.name = "MacPC";
#elif defined(_WIN32)
  c.name = "WinPC";
#else
  c.name = "LinuxPC";
#endif
  c.deadCornerPx = 32;
  ScreenRect host;
  host.name = c.name;
  host.port = c.port;
  host.isHost = true;
  c.screens.push_back(host);
  return c;
}

bool loadConfig(const std::string& path, AppConfig& out, std::string& err) {
  std::ifstream in(fs::u8path(path));
  if (!in) {
    err = "cannot open config: " + path;
    return false;
  }
  out = AppConfig{};
  out.screens.clear();
  std::string line;
  ScreenRect* cur = nullptr;
  enum class Section { App, Screen, Trusted } sec = Section::App;

  while (std::getline(in, line)) {
    std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') continue;
    if (!t.empty() && t.front() == '[') {
      size_t close = t.rfind(']');
      std::string head = trim(t.substr(1, close == std::string::npos ? std::string::npos : close - 1));
      if (head.rfind("screen", 0) == 0) {
        sec = Section::Screen;
        ScreenRect s;
        size_t q1 = head.find('"');
        size_t q2 = head.rfind('"');
        if (q1 != std::string::npos && q2 > q1) {
          s.name = unescapeSectionName(head.substr(q1 + 1, q2 - q1 - 1));
        } else {
          s.name = trim(head.substr(6));
        }
        out.screens.push_back(s);
        cur = &out.screens.back();
      } else if (head == "trusted") {
        sec = Section::Trusted;
        cur = nullptr;
      } else {
        sec = Section::App;
        cur = nullptr;
      }
      continue;
    }
    size_t eq = t.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(t.substr(0, eq));
    std::string v = trim(t.substr(eq + 1));
    if (sec == Section::App) {
      if (k == "role") out.role = roleFromString(v);
      else if (k == "name") out.name = v;
      else if (k == "listen") out.listenHost = v;
      else if (k == "port") out.port = std::atoi(v.c_str());
      else if (k == "serverHost") out.serverHost = v;
      else if (k == "serverPort") out.serverPort = std::atoi(v.c_str());
      else if (k == "backend") out.backend = (v == "null" ? Backend::Null : Backend::Real);
      else if (k == "clipboard") out.clipboardSync = parseBool(v, true);
      else if (k == "clipboardMaxMB") out.clipboardMaxMB = std::atoi(v.c_str());
      else if (k == "clipSyncText") out.clipSyncText = parseBool(v, true);
      else if (k == "clipSyncImage") out.clipSyncImage = parseBool(v, true);
      else if (k == "clipSyncFiles") out.clipSyncFiles = parseBool(v, true);
      else if (k == "clipLazy") out.clipLazy = parseBool(v, false);
      else if (k == "clipLazyThresholdKB") out.clipLazyThresholdKB = std::atoi(v.c_str());
      else if (k == "deadCornerPx") out.deadCornerPx = std::atoi(v.c_str());
      else if (k == "switchDelayMs") out.switchDelayMs = std::atoi(v.c_str());
      else if (k == "switchRequireMod") out.switchRequireMod = parseBool(v, false);
      else if (k == "doubleTapEdge") out.doubleTapEdge = parseBool(v, false);
      else if (k == "hotkeys") out.hotkeysEnabled = parseBool(v, true);
      else if (k == "autoStartSharing") out.autoStartSharing = parseBool(v, false);
      else if (k == "launchAtLogin") out.launchAtLogin = parseBool(v, false);
      else if (k == "closeToTray") out.closeToTray = parseBool(v, true);
      else if (k == "wakeOnEnter") out.wakeOnEnter = parseBool(v, true);
      else if (k == "visualSwitchCue") out.visualSwitchCue = parseBool(v, true);
      else if (k == "dragDrop") out.dragDropEnabled = parseBool(v, true);
      else if (k == "language") out.language = v;
      else if (k == "encryption") out.encryptionEnabled = parseBool(v, true);
      else if (k == "requirePairing") out.requirePairing = parseBool(v, false);
      else if (k == "pairingPin") out.pairingPin = v;
      else if (k == "identityKeyPath") out.identityKeyPath = v;
      else if (k == "discovery") out.discoveryEnabled = parseBool(v, true);
      else if (k == "discoveryPort") out.discoveryPort = std::atoi(v.c_str());
    } else if (sec == Section::Screen && cur) {
      if (k == "x") cur->x = std::atoi(v.c_str());
      else if (k == "y") cur->y = std::atoi(v.c_str());
      else if (k == "w") cur->w = std::atoi(v.c_str());
      else if (k == "h") cur->h = std::atoi(v.c_str());
      else if (k == "ip") cur->ip = v;
      else if (k == "port") cur->port = std::atoi(v.c_str());
      else if (k == "host") cur->isHost = parseBool(v, false);
      else if (k == "swapCmdCtrl") cur->swapCmdCtrl = parseBool(v, false);
      else if (k == "invertScrollV") cur->invertScrollV = parseBool(v, false);
      else if (k == "invertScrollH") cur->invertScrollH = parseBool(v, false);
      else if (k == "mouseScale") cur->mouseScale = std::clamp(std::atof(v.c_str()), 0.25, 4.0);
    } else if (sec == Section::Trusted) {
      if (!k.empty() && !v.empty()) out.trustedPeers[k] = v;
    }
  }

  if (out.name.empty()) out.name = defaultConfig().name;
  if (out.port <= 0 || out.port > 65535) out.port = 24800;
  if (out.serverPort <= 0 || out.serverPort > 65535) out.serverPort = out.port;
  if (out.discoveryPort <= 0 || out.discoveryPort > 65535) out.discoveryPort = 24801;
  out.clipboardMaxMB = std::clamp(out.clipboardMaxMB, 1, 1024);
  out.clipLazyThresholdKB = std::clamp(out.clipLazyThresholdKB, 16, 65536);
  out.deadCornerPx = std::clamp(out.deadCornerPx, 0, 300);
  out.switchDelayMs = std::clamp(out.switchDelayMs, 0, 2000);
  if (out.language != "zh" && out.language != "en") out.language = "auto";
  if (out.screens.empty()) {
    ScreenRect host;
    host.name = out.name;
    host.port = out.port;
    host.isHost = true;
    out.screens.push_back(host);
  }

  bool hasHost = false;
  for (auto& s : out.screens) {
    if (s.w <= 0) s.w = 1920;
    if (s.h <= 0) s.h = 1080;
    if (s.port <= 0 || s.port > 65535) s.port = out.port;
    if (s.mouseScale < 0.25 || s.mouseScale > 4.0) s.mouseScale = 1.0;
    if (s.isHost) {
      if (!hasHost) hasHost = true;
      else s.isHost = false;
    }
  }
  if (!hasHost) out.screens[0].isHost = true;
  for (auto& s : out.screens) if (s.isHost) s.name = out.name;
  return true;
}

bool saveConfig(const std::string& path, const AppConfig& cfg, std::string& err) {
  fs::path dst = fs::u8path(path);
  fs::path tmp = fs::u8path(path + ".tmp");
  std::error_code ec;
  if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);

  {
    std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
    if (!o) {
      err = "cannot write config: " + path;
      return false;
    }
    o << "# OpenSynergy configuration\n[app]\n";
    o << "role=" << roleToString(cfg.role) << "\n";
    o << "name=" << cfg.name << "\n";
    o << "listen=" << cfg.listenHost << "\n";
    o << "port=" << cfg.port << "\n";
    o << "serverHost=" << cfg.serverHost << "\n";
    o << "serverPort=" << cfg.serverPort << "\n";
    o << "backend=" << backendToString(cfg.backend) << "\n";
    o << "clipboard=" << (cfg.clipboardSync ? 1 : 0) << "\n";
    o << "clipboardMaxMB=" << cfg.clipboardMaxMB << "\n";
    o << "clipSyncText=" << (cfg.clipSyncText ? 1 : 0) << "\n";
    o << "clipSyncImage=" << (cfg.clipSyncImage ? 1 : 0) << "\n";
    o << "clipSyncFiles=" << (cfg.clipSyncFiles ? 1 : 0) << "\n";
    o << "clipLazy=" << (cfg.clipLazy ? 1 : 0) << "\n";
    o << "clipLazyThresholdKB=" << cfg.clipLazyThresholdKB << "\n";
    o << "deadCornerPx=" << cfg.deadCornerPx << "\n";
    o << "switchDelayMs=" << cfg.switchDelayMs << "\n";
    o << "switchRequireMod=" << (cfg.switchRequireMod ? 1 : 0) << "\n";
    o << "doubleTapEdge=" << (cfg.doubleTapEdge ? 1 : 0) << "\n";
    o << "hotkeys=" << (cfg.hotkeysEnabled ? 1 : 0) << "\n";
    o << "autoStartSharing=" << (cfg.autoStartSharing ? 1 : 0) << "\n";
    o << "launchAtLogin=" << (cfg.launchAtLogin ? 1 : 0) << "\n";
    o << "closeToTray=" << (cfg.closeToTray ? 1 : 0) << "\n";
    o << "wakeOnEnter=" << (cfg.wakeOnEnter ? 1 : 0) << "\n";
    o << "visualSwitchCue=" << (cfg.visualSwitchCue ? 1 : 0) << "\n";
    o << "dragDrop=" << (cfg.dragDropEnabled ? 1 : 0) << "\n";
    o << "language=" << cfg.language << "\n";
    o << "encryption=" << (cfg.encryptionEnabled ? 1 : 0) << "\n";
    o << "requirePairing=" << (cfg.requirePairing ? 1 : 0) << "\n";
    if (!cfg.pairingPin.empty()) o << "pairingPin=" << cfg.pairingPin << "\n";
    if (!cfg.identityKeyPath.empty()) o << "identityKeyPath=" << cfg.identityKeyPath << "\n";
    o << "discovery=" << (cfg.discoveryEnabled ? 1 : 0) << "\n";
    o << "discoveryPort=" << cfg.discoveryPort << "\n";

    for (auto& s : cfg.screens) {
      o << "\n[screen \"" << escapeSectionName(s.name) << "\"]\n";
      o << "x=" << s.x << "\ny=" << s.y << "\nw=" << s.w << "\nh=" << s.h << "\n";
      o << "ip=" << s.ip << "\nport=" << s.port << "\nhost=" << (s.isHost ? 1 : 0) << "\n";
      if (!s.isHost) {
        o << "swapCmdCtrl=" << (s.swapCmdCtrl ? 1 : 0) << "\n";
        o << "invertScrollV=" << (s.invertScrollV ? 1 : 0) << "\n";
        o << "invertScrollH=" << (s.invertScrollH ? 1 : 0) << "\n";
        o << "mouseScale=" << s.mouseScale << "\n";
      }
    }

    if (!cfg.trustedPeers.empty()) {
      o << "\n[trusted]\n";
      for (const auto& [peer, fp] : cfg.trustedPeers) {
        o << peer << "=" << fp << "\n";
      }
    }
    o.flush();
    if (!o) {
      err = "write failed: " + path;
      return false;
    }
  }

#ifdef _WIN32
  if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    fs::remove(dst, ec);
    fs::rename(tmp, dst, ec);
    if (ec) {
      err = "atomic config replace failed: " + path;
      return false;
    }
  }
#else
  fs::rename(tmp, dst, ec);
  if (ec) {
    err = "atomic config replace failed: " + path;
    return false;
  }
#endif
  return true;
}

}  // namespace osyn
