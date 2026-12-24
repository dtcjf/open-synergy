#include "GuiModel.h"
#include "GuiHelpText.h"
#include "I18n.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace osyn::ui {

namespace {
#ifdef __APPLE__
std::string xmlEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (char c : s) {
    switch (c) {
      case '&':  out += "&amp;"; break;
      case '<':  out += "&lt;"; break;
      case '>':  out += "&gt;"; break;
      case '"':  out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default:   out.push_back(c); break;
    }
  }
  return out;
}
#endif
}  // namespace

CanvasTransform computeCanvasTransform(const std::vector<ScreenRect>& screens,
                                       double canvasWidth, double canvasHeight, double padPx) {
  CanvasTransform tf;
  double minX = 0, minY = 0, maxX = 1920, maxY = 1080;
  double maxScreenW = 1920, maxScreenH = 1080;
  if (!screens.empty()) {
    bool first = true;
    maxScreenW = 0;
    maxScreenH = 0;
    for (const auto& s : screens) {
      if (first) {
        minX = s.x; minY = s.y; maxX = s.x + s.w; maxY = s.y + s.h;
        first = false;
      }
      minX = std::min(minX, double(s.x));
      minY = std::min(minY, double(s.y));
      maxX = std::max(maxX, double(s.x + s.w));
      maxY = std::max(maxY, double(s.y + s.h));
      maxScreenW = std::max(maxScreenW, double(s.w));
      maxScreenH = std::max(maxScreenH, double(s.h));
    }
    if (screens.size() == 1) {
      const auto& h = screens[0];
      maxX = std::max(maxX, double(h.x + h.w + std::max(1000, h.w)));
    }
  }
  double spanW = std::max(100.0, maxX - minX);
  double spanH = std::max(100.0, maxY - minY);
  double marginX = std::max(spanW * 0.25, maxScreenW * 0.60);
  double marginY = std::max(spanH * 0.25, maxScreenH * 0.60);
  minX -= marginX; maxX += marginX;
  minY -= marginY; maxY += marginY;

  double availW = std::max(20.0, canvasWidth - padPx * 2.0);
  double availH = std::max(20.0, canvasHeight - padPx * 2.0);
  double sx = availW / (maxX - minX);
  double sy = availH / (maxY - minY);
  tf.scale = std::max(1e-4, std::min(sx, sy));
  double usedW = (maxX - minX) * tf.scale;
  double usedH = (maxY - minY) * tf.scale;
  double extraX = (availW - usedW) * 0.5 / tf.scale;
  double extraY = (availH - usedH) * 0.5 / tf.scale;
  tf.ox = int(std::lround(minX - extraX));
  tf.oy = int(std::lround(minY - extraY));
  return tf;
}

int hitTestCanvas(const std::vector<ScreenRect>& screens, const CanvasTransform& tf,
                  double padPx, double viewX, double viewY, double minVisualPx) {
  if (tf.scale <= 0.0) return -1;
  double minVis = std::max(0.0, minVisualPx);
  for (int i = int(screens.size()) - 1; i >= 0; --i) {
    const auto& s = screens[size_t(i)];
    double rx = padPx + (double(s.x) - double(tf.ox)) * tf.scale;
    double ry = padPx + (double(s.y) - double(tf.oy)) * tf.scale;
    double rw = std::max(minVis, double(s.w) * tf.scale);
    double rh = std::max(minVis, double(s.h) * tf.scale);
    if (viewX >= rx && viewX < rx + rw && viewY >= ry && viewY < ry + rh) return i;
  }
  return -1;
}

namespace {
int adaptiveSnapDistance(double scale) {
  if (scale <= 0.0) return 90;
  return std::clamp(int(std::lround(12.0 / scale)), 48, 180);
}
}  // namespace

void LayoutDragSession::reset() {
  draggingIndex = -1;
  tf = CanvasTransform{};
  startViewX = 0.0;
  startViewY = 0.0;
  startScreenX = 0;
  startScreenY = 0;
  moved = false;
}

int LayoutDragSession::begin(const std::vector<ScreenRect>& screens, const CanvasTransform& canvasTf,
                             double padPx, double viewX, double viewY, double minVisualPx) {
  reset();
  int hit = hitTestCanvas(screens, canvasTf, padPx, viewX, viewY, minVisualPx);
  if (hit < 0 || size_t(hit) >= screens.size() || canvasTf.scale <= 0.0) return -1;
  draggingIndex = hit;
  tf = canvasTf;
  startViewX = viewX;
  startViewY = viewY;
  startScreenX = screens[size_t(hit)].x;
  startScreenY = screens[size_t(hit)].y;
  moved = false;
  return hit;
}

bool LayoutDragSession::update(std::vector<ScreenRect>& screens, double viewX, double viewY) {
  if (!active() || size_t(draggingIndex) >= screens.size() || tf.scale <= 0.0) return false;
  double dxView = viewX - startViewX;
  double dyView = viewY - startViewY;
  if (!moved && (std::abs(dxView) >= 2.0 || std::abs(dyView) >= 2.0)) {
    moved = true;
  }
  if (!moved) return false;

  auto& s = screens[size_t(draggingIndex)];
  s.x = startScreenX + int(std::lround(dxView / tf.scale));
  s.y = startScreenY + int(std::lround(dyView / tf.scale));
  osyn::snapScreenToNeighbors(screens, size_t(draggingIndex), adaptiveSnapDistance(tf.scale), false);
  return true;
}

bool LayoutDragSession::finish(std::vector<ScreenRect>& screens) {
  if (!active()) return false;
  int idx = draggingIndex;
  bool didMove = moved;
  double scale = tf.scale;
  reset();
  if (!didMove || idx < 0 || size_t(idx) >= screens.size()) return false;
  osyn::snapScreenToNeighbors(screens, size_t(idx), adaptiveSnapDistance(scale), true);
  return true;
}

bool LayoutDragSession::cancel(std::vector<ScreenRect>& screens) {
  if (!active()) return false;
  int idx = draggingIndex;
  bool didMove = moved;
  int origX = startScreenX;
  int origY = startScreenY;
  reset();
  if (didMove && idx >= 0 && size_t(idx) < screens.size()) {
    screens[size_t(idx)].x = origX;
    screens[size_t(idx)].y = origY;
    return true;
  }
  return false;
}

bool placeClientRelativeToHost(std::vector<ScreenRect>& screens, int selectedIndex, Direction dir) {
  if (selectedIndex < 0 || selectedIndex >= int(screens.size())) return false;
  if (screens[size_t(selectedIndex)].isHost) return false;
  const ScreenRect* h = nullptr;
  for (const auto& sc : screens) if (sc.isHost) { h = &sc; break; }
  if (!h) return false;

  ScreenRect hostCopy = *h;
  ScreenRect& s = screens[size_t(selectedIndex)];
  switch (dir) {
    case Direction::Left:
      s.x = hostCopy.x - s.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case Direction::Right:
      s.x = hostCopy.x + hostCopy.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case Direction::Up:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y - s.h;
      break;
    case Direction::Down:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y + hostCopy.h;
      break;
    default:
      return false;
  }
  snapScreenToNeighbors(screens, size_t(selectedIndex), 60, true);
  return true;
}

int addOrUpdateClientScreen(AppConfig& cfg, const std::string& name, const std::string& ip,
                            bool& wasUpdated, std::string& err) {
  wasUpdated = false;
  if (name.empty()) {
    err = i18n::tr("请先输入被控机的名称（须与被控机端的「本机名称」一致）。",
                   "Please enter a client name matching the client's This PC name.");
    return -1;
  }
  if (!isValidScreenName(name)) {
    err = i18n::tr("被控机名称包含非法控制字符或超过 255 字节。",
                   "Client name contains invalid control characters or exceeds 255 bytes.");
    return -1;
  }
  if (const ScreenRect* h = cfg.hostScreen(); h && name == h->name) {
    err = i18n::tr("被控机名称不能与本机（主机）名称相同。",
                   "Client name cannot be the same as the Host name.");
    return -1;
  }
  for (size_t i = 0; i < cfg.screens.size(); ++i) {
    auto& e = cfg.screens[i];
    if (!e.isHost && e.name == name) {
      e.ip = ip;
      e.port = cfg.port;
      wasUpdated = true;
      return int(i);
    }
  }
  const ScreenRect* h = cfg.hostScreen();
  ScreenRect s;
  s.name = name;
  s.ip = ip;
  s.x = h ? h->x + h->w : 1920;
  s.y = h ? h->y : 0;
  s.w = 1920;
  s.h = 1080;
  s.port = cfg.port;
  s.isHost = false;
  cfg.screens.push_back(s);
  size_t idx = cfg.screens.size() - 1;
  snapScreenToNeighbors(cfg.screens, idx, 120, true);
  return int(idx);
}

bool removeClientScreen(AppConfig& cfg, int index, std::string& removedName, std::string& err) {
  if (index < 0 || index >= int(cfg.screens.size())) {
    err = i18n::tr("未选中任何被控机。", "No client selected.");
    return false;
  }
  if (cfg.screens[size_t(index)].isHost) {
    err = i18n::tr("无法删除本机（主机）屏幕。", "Cannot remove the Host screen.");
    return false;
  }
  removedName = cfg.screens[size_t(index)].name;
  cfg.screens.erase(cfg.screens.begin() + index);
  return true;
}

void sanitizeAppConfig(AppConfig& cfg, const std::string& defaultName) {
  if (!isValidScreenName(cfg.name)) cfg.name = defaultName;
  if (cfg.port <= 0 || cfg.port > 65535) cfg.port = 24800;
  // Preserve independent serverPort when valid (only fall back to cfg.port when invalid).
  if (cfg.serverPort <= 0 || cfg.serverPort > 65535) cfg.serverPort = cfg.port;
  if (cfg.discoveryPort <= 0 || cfg.discoveryPort > 65535) cfg.discoveryPort = 24801;
  if (cfg.serverHost.empty()) cfg.serverHost = "127.0.0.1";
  cfg.clipboardMaxMB = std::clamp(cfg.clipboardMaxMB, 1, 1024);
  cfg.clipLazyThresholdKB = std::clamp(cfg.clipLazyThresholdKB, 16, 102400);
  cfg.deadCornerPx = std::clamp(cfg.deadCornerPx, 0, 300);
  cfg.switchDelayMs = std::clamp(cfg.switchDelayMs, 0, 2000);
  cfg.language = osyn::normalizeLanguage(cfg.language);
  if (ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}

std::string defaultIdentityKeyPath(const std::string& configPathUtf8) {
  if (configPathUtf8.empty()) return ".open-synergy.key";
  try {
    fs::path p = fs::u8path(configPathUtf8);
    return (p.parent_path() / ".open-synergy.key").u8string();
  } catch (...) {
    return ".open-synergy.key";
  }
}

bool applyLaunchAtLogin(bool enabled, const std::string& executablePathUtf8, std::string& err) {
#ifdef __APPLE__
  const char* home = std::getenv("HOME");
  if (!home || !*home) { err = "HOME not set"; return false; }
  fs::path agentsDir = fs::path(home) / "Library" / "LaunchAgents";
  fs::path plistPath = agentsDir / "org.open-synergy.app.plist";
  std::error_code ec;
  if (!enabled) {
    fs::remove(plistPath, ec);
    if (ec) { err = "cannot remove LaunchAgent plist: " + ec.message(); return false; }
    return true;
  }
  if (executablePathUtf8.empty()) { err = "empty executable path"; return false; }
  fs::create_directories(agentsDir, ec);
  if (ec) { err = "cannot create LaunchAgents directory: " + ec.message(); return false; }
  std::ofstream out(plistPath, std::ios::trunc);
  if (!out) { err = "cannot write LaunchAgent plist"; return false; }
  out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
         "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
      << "<plist version=\"1.0\">\n<dict>\n"
      << "  <key>Label</key><string>org.open-synergy.app</string>\n"
      << "  <key>ProgramArguments</key><array><string>" << xmlEscape(executablePathUtf8) << "</string></array>\n"
      << "  <key>RunAtLoad</key><true/>\n"
      << "</dict>\n</plist>\n";
  out.flush();
  if (!out) { err = "error flushing LaunchAgent plist"; return false; }
  return true;
#elif defined(_WIN32)
  HKEY hk = nullptr;
  LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                            0, nullptr, 0, KEY_SET_VALUE, nullptr, &hk, nullptr);
  if (rc != ERROR_SUCCESS) { err = "RegCreateKeyEx failed"; return false; }
  if (!enabled) {
    RegDeleteValueW(hk, L"OpenSynergy");
    RegCloseKey(hk);
    return true;
  }
  if (executablePathUtf8.empty() || executablePathUtf8.size() > size_t(INT_MAX)) {
    RegCloseKey(hk);
    err = "empty or invalid executable path";
    return false;
  }
  int need = MultiByteToWideChar(CP_UTF8, 0, executablePathUtf8.data(), int(executablePathUtf8.size()), nullptr, 0);
  if (need <= 0) {
    RegCloseKey(hk);
    err = "UTF-8 to UTF-16 conversion failed";
    return false;
  }
  std::wstring wpath(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, executablePathUtf8.data(), int(executablePathUtf8.size()), &wpath[0], need);
  std::wstring val = L"\"" + wpath + L"\"";
  rc = RegSetValueExW(hk, L"OpenSynergy", 0, REG_SZ,
                      reinterpret_cast<const BYTE*>(val.c_str()),
                      DWORD((val.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(hk);
  if (rc != ERROR_SUCCESS) { err = "RegSetValueEx failed"; return false; }
  return true;
#else
  (void)enabled; (void)executablePathUtf8; (void)err;
  return true;
#endif
}

std::string localizedFullHelpBody() {
  if (i18n::isChinese()) return std::string(kFullHelpBody);
  return
      "OpenSynergy 0.0.4 — User Guide\n\n"
      "[1. Overview]\n"
      "OpenSynergy is a lightweight, zero-dependency LAN software KVM for macOS, Windows (7 SP1 x86 & 10/11 x64), and Linux (X11).\n"
      "- Host (Server): The machine with your physical keyboard & mouse. Manages layout, security pairing, and switches focus at shared green edges.\n"
      "- Client: Connects to the Host (manually or via LAN Auto-Discovery) and injects input.\n\n"
      "[2. Security & LAN Auto-Discovery]\n"
      "- End-to-End Encryption: Enabled by default using OSE2 (Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305) with persistent 256-bit identity pinning.\n"
      "- Pairing PIN / One-Click Approval: Enable Pairing Mode to require a 6-digit PIN or approve incoming clients in one click.\n"
      "- LAN Discovery: Clients automatically discover active Hosts on the same LAN and follow DHCP IP changes.\n\n"
      "[3. Daily KVM Ergonomics & Hotkeys]\n"
      "- Per-Client Options: Swap Ctrl <-> Cmd (ideal for macOS <-> Windows), invert vertical/horizontal scroll, adjust cursor speed scale.\n"
      "- Anti-Accident Switching: Configure Dead Corners (px), Edge Switch Delay (ms), Require Alt/Ctrl, or Double-Tap Edge.\n"
      "- Global Hotkeys (Host):\n"
      "    * Ctrl+Alt+Esc: Emergency return to Host & release all keys\n"
      "    * Ctrl+Alt+1..9: Jump directly to screen #1..#9\n"
      "    * Ctrl+Alt+Arrows: Jump to adjacent screen\n"
      "- Mouse 4/5 (Back/Forward), Media keys, Smooth trackpad scrolling, Multi-monitor virtual desktop, and Wake-on-Enter are built in.\n\n"
      "[4. Streaming Clipboard & Cross-Machine Drag-and-Drop]\n"
      "- Clipboard files stream directly between disk and socket (low RAM even on 32-bit Windows 7), with per-type filters, live progress/cancel, and optional Lazy (metadata-first) mode.\n"
      "- Drag files across a shared green edge while holding left click to stream them to the target machine.\n\n"
      "[5. Language, System Tray, Autostart & Windows Lock-Screen Service]\n"
      "- Language Settings: Switch live between System Auto, Simplified Chinese (简体中文), and English from the Main Window, Settings window, Config -> Language menu, or Menu Bar / System Tray. All windows and menus update immediately and persist automatically.\n"
      "- Closing the main window minimizes to the macOS Menu Bar / Windows System Tray when enabled.\n"
      "- On Windows, Start Sharing runs via the LocalSystem Lock-Screen Service by default (configurable in Settings) and streams live connection status and logs to the main window so Lock Screen (Win+L), Sign-In, and UAC prompts stay controllable.";
}

}  // namespace osyn::ui
