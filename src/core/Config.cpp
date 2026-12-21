#include "Config.h"
#include <cstdio>
#include <fstream>
#include <sstream>

namespace osyn {
namespace {
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}
}  // namespace

AppConfig defaultConfig() {
  AppConfig c;
#ifdef __APPLE__
  c.name = "MacPC";
#elif defined(_WIN32)
  c.name = "WinPC";
#else
  c.name = "MyComputer";
#endif
  c.screens.push_back(ScreenRect{c.name, 0, 0, 1920, 1080, "", c.port, true});
  return c;
}

bool loadConfig(const std::string& path, AppConfig& out, std::string& err) {
  std::ifstream in(path);
  if (!in) { err = "cannot open config: " + path; return false; }
  out = AppConfig{};
  out.screens.clear();
  std::string line;
  ScreenRect* cur = nullptr;
  bool inApp = true;
  while (std::getline(in, line)) {
    std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') continue;
    if (!t.empty() && t.front() == '[') {
      size_t close = t.find(']');
      std::string head = t.substr(1, close == std::string::npos ? std::string::npos : close - 1);
      head = trim(head);
      if (head.rfind("screen", 0) == 0) {
        inApp = false;
        ScreenRect s;
        size_t q1 = head.find('"');
        size_t q2 = head.rfind('"');
        s.name = (q1 != std::string::npos && q2 > q1) ? head.substr(q1 + 1, q2 - q1 - 1) : trim(head.substr(6));
        out.screens.push_back(s);
        cur = &out.screens.back();
      } else {
        inApp = true; cur = nullptr;
      }
      continue;
    }
    size_t eq = t.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(t.substr(0, eq));
    std::string v = trim(t.substr(eq + 1));
    if (inApp) {
      if (k == "role") out.role = roleFromString(v);
      else if (k == "name") out.name = v;
      else if (k == "listen") out.listenHost = v;
      else if (k == "port") out.port = std::atoi(v.c_str());
      else if (k == "serverHost") out.serverHost = v;
      else if (k == "serverPort") out.serverPort = std::atoi(v.c_str());
      else if (k == "backend") out.backend = (v == "null" ? Backend::Null : Backend::Real);
      else if (k == "clipboard") out.clipboardSync = !(v == "0" || v == "false" || v == "off");
      else if (k == "clipboardMaxMB") out.clipboardMaxMB = std::atoi(v.c_str());
    } else if (cur) {
      if (k == "x") cur->x = std::atoi(v.c_str());
      else if (k == "y") cur->y = std::atoi(v.c_str());
      else if (k == "w") cur->w = std::atoi(v.c_str());
      else if (k == "h") cur->h = std::atoi(v.c_str());
      else if (k == "ip") cur->ip = v;
      else if (k == "port") cur->port = std::atoi(v.c_str());
      else if (k == "host") cur->isHost = (v == "1" || v == "true");
    }
  }
  if (out.name.empty()) out.name = defaultConfig().name;
  if (out.port <= 0 || out.port > 65535) out.port = 24800;
  if (out.serverPort <= 0 || out.serverPort > 65535) out.serverPort = out.port;
  if (out.clipboardMaxMB <= 0) out.clipboardMaxMB = 100;
  if (out.clipboardMaxMB > 1024) out.clipboardMaxMB = 1024;
  if (out.screens.empty()) out.screens.push_back(ScreenRect{out.name, 0, 0, 1920, 1080, "", out.port, true});
  // Ensure exactly one named host screen exists and all screens have valid dimensions.
  bool hasHost = false;
  for (auto& s : out.screens) {
    if (s.w <= 0) s.w = 1920;
    if (s.h <= 0) s.h = 1080;
    if (s.port <= 0 || s.port > 65535) s.port = out.port;
    if (s.isHost) {
      if (!hasHost) hasHost = true;
      else s.isHost = false;
    }
  }
  if (!hasHost) { out.screens[0].isHost = true; }
  for (auto& s : out.screens) if (s.isHost) s.name = out.name;
  return true;
}

bool saveConfig(const std::string& path, const AppConfig& cfg, std::string& err) {
  std::ofstream o(path, std::ios::trunc);
  if (!o) { err = "cannot write config: " + path; return false; }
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
  for (auto& s : cfg.screens) {
    o << "\n[screen \"" << s.name << "\"]\n";
    o << "x=" << s.x << "\ny=" << s.y << "\nw=" << s.w << "\nh=" << s.h << "\n";
    o << "ip=" << s.ip << "\nport=" << s.port << "\nhost=" << (s.isHost ? 1 : 0) << "\n";
  }
  if (!o) { err = "write failed: " + path; return false; }
  return true;
}

}  // namespace osyn
