#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace osyn {

enum class Role { Server, Client };
enum class Backend { Real, Null };

struct ScreenRect {
  std::string name;
  int x = 0, y = 0, w = 1920, h = 1080;
  std::string ip;      // for clients: address the server connects to is unused; client uses serverHost
  int port = 24800;
  bool isHost = false;
};

struct AppConfig {
  Role role = Role::Server;
  std::string name = "MyComputer";
  std::string listenHost = "0.0.0.0";
  int port = 24800;
  std::string serverHost = "127.0.0.1";  // client role: address of the server (host machine)
  int serverPort = 24800;
  Backend backend = Backend::Real;
  bool clipboardSync = true;   // share clipboard (text / images / files) between machines
  int clipboardMaxMB = 100;    // per-transfer size limit
  std::vector<ScreenRect> screens;  // includes the host screen (isHost == true)

  const ScreenRect* hostScreen() const {
    for (auto& s : screens) if (s.isHost) return &s;
    return screens.empty() ? nullptr : &screens[0];
  }
  ScreenRect* hostScreen() {
    for (auto& s : screens) if (s.isHost) return &s;
    return screens.empty() ? nullptr : &screens[0];
  }
  const ScreenRect* findScreen(const std::string& n) const {
    for (auto& s : screens) if (s.name == n) return &s;
    return nullptr;
  }
};

inline std::string roleToString(Role r) { return r == Role::Server ? "server" : "client"; }
inline Role roleFromString(const std::string& s) { return s == "client" ? Role::Client : Role::Server; }
inline std::string backendToString(Backend b) { return b == Backend::Null ? "null" : "real"; }

}  // namespace osyn
