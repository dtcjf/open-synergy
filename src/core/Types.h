#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace osyn {

enum class Role { Server, Client };
enum class Backend { Real, Null };

struct MonitorRect {
  int x = 0, y = 0, w = 1920, h = 1080;
  bool primary = true;
};

struct ScreenRect {
  std::string name;
  int x = 0, y = 0, w = 1920, h = 1080;
  std::string ip;      // note / discovered address
  int port = 24800;
  bool isHost = false;

  // Per-client ergonomics (P1):
  bool swapCmdCtrl = false;     // swap Ctrl <-> Cmd/Win when controlling this screen
  bool invertScrollV = false;   // flip vertical wheel direction (macOS natural scroll <-> Windows)
  bool invertScrollH = false;   // flip horizontal wheel direction
  double mouseScale = 1.0;      // relative cursor speed multiplier (0.25 .. 4.0)

  // Multi-monitor metadata (P2, populated dynamically at runtime):
  std::vector<MonitorRect> monitors;
};

struct AppConfig {
  Role role = Role::Server;
  std::string name = "MyComputer";
  std::string listenHost = "0.0.0.0";
  int port = 24800;
  std::string serverHost = "127.0.0.1";  // client role: address of the server (host machine)
  int serverPort = 24800;
  Backend backend = Backend::Real;

  // Clipboard sync (P0/P1/P2):
  bool clipboardSync = true;       // master toggle
  int clipboardMaxMB = 100;        // per-transfer size limit (1..1024 MB)
  bool clipSyncText = true;
  bool clipSyncImage = true;
  bool clipSyncFiles = true;
  bool clipLazy = false;           // metadata-first lazy transfer for large items
  int clipLazyThresholdKB = 512;   // items larger than this announce metadata first when clipLazy=true

  // Edge switching & anti-accident (P1):
  int deadCornerPx = 0;            // dead zone at screen corners (e.g. 40 px)
  int switchDelayMs = 0;           // dwell time at edge before crossing (ms, 0..1000)
  bool switchRequireMod = false;   // require holding Alt/Ctrl to cross edges
  bool doubleTapEdge = false;      // require touching edge twice within 350ms

  // Hotkeys (P1):
  bool hotkeysEnabled = true;      // ScrollLock = lock screen, Ctrl+Alt+Esc = return host, Ctrl+Alt+1..9/Arrows = switch

  // UX & Startup (P1/P2/P3):
  bool autoStartSharing = false;
  bool launchAtLogin = false;
  bool closeToTray = true;
  bool wakeOnEnter = true;
  bool visualSwitchCue = true;
  bool dragDropEnabled = true;
  std::string language = "auto";   // "auto", "zh", "en"

  // Security & Discovery (P2):
  bool encryptionEnabled = true;   // Noise_XX (X25519 + ChaCha20-Poly1305)
  bool requirePairing = false;     // require PIN or trusted peer list
  std::string pairingPin;          // 6-digit PIN (auto-generated if empty when requirePairing=true)
  std::string identityKeyPath;     // default alongside config file
  std::map<std::string, std::string> trustedPeers;  // peerName -> fingerprint
  bool discoveryEnabled = true;
  int discoveryPort = 24801;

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
  ScreenRect* findScreen(const std::string& n) {
    for (auto& s : screens) if (s.name == n) return &s;
    return nullptr;
  }
};

inline std::string roleToString(Role r) { return r == Role::Server ? "server" : "client"; }
inline Role roleFromString(const std::string& s) { return s == "client" ? Role::Client : Role::Server; }
inline std::string backendToString(Backend b) { return b == Backend::Null ? "null" : "real"; }

}  // namespace osyn
