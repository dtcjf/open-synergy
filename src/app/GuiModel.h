#pragma once
#include "Discovery.h"
#include "Layout.h"
#include "Net.h"
#include "Types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace osyn::ui {

// Unified cross-platform navigation schema (shared by macOS & Windows GUIs).
enum class NavPage : int {
  Overview = 0,
  Screens = 1,
  Settings = 2,
  Logs = 3,
  Help = 4,
};
inline constexpr int kNavPageCount = 5;

enum class SettingsTab : int {
  General = 0,
  InputClipboard = 1,
  SecurityNetwork = 2,
};
inline constexpr int kSettingsTabCount = 3;

inline constexpr double kMouseScalePresets[6] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};

const char* navPageLabel(NavPage page);
const char* navPageTitle(NavPage page);
const char* navPageSubtitle(NavPage page);
const char* settingsTabLabel(SettingsTab tab);

int mouseScaleToPresetIndex(double scale);
double mouseScaleFromPresetIndex(int index);

std::string formatClientOptionsSummary(const ScreenRect& s);
std::string formatScreenStatusText(const ScreenRect& s, bool online, bool isActive);
std::string formatClipboardSummary(const AppConfig& cfg);
std::string formatSecuritySummary(const AppConfig& cfg, const std::string& fingerprint,
                                  const std::string& activePin);
std::string formatDiscoveredServerLabel(const DiscoveredServer& s);
std::string formatScreensSummary(size_t totalScreens, size_t onlineClients,
                                 const std::string& activeName, bool hostRunning,
                                 const std::string& hostName);
std::string formatPendingClientPrompt(const std::string& name, const std::string& ip,
                                      int w, int h, const std::string& fp);
std::string formatClipboardProgressText(bool sending, const std::string& peer,
                                        const std::string& summary, uint64_t bytesDone,
                                        uint64_t bytesTotal);
std::string formatClipboardOfferText(const std::string& from, const std::string& summary,
                                     uint64_t totalBytes);
std::string localizedShortcutsGuide();

// Shared multi-NIC UI formatting and selection helpers (macOS & Windows parity).
std::string formatNetworkInterfaceLabel(const NetworkInterface& nic, bool boundMark = false);
std::string formatAutoInterfaceLabel(const std::vector<NetworkInterface>& allNics);
std::string formatBindModeSummary(const AppConfig& cfg, const std::vector<NetworkInterface>& allNics);
std::string formatHostTableIp(const AppConfig& cfg, const std::vector<NetworkInterface>& allNics,
                              const std::string& selectedIp);
int findInterfaceIndexBySelector(const std::vector<NetworkInterface>& nics, const std::string& selector);
std::string computeInterfacesSignature(const std::vector<NetworkInterface>& nics);

struct CanvasTransform {
  double scale = 1.0;
  int ox = 0;
  int oy = 0;
};

// Shared layout canvas math (eliminates duplication between macOS and Windows GUIs).
CanvasTransform computeCanvasTransform(const std::vector<ScreenRect>& screens,
                                       double canvasWidth, double canvasHeight, double padPx);

int hitTestCanvas(const std::vector<ScreenRect>& screens, const CanvasTransform& tf,
                  double padPx, double viewX, double viewY, double minVisualPx = 0.0);

// Anchor-based drag session shared by macOS and Windows layout canvases.
// Computes unsnapped positions from drag origin before applying magnetic snap so
// high-frequency small pointer deltas never get trapped against neighbor edges.
struct LayoutDragSession {
  int draggingIndex = -1;
  CanvasTransform tf{};
  double startViewX = 0.0;
  double startViewY = 0.0;
  int startScreenX = 0;
  int startScreenY = 0;
  bool moved = false;

  bool active() const { return draggingIndex >= 0; }
  void reset();
  int begin(const std::vector<ScreenRect>& screens, const CanvasTransform& canvasTf,
            double padPx, double viewX, double viewY, double minVisualPx = 0.0);
  bool update(std::vector<ScreenRect>& screens, double viewX, double viewY);
  bool finish(std::vector<ScreenRect>& screens);
  bool cancel(std::vector<ScreenRect>& screens);
};

// Snap-aware client quick placement relative to host screen.
bool placeClientRelativeToHost(std::vector<ScreenRect>& screens, int selectedIndex, Direction dir);

// Add a new client screen or update an existing one's note/IP.
// Returns selected index (>= 0) or -1 on error (with message in `err`).
int addOrUpdateClientScreen(AppConfig& cfg, const std::string& name, const std::string& ip,
                            bool& wasUpdated, std::string& err);

// Remove a client screen (host screen cannot be removed).
bool removeClientScreen(AppConfig& cfg, int index, std::string& removedName, std::string& err);

void sanitizeAppConfig(AppConfig& cfg, const std::string& defaultName);

// Derive default identity key path next to the config file.
std::string defaultIdentityKeyPath(const std::string& configPathUtf8);

// Configure OS login autostart (macOS LaunchAgent / Windows HKCU Run).
bool applyLaunchAtLogin(bool enabled, const std::string& executablePathUtf8, std::string& err);

// Localized full help body (zh-CN / en-US).
std::string localizedFullHelpBody();

}  // namespace osyn::ui
