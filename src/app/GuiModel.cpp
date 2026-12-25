#include "GuiModel.h"
#include "Clipboard.h"
#include "GuiHelpText.h"
#include "I18n.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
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
      "OpenSynergy 0.0.6 — User Guide\n\n"
      "[1. Overview]\n"
      "OpenSynergy is a lightweight, zero-dependency LAN software KVM for macOS, Windows (7 SP1 x86 & 10/11 x64), and Linux (X11).\n"
      "- Host (Server): The machine with your physical keyboard & mouse. Manages layout, security pairing, and switches focus at shared green edges.\n"
      "- Client: Connects to the Host (manually or via LAN Auto-Discovery) and injects input.\n\n"
      "[2. Unified Workspace & Menus]\n"
      "- Left Navigation Sidebar (identical on macOS & Windows):\n"
      "    * Overview: Switch Host/Client role, configure Name/Port/Host IP, scan LAN hosts, view E2E fingerprint, and access quick toggles.\n"
      "    * Screens & Devices: Interactive drag-and-snap screen layout canvas, managed device list, and live per-client options (Ctrl<->Cmd swap, scroll inversion, cursor speed).\n"
      "    * Settings: Organized into General, Input & Clipboard, and Security & Advanced tabs.\n"
      "    * Logs: Live diagnostic console with Debug/Info filter, Copy, Clear, and Export.\n"
      "    * Help & Guide: Global shortcuts cheat sheet, full user guide, and config file location.\n"
      "- Top Action Bar & Menu Bar: Save Config and Start/Stop Sharing are always in the top-right header; menus are unified under Service, View, Tools, and Help, alongside the Menu Bar / System Tray icon.\n\n"
      "[3. Security & LAN Auto-Discovery]\n"
      "- End-to-End Encryption: Enabled by default using OSE2 (Noise_XX + CPace-X25519 PAKE + ChaCha20-Poly1305) with persistent 256-bit identity pinning.\n"
      "- Pairing PIN / One-Click Approval: Enable Pairing Mode in Settings -> Security & Advanced to require a 6-digit PIN or approve incoming clients from the top banner in one click.\n"
      "- LAN Discovery: Clients automatically discover active Hosts across all LAN interfaces and follow DHCP or multi-NIC IP changes.\n"
      "- Multi-NIC Support: View and copy any adapter's IP in Overview, bind a specific NIC (including Ethernet, Wi-Fi, Thunderbolt/direct cable, VPN, or virtual adapters) in Settings -> Security & Advanced, or enter comma-separated fallback Host IPs in Client mode.\n\n"
      "[4. Daily KVM Ergonomics & Hotkeys]\n"
      "- Per-Client Options: Swap Ctrl <-> Cmd (ideal for macOS <-> Windows), invert vertical/horizontal scroll, and adjust cursor speed scale in Screens & Devices.\n"
      "- Anti-Accident Switching: Configure Dead Corners (px), Edge Switch Delay (ms), Require Alt/Ctrl, or Double-Tap Edge in Settings -> Input & Clipboard.\n"
      "- Global Hotkeys (Host):\n"
      "    * Ctrl+Alt+Esc: Emergency return to Host & release all keys\n"
      "    * Ctrl+Alt+1..9: Jump directly to screen #1..#9\n"
      "    * Ctrl+Alt+Arrows: Jump to adjacent screen\n"
      "- Mouse 4/5 (Back/Forward), Media keys, Smooth trackpad scrolling, Multi-monitor virtual desktop, and Wake-on-Enter are built in.\n\n"
      "[5. Streaming Clipboard & Cross-Machine Drag-and-Drop]\n"
      "- Clipboard files stream directly between disk and socket (low RAM even on 32-bit Windows 7), with per-type filters, live progress/cancel, and optional Lazy (metadata-first) mode.\n"
      "- Drag files across a shared green edge while holding left click to stream them to the target machine.\n\n"
      "[6. Language Settings, System Tray, Autostart & Windows Lock-Screen Service]\n"
      "- Language Settings: Switch live between System Auto, Simplified Chinese (简体中文), and English from Overview, Settings -> General, View -> Language menu, or Menu Bar / System Tray. All views and menus update immediately and persist automatically.\n"
      "- Closing the main window minimizes to the macOS Menu Bar / Windows System Tray when enabled.\n"
      "- On Windows, Start Sharing runs via the LocalSystem Lock-Screen Service by default (configurable in Settings -> General) and streams live connection status and logs to the main window so Lock Screen (Win+L), Sign-In, and UAC prompts stay controllable.";
}

const char* navPageLabel(NavPage page) {
  switch (page) {
    case NavPage::Overview: return i18n::tr(u8"概览", "Overview");
    case NavPage::Screens:  return i18n::tr(u8"屏幕与设备", "Screens & Devices");
    case NavPage::Settings: return i18n::tr(u8"偏好设置", "Settings");
    case NavPage::Logs:     return i18n::tr(u8"运行日志", "Logs");
    case NavPage::Help:     return i18n::tr(u8"帮助与关于", "Help & Guide");
  }
  return "";
}

const char* navPageTitle(NavPage page) {
  switch (page) {
    case NavPage::Overview: return i18n::tr(u8"概览与连接", "Overview & Connection");
    case NavPage::Screens:  return i18n::tr(u8"屏幕布局与设备", "Screens & Devices");
    case NavPage::Settings: return i18n::tr(u8"偏好设置", "Settings");
    case NavPage::Logs:     return i18n::tr(u8"运行日志", "Runtime Logs");
    case NavPage::Help:     return i18n::tr(u8"使用说明与快捷键", "User Guide & Shortcuts");
  }
  return "";
}

const char* navPageSubtitle(NavPage page) {
  switch (page) {
    case NavPage::Overview:
      return i18n::tr(u8"切换本机角色、配置网络连接、扫描局域网主机并查看实时状态",
                      "Host/client role, network address, LAN discovery, and quick controls");
    case NavPage::Screens:
      return i18n::tr(u8"拖动屏幕排列共享边界，管理受控设备并调整单机映射选项（实时生效）",
                      "Arrange screen edges visually, manage clients, and tune device options");
    case NavPage::Settings:
      return i18n::tr(u8"管理启动托盘、剪贴板过滤、防误触切屏、端到端加密与系统集成",
                      "Startup, clipboard filters, edge guards, E2E encryption, and OS integration");
    case NavPage::Logs:
      return i18n::tr(u8"查看连接握手、加密指纹、跨屏切换与剪贴板传输的实时运行日志",
                      "Live connection, encryption, screen switching, and clipboard logs");
    case NavPage::Help:
      return i18n::tr(u8"快速上手指南、全局快捷键参考与当前配置文件信息",
                      "Quick start guide, global hotkey reference, and active config path");
  }
  return "";
}

const char* settingsTabLabel(SettingsTab tab) {
  switch (tab) {
    case SettingsTab::General:         return i18n::tr(u8"常规与系统", "General & System");
    case SettingsTab::InputClipboard:  return i18n::tr(u8"输入与剪贴板", "Input & Clipboard");
    case SettingsTab::SecurityNetwork: return i18n::tr(u8"安全与高级", "Security & Advanced");
  }
  return "";
}

int mouseScaleToPresetIndex(double scale) {
  int best = 2;
  for (int i = 0; i < 6; ++i) {
    if (std::abs(scale - kMouseScalePresets[i]) < std::abs(scale - kMouseScalePresets[best])) {
      best = i;
    }
  }
  return best;
}

double mouseScaleFromPresetIndex(int index) {
  if (index < 0 || index >= 6) return 1.0;
  return kMouseScalePresets[index];
}

std::string formatClientOptionsSummary(const ScreenRect& s) {
  if (s.isHost) return "-";
  std::vector<std::string> parts;
  if (s.swapCmdCtrl) parts.push_back(u8"Ctrl⇄Cmd");
  if (s.invertScrollV) parts.push_back(i18n::tr(u8"纵滚反", "InvV"));
  if (s.invertScrollH) parts.push_back(i18n::tr(u8"横滚反", "InvH"));
  if (std::abs(s.mouseScale - 1.0) > 0.05) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2fx", s.mouseScale);
    parts.push_back(buf);
  }
  if (parts.empty()) return i18n::tr(u8"默认", "Default");
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) out += " · ";
    out += parts[i];
  }
  return out;
}

std::string formatScreenStatusText(const ScreenRect& s, bool online, bool isActive) {
  if (s.isHost) {
    return isActive ? i18n::tr(u8"主机 · ▶ 控制中", "Host · ▶ Active")
                    : i18n::tr(u8"主机 (本机)", "Host");
  }
  if (online) {
    return isActive ? i18n::tr(u8"● 在线 · ▶ 控制中", "● Online · ▶ Active")
                    : i18n::tr(u8"● 在线", "● Online");
  }
  return i18n::tr(u8"○ 离线", "○ Offline");
}

std::string formatClipboardSummary(const AppConfig& cfg) {
  if (!cfg.clipboardSync) return i18n::tr(u8"已关闭", "Disabled");
  std::vector<std::string> kinds;
  if (cfg.clipSyncText) kinds.push_back(i18n::tr(u8"文字", "Text"));
  if (cfg.clipSyncImage) kinds.push_back(i18n::tr(u8"图片", "Image"));
  if (cfg.clipSyncFiles) kinds.push_back(i18n::tr(u8"文件", "Files"));
  std::string out;
  if (kinds.empty()) {
    out = i18n::tr(u8"未勾选任何类型", "No content types");
  } else {
    for (size_t i = 0; i < kinds.size(); ++i) {
      if (i) out += "/";
      out += kinds[i];
    }
  }
  out += " · ";
  out += std::to_string(cfg.clipboardMaxMB) + " MB";
  if (cfg.clipLazy) out += i18n::tr(u8" · 按需拉取", " · Lazy");
  return out;
}

std::string formatSecuritySummary(const AppConfig& cfg, const std::string& fingerprint,
                                  const std::string& activePin) {
  if (!cfg.encryptionEnabled) return i18n::tr(u8"明文模式（未加密）", "Plaintext (unencrypted)");
  std::string out = i18n::tr(u8"Noise_XX 端到端加密", "Noise_XX E2E");
  if (!fingerprint.empty()) out += " · FP: " + fingerprint;
  if (cfg.requirePairing && !activePin.empty()) out += " · PIN: " + activePin;
  else if (cfg.requirePairing) out += i18n::tr(u8" · PIN配对已启用", " · PIN Pairing On");
  return out;
}

std::string formatDiscoveredServerLabel(const DiscoveredServer& s) {
  std::string label = s.name + " (" + s.ip + ":" + std::to_string(s.tcpPort) + ")";
  if (s.requirePairing) label += " [PIN]";
  else if (s.encrypted) label += " [E2E]";
  return label;
}

std::string formatScreensSummary(size_t totalScreens, size_t onlineClients,
                                 const std::string& activeName, bool hostRunning,
                                 const std::string& hostName) {
  std::string focus = i18n::tr(u8"未启动", "Stopped");
  if (hostRunning) {
    focus = activeName.empty()
                ? (std::string(i18n::tr(u8"本机", "Host")) + (hostName.empty() ? "" : (" (" + hostName + ")")))
                : activeName;
  }
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                i18n::tr(u8"%u 台屏幕 · %u 台在线 · 当前控制：%s",
                         "%u screens · %u online · Active: %s"),
                unsigned(totalScreens), unsigned(onlineClients), focus.c_str());
  return std::string(buf);
}

std::string formatPendingClientPrompt(const std::string& name, const std::string& ip,
                                      int w, int h, const std::string& fp) {
  return std::string(i18n::tr(u8"新设备请求接入：", "Incoming client request: ")) + name +
         " (" + ip + ", " + std::to_string(w) + "×" + std::to_string(h) +
         (fp.empty() ? "" : (", FP:" + fp)) + ")";
}

std::string formatClipboardProgressText(bool sending, const std::string& peer,
                                        const std::string& summary, uint64_t bytesDone,
                                        uint64_t bytesTotal) {
  int pct = bytesTotal > 0 ? int((bytesDone * 100) / bytesTotal) : 0;
  return std::string(sending ? i18n::tr(u8"正在发送剪贴板 → ", "Sending clipboard → ")
                             : i18n::tr(u8"正在接收剪贴板 ← ", "Receiving clipboard ← ")) +
         peer + " (" + summary + "): " + std::to_string(pct) + "% (" +
         osyn::formatBytes(bytesDone) + " / " + osyn::formatBytes(bytesTotal) + ")";
}

std::string formatClipboardOfferText(const std::string& from, const std::string& summary,
                                     uint64_t totalBytes) {
  return std::string(i18n::tr(u8"收到按需剪贴板通知 ← ", "Lazy clipboard available ← ")) +
         from + ": " + summary + " (" + osyn::formatBytes(totalBytes) + ")";
}

std::string localizedShortcutsGuide() {
  return i18n::tr(
      u8"Ctrl+Alt+Esc：紧急切回主机并释放所有按键    ·    Ctrl+Alt+1..9：直达对应屏幕    ·    Ctrl+Alt+方向键：切换相邻屏幕",
      "Ctrl+Alt+Esc: Return to Host & release keys    ·    Ctrl+Alt+1..9: Jump to screen    ·    Ctrl+Alt+Arrows: Adjacent screen");
}

std::string formatNetworkInterfaceLabel(const NetworkInterface& nic, bool boundMark) {
  std::string name = nic.displayName.empty() ? nic.id : nic.displayName;
  bool idIsGuid = !nic.id.empty() && nic.id.front() == '{';
  if (!nic.id.empty() && !idIsGuid && nic.id != name) {
    name += " (" + nic.id + ")";
  }
  std::string out;
  if (boundMark) out += i18n::tr(u8"[已绑定] ", "[Bound] ");
  out += name;
  if (!nic.ip.empty()) {
    out += " · ";
    out += nic.ip;
  }
  if (nic.isFakeIpTun) {
    out += i18n::tr(u8" [代理TUN]", " [Proxy TUN]");
  } else if (nic.kind == InterfaceKind::Vpn) {
    out += " [VPN]";
  } else if (nic.kind == InterfaceKind::Virtual) {
    out += i18n::tr(u8" [虚拟]", " [Virtual]");
  } else if (nic.isLinkLocal) {
    out += i18n::tr(u8" [直连]", " [Direct]");
  } else if (nic.kind == InterfaceKind::Bridge) {
    out += i18n::tr(u8" [桥接]", " [Bridge]");
  }
  return out;
}

std::string formatAutoInterfaceLabel(const std::vector<NetworkInterface>& allNics) {
  size_t physCount = 0;
  for (const auto& ni : allNics) {
    if (!ni.isFakeIpTun && ni.kind != InterfaceKind::Vpn && ni.kind != InterfaceKind::Virtual) {
      ++physCount;
    }
  }
  if (physCount == 0) {
    return i18n::tr(u8"自动 · 全部物理网卡（推荐）", "Auto · All Physical NICs (Recommended)");
  }
  char buf[128];
  std::snprintf(buf, sizeof(buf),
                i18n::tr(u8"自动 · 全部物理网卡（推荐，当前 %u 张）",
                         "Auto · All Physical NICs (Recommended, %u active)"),
                unsigned(physCount));
  return std::string(buf);
}

std::string formatBindModeSummary(const AppConfig& cfg, const std::vector<NetworkInterface>& allNics) {
  if (isWildcardInterfaceSelector(cfg.networkInterface)) {
    if (cfg.role == Role::Server && !isWildcardInterfaceSelector(cfg.listenHost)) {
      return std::string(i18n::tr(u8"绑定 IP：", "Bound IP: ")) + cfg.listenHost;
    }
    size_t physCount = 0;
    for (const auto& ni : allNics) {
      if (!ni.isFakeIpTun && ni.kind != InterfaceKind::Vpn && ni.kind != InterfaceKind::Virtual) {
        ++physCount;
      }
    }
    if (physCount > 1) {
      char buf[96];
      std::snprintf(buf, sizeof(buf),
                    i18n::tr(u8"网卡：自动（%u 张物理）", "NIC: Auto (%u physical)"),
                    unsigned(physCount));
      return std::string(buf);
    }
    return i18n::tr(u8"网卡：自动（全部）", "NIC: Auto (All)");
  }
  NetworkInterface resolved;
  if (resolveNetworkInterface(cfg.networkInterface, resolved, true, &allNics)) {
    return std::string(i18n::tr(u8"已绑定：", "Bound: ")) +
           (resolved.displayName.empty() ? resolved.id : resolved.displayName);
  }
  return std::string(i18n::tr(u8"⚠ 网卡离线：", "⚠ Offline: ")) + cfg.networkInterface;
}

std::string formatHostTableIp(const AppConfig& cfg, const std::vector<NetworkInterface>& allNics,
                              const std::string& selectedIp) {
  if (!isWildcardInterfaceSelector(cfg.networkInterface)) {
    NetworkInterface resolved;
    if (resolveNetworkInterface(cfg.networkInterface, resolved, true, &allNics)) {
      return resolved.ip;
    }
    return cfg.networkInterface;
  }
  if (cfg.role == Role::Server && !isWildcardInterfaceSelector(cfg.listenHost)) {
    return cfg.listenHost;
  }
  size_t physCount = 0;
  std::string firstIp;
  for (const auto& ni : allNics) {
    if (!ni.isFakeIpTun && ni.kind != InterfaceKind::Vpn && ni.kind != InterfaceKind::Virtual && !ni.isLinkLocal) {
      if (firstIp.empty()) firstIp = ni.ip;
      ++physCount;
    }
  }
  std::string base = !selectedIp.empty() ? selectedIp : firstIp;
  if (base.empty() && !allNics.empty()) base = allNics.front().ip;
  if (base.empty()) return "-";
  if (physCount > 1) {
    return base + " (+" + std::to_string(physCount - 1) + ")";
  }
  return base;
}

int findInterfaceIndexBySelector(const std::vector<NetworkInterface>& nics, const std::string& selector) {
  if (isWildcardInterfaceSelector(selector)) return -1;
  NetworkInterface resolved;
  if (!resolveNetworkInterface(selector, resolved, true, &nics)) return -1;
  for (size_t i = 0; i < nics.size(); ++i) {
    if (nics[i].id == resolved.id && nics[i].ip == resolved.ip) return int(i);
  }
  return -1;
}

std::string computeInterfacesSignature(const std::vector<NetworkInterface>& nics) {
  std::string sig;
  for (const auto& ni : nics) {
    sig += ni.id + "|" + ni.displayName + "|" + ni.ip + "|" + ni.broadcast + "|" +
           std::to_string(int(ni.kind)) + "|" + (ni.hasGateway ? "1" : "0") + ";";
  }
  return sig;
}

}  // namespace osyn::ui
