#pragma once
#include "Layout.h"
#include "Types.h"
#include <string>
#include <vector>

namespace osyn::ui {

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
