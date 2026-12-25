#include "Config.h"
#include "Crypto.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <locale>
#include <set>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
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

bool parseIntStrict(const std::string& v, int& out) {
  if (v.empty()) return false;
  char* end = nullptr;
  errno = 0;
  long val = std::strtol(v.c_str(), &end, 10);
  if (errno != 0 || end == v.c_str() || *end != '\0') return false;
  if (val < -2147483647L - 1L || val > 2147483647L) return false;
  out = int(val);
  return true;
}

bool parseDoubleLocaleIndependent(const std::string& v, double& out) {
  if (v.empty()) return false;
  std::istringstream iss(v);
  iss.imbue(std::locale::classic());
  double d = 0.0;
  char extra = 0;
  if (!(iss >> d) || (iss >> extra)) return false;
  if (!std::isfinite(d)) return false;
  out = d;
  return true;
}

std::string escapeIniString(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\r' || c == '\n' || c == '\0') continue;  // strip control/injection chars
    else if (c < 0x20 || c == 0x7F) continue;
    else out.push_back(char(c));
  }
  return out;
}

std::string unescapeIniString(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char nx = s[++i];
      if (nx == 'n' || nx == 'r') continue;
      out.push_back(nx);
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

// Parse either `"escaped key"=value` or legacy `key=value`.
bool parseKeyValueLine(const std::string& t, std::string& keyOut, std::string& valOut) {
  if (!t.empty() && t.front() == '"') {
    size_t i = 1;
    std::string rawKey;
    bool closed = false;
    while (i < t.size()) {
      if (t[i] == '\\' && i + 1 < t.size()) {
        rawKey.push_back(t[i]);
        rawKey.push_back(t[i + 1]);
        i += 2;
      } else if (t[i] == '"') {
        closed = true;
        ++i;
        break;
      } else {
        rawKey.push_back(t[i++]);
      }
    }
    if (!closed) return false;
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) ++i;
    if (i >= t.size() || t[i] != '=') return false;
    keyOut = unescapeIniString(rawKey);
    valOut = unescapeIniString(trim(t.substr(i + 1)));
    return true;
  }
  size_t eq = t.find('=');
  if (eq == std::string::npos) return false;
  keyOut = trim(t.substr(0, eq));
  valOut = unescapeIniString(trim(t.substr(eq + 1)));
  return true;
}

std::string formatIniValue(const std::string& v) {
  return escapeIniString(v);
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
  std::ifstream in;
  try {
    in.open(fs::u8path(path));
  } catch (const std::exception& e) {
    err = std::string("invalid config path: ") + e.what();
    return false;
  }
  if (!in) {
    err = "cannot open config: " + path;
    return false;
  }
  out = AppConfig{};
  out.screens.clear();
  std::string line;
  ScreenRect* cur = nullptr;
  enum class Section { App, Screen, Trusted, Unknown } sec = Section::App;
  bool firstLine = true;

  while (std::getline(in, line)) {
    if (firstLine) {
      firstLine = false;
      // Strip UTF-8 BOM if present (common when edited in Windows Notepad).
      if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
    }
    std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') continue;
    if (t.front() == '[') {
      size_t close = t.rfind(']');
      std::string head = trim(t.substr(1, close == std::string::npos ? std::string::npos : close - 1));
      bool isScreenSec = (head == "screen") ||
                         (head.size() > 6 && head.rfind("screen", 0) == 0 &&
                          std::isspace(static_cast<unsigned char>(head[6])));
      if (isScreenSec) {
        sec = Section::Screen;
        ScreenRect s;
        size_t q1 = head.find('"');
        size_t q2 = head.rfind('"');
        if (q1 != std::string::npos && q2 > q1) {
          s.name = unescapeIniString(head.substr(q1 + 1, q2 - q1 - 1));
        } else if (head.size() > 6) {
          s.name = trim(head.substr(6));
        }
        out.screens.push_back(s);
        cur = &out.screens.back();
      } else if (head == "trusted") {
        sec = Section::Trusted;
        cur = nullptr;
      } else if (head == "app") {
        sec = Section::App;
        cur = nullptr;
      } else {
        // Ignore unknown sections rather than polluting [app] or [trusted].
        sec = Section::Unknown;
        cur = nullptr;
      }
      continue;
    }

    std::string k, v;
    if (!parseKeyValueLine(t, k, v)) continue;
    int iv = 0;
    double dv = 0.0;

    if (sec == Section::App) {
      if (k == "role") out.role = roleFromString(v);
      else if (k == "name") out.name = v;
      else if (k == "listen") out.listenHost = v;
      else if (k == "networkInterface") out.networkInterface = v;
      else if (k == "port") { if (parseIntStrict(v, iv)) out.port = iv; }
      else if (k == "serverHost") out.serverHost = v;
      else if (k == "serverPort") { if (parseIntStrict(v, iv)) out.serverPort = iv; }
      else if (k == "backend") out.backend = (v == "null" ? Backend::Null : Backend::Real);
      else if (k == "clipboard") out.clipboardSync = parseBool(v, true);
      else if (k == "clipboardMaxMB") { if (parseIntStrict(v, iv)) out.clipboardMaxMB = iv; }
      else if (k == "clipSyncText") out.clipSyncText = parseBool(v, true);
      else if (k == "clipSyncImage") out.clipSyncImage = parseBool(v, true);
      else if (k == "clipSyncFiles") out.clipSyncFiles = parseBool(v, true);
      else if (k == "clipLazy") out.clipLazy = parseBool(v, false);
      else if (k == "clipLazyThresholdKB") { if (parseIntStrict(v, iv)) out.clipLazyThresholdKB = iv; }
      else if (k == "deadCornerPx") { if (parseIntStrict(v, iv)) out.deadCornerPx = iv; }
      else if (k == "switchDelayMs") { if (parseIntStrict(v, iv)) out.switchDelayMs = iv; }
      else if (k == "switchRequireMod") out.switchRequireMod = parseBool(v, false);
      else if (k == "doubleTapEdge") out.doubleTapEdge = parseBool(v, false);
      else if (k == "hotkeys") out.hotkeysEnabled = parseBool(v, true);
      else if (k == "autoStartSharing") out.autoStartSharing = parseBool(v, false);
      else if (k == "launchAtLogin") out.launchAtLogin = parseBool(v, false);
      else if (k == "closeToTray") out.closeToTray = parseBool(v, true);
      else if (k == "wakeOnEnter") out.wakeOnEnter = parseBool(v, true);
      else if (k == "visualSwitchCue") out.visualSwitchCue = parseBool(v, true);
      else if (k == "dragDrop") out.dragDropEnabled = parseBool(v, true);
      else if (k == "windowsService") out.useWindowsService = parseBool(v, true);
      else if (k == "language") out.language = v;
      else if (k == "encryption") out.encryptionEnabled = parseBool(v, true);
      else if (k == "requirePairing") out.requirePairing = parseBool(v, false);
      else if (k == "pairingPin") out.pairingPin = v;
      else if (k == "identityKeyPath") out.identityKeyPath = v;
      else if (k == "discovery") out.discoveryEnabled = parseBool(v, true);
      else if (k == "discoveryPort") { if (parseIntStrict(v, iv)) out.discoveryPort = iv; }
    } else if (sec == Section::Screen && cur) {
      if (k == "x") { if (parseIntStrict(v, iv)) cur->x = iv; }
      else if (k == "y") { if (parseIntStrict(v, iv)) cur->y = iv; }
      else if (k == "w") { if (parseIntStrict(v, iv)) cur->w = iv; }
      else if (k == "h") { if (parseIntStrict(v, iv)) cur->h = iv; }
      else if (k == "ip") cur->ip = v;
      else if (k == "port") { if (parseIntStrict(v, iv)) cur->port = iv; }
      else if (k == "host") cur->isHost = parseBool(v, false);
      else if (k == "swapCmdCtrl") cur->swapCmdCtrl = parseBool(v, false);
      else if (k == "invertScrollV") cur->invertScrollV = parseBool(v, false);
      else if (k == "invertScrollH") cur->invertScrollH = parseBool(v, false);
      else if (k == "mouseScale") {
        if (parseDoubleLocaleIndependent(v, dv)) cur->mouseScale = std::clamp(dv, 0.25, 4.0);
      }
    } else if (sec == Section::Trusted) {
      if (isValidScreenName(k) && !v.empty()) out.trustedPeers[k] = v;
    }
  }

  if (!isValidScreenName(out.name)) out.name = defaultConfig().name;
  if (out.port <= 0 || out.port > 65535) out.port = 24800;
  if (out.serverPort <= 0 || out.serverPort > 65535) out.serverPort = out.port;
  if (out.discoveryPort <= 0 || out.discoveryPort > 65535) out.discoveryPort = 24801;
  out.clipboardMaxMB = std::clamp(out.clipboardMaxMB, 1, 1024);
  out.clipLazyThresholdKB = std::clamp(out.clipLazyThresholdKB, 16, 65536);
  out.deadCornerPx = std::clamp(out.deadCornerPx, 0, 300);
  out.switchDelayMs = std::clamp(out.switchDelayMs, 0, 2000);
  out.language = normalizeLanguage(out.language);

  // Deduplicate screens, reject empty/invalid screen names, and clamp geometry bounds.
  std::vector<ScreenRect> cleanScreens;
  std::set<std::string> seenNames;
  constexpr int kMaxCoord = 1000000;
  constexpr int kMaxDim = 32768;
  bool hasHost = false;
  for (auto& s : out.screens) {
    if (!isValidScreenName(s.name)) continue;
    s.x = std::clamp(s.x, -kMaxCoord, kMaxCoord);
    s.y = std::clamp(s.y, -kMaxCoord, kMaxCoord);
    if (s.w <= 0 || s.w > kMaxDim) s.w = 1920;
    if (s.h <= 0 || s.h > kMaxDim) s.h = 1080;
    if (s.port <= 0 || s.port > 65535) s.port = out.port;
    if (!std::isfinite(s.mouseScale) || s.mouseScale < 0.25 || s.mouseScale > 4.0) s.mouseScale = 1.0;
    if (s.isHost) {
      if (!hasHost) {
        hasHost = true;
        s.name = out.name;
      } else {
        s.isHost = false;
      }
    }
    if (!seenNames.insert(s.name).second) continue;
    cleanScreens.push_back(std::move(s));
  }
  out.screens = std::move(cleanScreens);

  if (out.screens.empty()) {
    ScreenRect host;
    host.name = out.name;
    host.port = out.port;
    host.isHost = true;
    out.screens.push_back(host);
  } else if (!hasHost) {
    out.screens[0].isHost = true;
    out.screens[0].name = out.name;
  }
  return true;
}

bool saveConfig(const std::string& path, const AppConfig& cfg, std::string& err) {
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << "# OpenSynergy configuration\n[app]\n";
  oss << "role=" << roleToString(cfg.role) << "\n";
  oss << "name=" << formatIniValue(cfg.name) << "\n";
  oss << "listen=" << formatIniValue(cfg.listenHost) << "\n";
  oss << "networkInterface=" << formatIniValue(cfg.networkInterface) << "\n";
  oss << "port=" << cfg.port << "\n";
  oss << "serverHost=" << formatIniValue(cfg.serverHost) << "\n";
  oss << "serverPort=" << cfg.serverPort << "\n";
  oss << "backend=" << backendToString(cfg.backend) << "\n";
  oss << "clipboard=" << (cfg.clipboardSync ? 1 : 0) << "\n";
  oss << "clipboardMaxMB=" << cfg.clipboardMaxMB << "\n";
  oss << "clipSyncText=" << (cfg.clipSyncText ? 1 : 0) << "\n";
  oss << "clipSyncImage=" << (cfg.clipSyncImage ? 1 : 0) << "\n";
  oss << "clipSyncFiles=" << (cfg.clipSyncFiles ? 1 : 0) << "\n";
  oss << "clipLazy=" << (cfg.clipLazy ? 1 : 0) << "\n";
  oss << "clipLazyThresholdKB=" << cfg.clipLazyThresholdKB << "\n";
  oss << "deadCornerPx=" << cfg.deadCornerPx << "\n";
  oss << "switchDelayMs=" << cfg.switchDelayMs << "\n";
  oss << "switchRequireMod=" << (cfg.switchRequireMod ? 1 : 0) << "\n";
  oss << "doubleTapEdge=" << (cfg.doubleTapEdge ? 1 : 0) << "\n";
  oss << "hotkeys=" << (cfg.hotkeysEnabled ? 1 : 0) << "\n";
  oss << "autoStartSharing=" << (cfg.autoStartSharing ? 1 : 0) << "\n";
  oss << "launchAtLogin=" << (cfg.launchAtLogin ? 1 : 0) << "\n";
  oss << "closeToTray=" << (cfg.closeToTray ? 1 : 0) << "\n";
  oss << "wakeOnEnter=" << (cfg.wakeOnEnter ? 1 : 0) << "\n";
  oss << "visualSwitchCue=" << (cfg.visualSwitchCue ? 1 : 0) << "\n";
  oss << "dragDrop=" << (cfg.dragDropEnabled ? 1 : 0) << "\n";
  oss << "windowsService=" << (cfg.useWindowsService ? 1 : 0) << "\n";
  oss << "language=" << normalizeLanguage(cfg.language) << "\n";
  oss << "encryption=" << (cfg.encryptionEnabled ? 1 : 0) << "\n";
  oss << "requirePairing=" << (cfg.requirePairing ? 1 : 0) << "\n";
  if (!cfg.pairingPin.empty()) oss << "pairingPin=" << formatIniValue(cfg.pairingPin) << "\n";
  if (!cfg.identityKeyPath.empty()) oss << "identityKeyPath=" << formatIniValue(cfg.identityKeyPath) << "\n";
  oss << "discovery=" << (cfg.discoveryEnabled ? 1 : 0) << "\n";
  oss << "discoveryPort=" << cfg.discoveryPort << "\n";

  for (auto& s : cfg.screens) {
    if (!isValidScreenName(s.name)) continue;
    oss << "\n[screen \"" << escapeIniString(s.name) << "\"]\n";
    oss << "x=" << s.x << "\ny=" << s.y << "\nw=" << s.w << "\nh=" << s.h << "\n";
    oss << "ip=" << formatIniValue(s.ip) << "\nport=" << s.port << "\nhost=" << (s.isHost ? 1 : 0) << "\n";
    if (!s.isHost) {
      double ms = (std::isfinite(s.mouseScale) && s.mouseScale >= 0.25 && s.mouseScale <= 4.0) ? s.mouseScale : 1.0;
      oss << "swapCmdCtrl=" << (s.swapCmdCtrl ? 1 : 0) << "\n";
      oss << "invertScrollV=" << (s.invertScrollV ? 1 : 0) << "\n";
      oss << "invertScrollH=" << (s.invertScrollH ? 1 : 0) << "\n";
      oss << "mouseScale=" << ms << "\n";
    }
  }

  if (!cfg.trustedPeers.empty()) {
    oss << "\n[trusted]\n";
    for (const auto& [peer, fp] : cfg.trustedPeers) {
      if (!isValidScreenName(peer) || fp.empty()) continue;
      // Quote and escape trusted peer keys to prevent INI section/key injection.
      oss << "\"" << escapeIniString(peer) << "\"=" << formatIniValue(fp) << "\n";
    }
  }

  const std::string data = oss.str();
  fs::path dst;
  fs::path tmp;
  try {
    dst = fs::u8path(path);
    std::error_code ec;
    if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);

    uint8_t rnd[6]{};
    crypto::randomBytes(rnd, sizeof(rnd));
    tmp = fs::u8path(path + ".tmp." + crypto::toHex(rnd, sizeof(rnd)));
  } catch (const std::exception& e) {
    err = std::string("invalid config path: ") + e.what();
    return false;
  }
  std::error_code ec;

#ifndef _WIN32
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    err = "cannot create temporary config: " + path;
    return false;
  }
  ::fchmod(fd, 0600);
  size_t written = 0;
  bool writeOk = true;
  while (written < data.size()) {
    ssize_t w = ::write(fd, data.data() + written, data.size() - written);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) { writeOk = false; break; }
    written += size_t(w);
  }
  if (writeOk && ::fsync(fd) != 0) writeOk = false;
  ::close(fd);
  if (!writeOk) {
    ::unlink(tmp.c_str());
    err = "write failed: " + path;
    return false;
  }
  if (::rename(tmp.c_str(), dst.c_str()) != 0) {
    ::unlink(tmp.c_str());
    err = "atomic config replace failed: " + path;
    return false;
  }
#else
  {
    std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
    if (!o) {
      err = "cannot write config: " + path;
      return false;
    }
    o.write(data.data(), std::streamsize(data.size()));
    o.flush();
    if (!o) {
      o.close();
      fs::remove(tmp, ec);
      err = "write failed: " + path;
      return false;
    }
  }
  bool moved = false;
  for (int attempt = 0; attempt < 5; ++attempt) {
    if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      moved = true;
      break;
    }
    Sleep(20);
  }
  if (!moved) {
    fs::remove(tmp, ec);
    err = "atomic config replace failed: " + path;
    return false;
  }
#endif
  return true;
}

}  // namespace osyn
