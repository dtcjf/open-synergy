// macOS platform layer: CGEventTap capture, CGEvent injection, screen info.
// Apple Silicon (arm64). Requires Accessibility trust for BOTH server capture
// and client injection (CGEventTap + CGEventPost).
#import <ApplicationServices/ApplicationServices.h>
#import <Cocoa/Cocoa.h>
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <mutex>
#include <set>
#include <thread>

namespace osyn {
namespace {

// Device-dependent modifier flag bits from <IOKit/hidsystem/IOLLEvent.h>.
constexpr uint64_t kDevLCtl   = 0x00000001ULL;
constexpr uint64_t kDevLShift = 0x00000002ULL;
constexpr uint64_t kDevRShift = 0x00000004ULL;
constexpr uint64_t kDevLCmd   = 0x00000008ULL;
constexpr uint64_t kDevRCmd   = 0x00000010ULL;
constexpr uint64_t kDevLAlt   = 0x00000020ULL;
constexpr uint64_t kDevRAlt   = 0x00000040ULL;
constexpr uint64_t kDevRCtl   = 0x00002000ULL;

// Right after entering remote mode, the cursor warp from the host edge to the
// park point can contaminate the next event's kCGMouseEventDeltaX/Y with a huge
// jump (e.g. -959 px). Drop/limit such deltas so they cannot trigger an
// immediate switch back to the host.
constexpr int64_t kRemoteEnterGuardMs = 100;
constexpr double kMaxRemoteDeltaPx = 256.0;
constexpr double kRecenterMinDriftPx = 100.0;

// Allow a background app to hide the cursor (private but long-standing
// WindowServer connection property, resolved dynamically so a missing symbol
// only disables hiding). Also drop the legacy warp suppression interval.
void enableBackgroundCursorControl() {
  static std::once_flag once;
  std::call_once(once, [] {
    using ConnFn = int (*)(void);
    using SetPropFn = int (*)(int, int, CFStringRef, CFTypeRef);
    using SuppressFn = CGError (*)(CFTimeInterval);
    auto conn = reinterpret_cast<ConnFn>(dlsym(RTLD_DEFAULT, "_CGSDefaultConnection"));
    if (!conn) conn = reinterpret_cast<ConnFn>(dlsym(RTLD_DEFAULT, "CGSMainConnectionID"));
    auto setProp = reinterpret_cast<SetPropFn>(dlsym(RTLD_DEFAULT, "CGSSetConnectionProperty"));
    if (conn && setProp) {
      int cid = conn();
      setProp(cid, cid, CFSTR("SetsCursorInBackground"), kCFBooleanTrue);
    }
    auto suppress = reinterpret_cast<SuppressFn>(dlsym(RTLD_DEFAULT, "CGSetLocalEventsSuppressionInterval"));
    if (suppress) suppress(0.0);
  });
}

struct MacScreenInfo : IScreenInfo {
  int width() const override {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    return int(std::lround(b.size.width));
  }
  int height() const override {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    return int(std::lround(b.size.height));
  }
  bool cursorPos(int& x, int& y) const override {
    CGEventRef e = CGEventCreate(nullptr);
    if (!e) return false;
    CGPoint p = CGEventGetLocation(e);
    CFRelease(e);
    x = int(std::floor(p.x));
    y = int(std::floor(p.y));
    return true;
  }
};

bool isModifierHid(uint16_t hid) {
  return hid >= hid::kLCtrl && hid <= hid::kRGui;
}

CGEventFlags modifierFlagForHid(uint16_t hid) {
  switch (hid) {
    case hid::kLCtrl:  return kCGEventFlagMaskControl | kDevLCtl;
    case hid::kRCtrl:  return kCGEventFlagMaskControl | kDevRCtl;
    case hid::kLShift: return kCGEventFlagMaskShift | kDevLShift;
    case hid::kRShift: return kCGEventFlagMaskShift | kDevRShift;
    case hid::kLAlt:   return kCGEventFlagMaskAlternate | kDevLAlt;
    case hid::kRAlt:   return kCGEventFlagMaskAlternate | kDevRAlt;
    case hid::kLGui:   return kCGEventFlagMaskCommand | kDevLCmd;
    case hid::kRGui:   return kCGEventFlagMaskCommand | kDevRCmd;
    default: return 0;
  }
}

struct MacInjector : IInputInjector {
  std::mutex mu;
  CGEventSourceRef source = nullptr;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  int curX = 0, curY = 0;
  bool hasPos = false;
  bool cursorHidden = false;
  bool remoteDisassociated = false;

  // Double/triple click tracking (macOS requires explicit kCGMouseEventClickState).
  int64_t doubleClickMs = 500;
  int64_t lastClickMs = 0;
  int lastClickBtn = 0;
  int lastClickX = 0, lastClickY = 0;
  int clickCount = 1;

  MacInjector() {
    source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    if (!source) source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if ([NSThread isMainThread]) {
      double iv = [NSEvent doubleClickInterval];
      if (iv > 0.05 && iv < 5.0) doubleClickMs = int64_t(iv * 1000.0);
    }
  }
  ~MacInjector() {
    std::lock_guard<std::mutex> lk(mu);
    showCursorLocked();
    CGAssociateMouseAndMouseCursorPosition(true);
    if (source) {
      CFRelease(source);
      source = nullptr;
    }
  }

  bool checkPermission(std::string& reason) const override {
    if (!AXIsProcessTrusted()) {
      reason = "macOS Accessibility permission not granted. Open System Settings > Privacy & Security > Accessibility, enable OpenSynergy (required for both Server and Client), then restart OpenSynergy.";
      return false;
    }
    if (!CGPreflightPostEventAccess()) {
      reason = "macOS PostEvent (Accessibility) permission not granted. Enable OpenSynergy in System Settings > Privacy & Security > Accessibility, then restart OpenSynergy.";
      return false;
    }
    return true;
  }

  CGEventFlags currentModFlagsLocked() const {
    CGEventFlags f = 0;
    for (uint16_t h : pressedKeys) f |= modifierFlagForHid(h);
    return f;
  }

  CGPoint ensurePointLocked() {
    if (!hasPos) {
      CGEventRef e = CGEventCreate(nullptr);
      if (e) {
        CGPoint p = CGEventGetLocation(e);
        CFRelease(e);
        curX = int(std::floor(p.x));
        curY = int(std::floor(p.y));
        hasPos = true;
      }
    }
    return CGPointMake(curX, curY);
  }

  // Client-side mouse move: post real CGEventMouseMoved / *Dragged so hover,
  // text selection, and window dragging work properly in macOS apps.
  void moveTo(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    int prevX = hasPos ? curX : x;
    int prevY = hasPos ? curY : y;
    curX = x;
    curY = y;
    hasPos = true;

    CGEventType type = kCGEventMouseMoved;
    CGMouseButton btn = kCGMouseButtonLeft;
    if (pressedButtons.count(1)) {
      type = kCGEventLeftMouseDragged;
      btn = kCGMouseButtonLeft;
    } else if (pressedButtons.count(2)) {
      type = kCGEventRightMouseDragged;
      btn = kCGMouseButtonRight;
    } else if (pressedButtons.count(3)) {
      type = kCGEventOtherMouseDragged;
      btn = kCGMouseButtonCenter;
    }

    CGEventRef e = CGEventCreateMouseEvent(source, type, CGPointMake(x, y), btn);
    if (e) {
      CGEventSetIntegerValueField(e, kCGMouseEventDeltaX, x - prevX);
      CGEventSetIntegerValueField(e, kCGMouseEventDeltaY, y - prevY);
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void hideCursorLocked() {
    if (cursorHidden) return;
    enableBackgroundCursorControl();
    if (CGDisplayHideCursor(kCGDirectMainDisplay) == kCGErrorSuccess) cursorHidden = true;
  }

  void showCursorLocked() {
    if (!cursorHidden) return;
    CGDisplayShowCursor(kCGDirectMainDisplay);
    cursorHidden = false;
  }

  void beginRemoteCapture(int parkX, int parkY) override {
    std::lock_guard<std::mutex> lk(mu);
    enableBackgroundCursorControl();
    // Disassociate before warping to avoid the 250 ms local-event suppression
    // stall (and natively freeze the cursor whenever OpenSynergy is frontmost).
    CGAssociateMouseAndMouseCursorPosition(false);
    CGWarpMouseCursorPosition(CGPointMake(parkX, parkY));
    hideCursorLocked();
    remoteDisassociated = true;
    curX = parkX;
    curY = parkY;
    hasPos = true;
  }

  void endRemoteCapture(int returnX, int returnY) override {
    std::lock_guard<std::mutex> lk(mu);
    // Warp BEFORE re-associating to avoid the 250 ms suppression stall.
    CGWarpMouseCursorPosition(CGPointMake(returnX, returnY));
    CGAssociateMouseAndMouseCursorPosition(true);
    showCursorLocked();
    remoteDisassociated = false;
    curX = returnX;
    curY = returnY;
    hasPos = true;
  }

  void warpLocal(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    bool wasDisassociated = remoteDisassociated;
    if (!wasDisassociated) CGAssociateMouseAndMouseCursorPosition(false);
    CGWarpMouseCursorPosition(CGPointMake(x, y));
    if (!wasDisassociated) CGAssociateMouseAndMouseCursorPosition(true);
    curX = x;
    curY = y;
    hasPos = true;
  }

  void buttonLocked(int which, bool down) {
    if (down) pressedButtons.insert(which);
    else pressedButtons.erase(which);

    CGPoint pt = ensurePointLocked();
    if (down) {
      int64_t now = nowMs();
      if (which == lastClickBtn && (now - lastClickMs) <= doubleClickMs &&
          std::abs(curX - lastClickX) <= 5 && std::abs(curY - lastClickY) <= 5) {
        clickCount = (clickCount >= 3) ? 1 : (clickCount + 1);
      } else {
        clickCount = 1;
      }
      lastClickMs = now;
      lastClickBtn = which;
      lastClickX = curX;
      lastClickY = curY;
    }

    CGMouseButton btn = (which == 2) ? kCGMouseButtonRight
                      : (which == 3) ? kCGMouseButtonCenter
                                     : kCGMouseButtonLeft;
    CGEventType type;
    switch (which) {
      case 2: type = down ? kCGEventRightMouseDown : kCGEventRightMouseUp; break;
      case 3: type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp; break;
      default: type = down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp; break;
    }
    CGEventRef e = CGEventCreateMouseEvent(source, type, pt, btn);
    if (e) {
      CGEventSetIntegerValueField(e, kCGMouseEventClickState, clickCount);
      if (which == 3) CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, 2);
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void button(int which, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    buttonLocked(which, down);
  }

  void wheel(int dx, int dy) override {
    std::lock_guard<std::mutex> lk(mu);
    // 1 notch == 3 lines in macOS line-unit scroll events.
    CGEventRef e = CGEventCreateScrollWheelEvent(source, kCGScrollEventUnitLine, 2, dy * 3, dx * 3);
    if (e) {
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void keyLocked(uint16_t hidUsage, bool down) {
    int vk = macVkFromHid(hidUsage);
    if (vk < 0) return;
    if (down) pressedKeys.insert(hidUsage);
    else pressedKeys.erase(hidUsage);

    CGEventRef e = CGEventCreateKeyboardEvent(source, CGKeyCode(vk), down);
    if (!e) return;
    CGEventFlags f = currentModFlagsLocked();
    if (isModifierHid(hidUsage)) {
      CGEventSetType(e, kCGEventFlagsChanged);
    }
    // Always set flags explicitly (including 0) so stale source flags don't leak.
    CGEventSetFlags(e, f);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
  }

  void key(uint16_t hidUsage, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    keyLocked(hidUsage, down);
  }

  void releaseAll() override {
    std::lock_guard<std::mutex> lk(mu);
    auto bs = pressedButtons;
    auto ks = pressedKeys;
    for (int b : bs) buttonLocked(b, false);
    for (uint16_t h : ks) keyLocked(h, false);
  }
};

struct MacCapture : IInputCapture {
  Engine* enginePtr = nullptr;
  CFMachPortRef tap = nullptr;
  std::mutex rlMu;
  CFRunLoopRef runloop = nullptr;
  bool stopping = false;
  std::thread thread;

  // Sub-pixel / continuous trackpad accumulators (accessed only on tap thread).
  double fracX = 0.0, fracY = 0.0;
  double scrollAccumX = 0.0, scrollAccumY = 0.0;
  int64_t enterRemoteMs = 0;
  // Tracks an in-flight re-center warp when macOS ignores disassociation in
  // background, so any warp vector folded into kCGMouseEventDeltaX/Y is stripped.
  bool pendingWarp = false;
  double warpDx = 0.0, warpDy = 0.0;
  int64_t warpMs = 0;

  bool start() override {
    if (!AXIsProcessTrusted()) {
      OSYN_LOGE("macOS Accessibility permission not granted. Open System Settings > Privacy & Security > Accessibility and enable OpenSynergy, then restart it.");
      return false;
    }
    enableBackgroundCursorControl();
    {
      std::lock_guard<std::mutex> lk(rlMu);
      stopping = false;
      runloop = nullptr;
    }
    auto startedPromise = std::make_shared<std::promise<bool>>();
    auto fut = startedPromise->get_future();

    thread = std::thread([this, startedPromise]() {
      CGEventMask mask = 0;
      mask |= CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
      mask |= CGEventMaskBit(kCGEventMouseMoved);
      mask |= CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventLeftMouseUp) | CGEventMaskBit(kCGEventLeftMouseDragged);
      mask |= CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventRightMouseUp) | CGEventMaskBit(kCGEventRightMouseDragged);
      mask |= CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) | CGEventMaskBit(kCGEventOtherMouseDragged);
      mask |= CGEventMaskBit(kCGEventScrollWheel);

      tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, tapCallback, this);
      if (!tap) {
        OSYN_LOGE("CGEventTapCreate failed (check Accessibility permission)");
        startedPromise->set_value(false);
        return;
      }
      CGEventTapEnable(tap, true);
      CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
      CFRunLoopRef rl = CFRunLoopGetCurrent();
      CFRunLoopAddSource(rl, src, kCFRunLoopDefaultMode);

      bool alreadyStopping = false;
      {
        std::lock_guard<std::mutex> lk(rlMu);
        runloop = rl;
        alreadyStopping = stopping;
      }
      startedPromise->set_value(true);
      if (!alreadyStopping) {
        CFRunLoopRun();
      }

      {
        std::lock_guard<std::mutex> lk(rlMu);
        runloop = nullptr;
      }
      CFRunLoopRemoveSource(rl, src, kCFRunLoopDefaultMode);
      CFRelease(src);
      CGEventTapEnable(tap, false);
      CFMachPortInvalidate(tap);
      CFRelease(tap);
      tap = nullptr;
    });

    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      OSYN_LOGE("capture thread did not start in time");
      return false;
    }
    bool ok = fut.get();
    if (!ok && thread.joinable()) thread.join();
    return ok;
  }

  void stop() override {
    {
      std::lock_guard<std::mutex> lk(rlMu);
      stopping = true;
      if (runloop) CFRunLoopStop(runloop);
    }
    if (thread.joinable()) thread.join();
  }

  static bool modifierDownFromFlags(uint16_t hid, CGEventFlags flags) {
    auto checkPair = [&](CGEventFlags genericMask, uint64_t devThis, uint64_t devOther) -> bool {
      if ((flags & genericMask) == 0) return false;
      if ((flags & (devThis | devOther)) == 0) return true;  // synthetic event without device bits
      return (flags & devThis) != 0;
    };
    switch (hid) {
      case hid::kLShift: return checkPair(kCGEventFlagMaskShift, kDevLShift, kDevRShift);
      case hid::kRShift: return checkPair(kCGEventFlagMaskShift, kDevRShift, kDevLShift);
      case hid::kLCtrl:  return checkPair(kCGEventFlagMaskControl, kDevLCtl, kDevRCtl);
      case hid::kRCtrl:  return checkPair(kCGEventFlagMaskControl, kDevRCtl, kDevLCtl);
      case hid::kLAlt:   return checkPair(kCGEventFlagMaskAlternate, kDevLAlt, kDevRAlt);
      case hid::kRAlt:   return checkPair(kCGEventFlagMaskAlternate, kDevRAlt, kDevLAlt);
      case hid::kLGui:   return checkPair(kCGEventFlagMaskCommand, kDevLCmd, kDevRCmd);
      case hid::kRGui:   return checkPair(kCGEventFlagMaskCommand, kDevRCmd, kDevLCmd);
      default: return false;
    }
  }

  static CGEventRef tapCallback(CGEventTapProxy /*proxy*/, CGEventType type, CGEventRef event, void* refcon) {
    MacCapture* cap = static_cast<MacCapture*>(refcon);
    if (!cap || !cap->enginePtr) return event;
    Engine* engine = cap->enginePtr;

    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
      OSYN_LOGW("macOS event tap disabled by system, re-enabling");
      if (cap->tap) CGEventTapEnable(cap->tap, true);
      return event;
    }

    switch (type) {
      case kCGEventKeyDown:
      case kCGEventKeyUp: {
        int vk = int(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
        uint16_t h = hidFromMacVk(vk);
        if (h == hid::kNone) return event;
        bool consumed = engine->localKey(h, type == kCGEventKeyDown);
        return consumed ? nullptr : event;
      }
      case kCGEventFlagsChanged: {
        int vk = int(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
        uint16_t h = hidFromMacVk(vk);
        if (h == hid::kNone) return event;
        if (h == hid::kCapsLock) {
          if (!engine->isRemoteActive()) return event;
          // macOS fires FlagsChanged once per CapsLock toggle; send press+release so remote toggles cleanly.
          engine->localKey(hid::kCapsLock, true);
          engine->localKey(hid::kCapsLock, false);
          return nullptr;
        }
        CGEventFlags flags = CGEventGetFlags(event);
        bool down = modifierDownFromFlags(h, flags);
        bool consumed = engine->localKey(h, down);
        return consumed ? nullptr : event;
      }
      case kCGEventMouseMoved:
      case kCGEventLeftMouseDragged:
      case kCGEventRightMouseDragged:
      case kCGEventOtherMouseDragged: {
        if (engine->isRemoteActive()) {
          // Use per-event hardware deltas (kCGMouseEventDeltaX/Y) rather than
          // (p - parkPoint): CGWarpMouseCursorPosition is asynchronous, so
          // subtracting parkPoint across queued events double-counts motion
          // and causes runaway speed and reversed micro-adjustments.
          auto [px, py] = engine->parkPoint();
          CGPoint p = CGEventGetLocation(event);
          double rawDx = CGEventGetDoubleValueField(event, kCGMouseEventDeltaX);
          double rawDy = CGEventGetDoubleValueField(event, kCGMouseEventDeltaY);

          // Discard warp-polluted jump right after entering remote mode.
          if (nowMs() - cap->enterRemoteMs < kRemoteEnterGuardMs &&
              (std::abs(rawDx) > kMaxRemoteDeltaPx || std::abs(rawDy) > kMaxRemoteDeltaPx)) {
            cap->fracX = 0.0;
            cap->fracY = 0.0;
            cap->pendingWarp = false;
            return nullptr;
          }

          // If a background re-center warp is in flight, strip its jump if
          // macOS folded the warp displacement into this event's delta.
          if (cap->pendingWarp) {
            double remX = rawDx - cap->warpDx;
            double remY = rawDy - cap->warpDy;
            double rawMag = std::hypot(rawDx, rawDy);
            double remMag = std::hypot(remX, remY);
            if (rawMag >= 40.0 && remMag < rawMag * 0.5) {
              rawDx = remX;
              rawDy = remY;
              cap->pendingWarp = false;
            } else if (std::abs(p.x - double(px)) < 40.0 && std::abs(p.y - double(py)) < 40.0) {
              // Warp landed cleanly without contaminating kCGMouseEventDeltaX/Y.
              cap->pendingWarp = false;
            } else {
              // Still processing pre-warp queued events; keep expected warp
              // vector aligned with the latest cursor position.
              cap->warpDx = double(px) - p.x;
              cap->warpDy = double(py) - p.y;
            }
          }

          rawDx = std::clamp(rawDx, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
          rawDy = std::clamp(rawDy, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
          cap->fracX += rawDx;
          cap->fracY += rawDy;
          int dx = int(std::trunc(cap->fracX));
          int dy = int(std::trunc(cap->fracY));
          cap->fracX -= dx;
          cap->fracY -= dy;
          if (dx != 0 || dy != 0) engine->localMouseDelta(dx, dy);

          if (engine->isRemoteActive()) {
            // While hidden, keep the cursor inside a safe center box so it
            // never hits macOS screen edges, Dock, Menu Bar, or Hot Corners
            // when OpenSynergy is in the background.
            auto [curPx, curPy] = engine->parkPoint();
            double distX = p.x - double(curPx);
            double distY = p.y - double(curPy);
            double maxDrift = std::max(kRecenterMinDriftPx,
                                       std::min(double(curPx), double(curPy)) * 0.35);
            if ((!cap->pendingWarp || nowMs() - cap->warpMs > 150) &&
                (std::abs(distX) > maxDrift || std::abs(distY) > maxDrift)) {
              cap->pendingWarp = true;
              cap->warpDx = -distX;
              cap->warpDy = -distY;
              cap->warpMs = nowMs();
              CGAssociateMouseAndMouseCursorPosition(false);
              CGWarpMouseCursorPosition(CGPointMake(curPx, curPy));
            }
          } else {
            cap->fracX = 0.0;
            cap->fracY = 0.0;
            cap->pendingWarp = false;
          }
          return nullptr;
        }
        cap->fracX = 0.0;
        cap->fracY = 0.0;
        cap->pendingWarp = false;
        CGPoint p = CGEventGetLocation(event);
        bool consumed = engine->localMouseMove(int(std::floor(p.x)), int(std::floor(p.y)));
        if (!consumed) return event;
        if (engine->isRemoteActive()) cap->enterRemoteMs = nowMs();
        return nullptr;
      }
      case kCGEventLeftMouseDown:
      case kCGEventLeftMouseUp:
        return engine->localMouseButton(1, type == kCGEventLeftMouseDown) ? nullptr : event;
      case kCGEventRightMouseDown:
      case kCGEventRightMouseUp:
        return engine->localMouseButton(2, type == kCGEventRightMouseDown) ? nullptr : event;
      case kCGEventOtherMouseDown:
      case kCGEventOtherMouseUp: {
        int64_t btnNum = CGEventGetIntegerValueField(event, kCGMouseEventButtonNumber);
        if (btnNum == 2) {
          return engine->localMouseButton(3, type == kCGEventOtherMouseDown) ? nullptr : event;
        }
        return engine->isRemoteActive() ? nullptr : event;
      }
      case kCGEventScrollWheel: {
        if (!engine->isRemoteActive()) {
          cap->scrollAccumX = 0.0;
          cap->scrollAccumY = 0.0;
          return event;
        }
        bool continuous = CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous) != 0;
        int dx = 0, dy = 0;
        if (continuous) {
          // Trackpad / Magic Mouse smooth scroll: accumulate points into notches.
          constexpr double kPointsPerNotch = 12.0;
          cap->scrollAccumY += CGEventGetDoubleValueField(event, kCGScrollWheelEventPointDeltaAxis1);
          cap->scrollAccumX += CGEventGetDoubleValueField(event, kCGScrollWheelEventPointDeltaAxis2);
          dy = int(std::trunc(cap->scrollAccumY / kPointsPerNotch));
          dx = int(std::trunc(cap->scrollAccumX / kPointsPerNotch));
          cap->scrollAccumY -= dy * kPointsPerNotch;
          cap->scrollAccumX -= dx * kPointsPerNotch;
        } else {
          int64_t rawY = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1);
          int64_t rawX = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis2);
          // Discrete wheel: clamp large macOS accelerated line deltas to smooth notch steps.
          dy = int(std::max<int64_t>(-5, std::min<int64_t>(5, rawY)));
          dx = int(std::max<int64_t>(-5, std::min<int64_t>(5, rawX)));
        }
        engine->localMouseWheel(dx, dy);
        return nullptr;
      }
      default:
        return event;
    }
  }
};

}  // namespace

std::unique_ptr<IScreenInfo> createRealScreenInfo() { return std::make_unique<MacScreenInfo>(); }
std::unique_ptr<IInputInjector> createRealInjector() { return std::make_unique<MacInjector>(); }
std::unique_ptr<IInputCapture> createRealCapture(Engine& engine) {
  auto c = std::make_unique<MacCapture>();
  c->enginePtr = &engine;
  return c;
}

}  // namespace osyn
