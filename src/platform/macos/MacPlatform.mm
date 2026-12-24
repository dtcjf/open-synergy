// macOS platform layer: CGEventTap capture, CGEvent injection, multi-monitor
// screen info, smooth scrolling, media keys, Mouse 4/5, wake-on-enter, visual cue.
#import <ApplicationServices/ApplicationServices.h>
#import <Cocoa/Cocoa.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/hidsystem/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDParameter.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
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

// Visual switch-cue overlay view (brief fading green/gold ring on client entry).
@interface OsynCueView : NSView
@end
@implementation OsynCueView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = NSInsetRect([self bounds], 4, 4);
  NSBezierPath* outer = [NSBezierPath bezierPathWithOvalInRect:b];
  [[NSColor colorWithCalibratedRed:0.25 green:0.95 blue:0.48 alpha:0.25] setFill];
  [outer fill];
  [[NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.48 alpha:0.95] setStroke];
  outer.lineWidth = 3.5;
  [outer stroke];
}
@end

namespace osyn {
namespace {

constexpr uint64_t kDevLCtl   = 0x00000001ULL;
constexpr uint64_t kDevLShift = 0x00000002ULL;
constexpr uint64_t kDevRShift = 0x00000004ULL;
constexpr uint64_t kDevLCmd   = 0x00000008ULL;
constexpr uint64_t kDevRCmd   = 0x00000010ULL;
constexpr uint64_t kDevLAlt   = 0x00000020ULL;
constexpr uint64_t kDevRAlt   = 0x00000040ULL;
constexpr uint64_t kDevRCtl   = 0x00002000ULL;

constexpr int64_t kRemoteEnterGuardMs = 100;
constexpr double kMaxRemoteDeltaPx = 256.0;
constexpr double kRecenterMinDriftPx = 100.0;
constexpr int64_t kDisplayCacheFallbackTtlMs = 2000;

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

// Cached multi-monitor virtual bounds invalidated immediately on display reconfiguration
// (plus a 2s fallback TTL for headless CLI processes without an active main runloop).
struct MacDisplayCache {
  std::mutex mu;
  std::atomic<bool> dirty{true};
  int64_t lastRefreshMs = 0;
  MonitorRect bounds{0, 0, 1920, 1080, true};
  std::vector<MonitorRect> mons;

  static void onReconfig(CGDirectDisplayID, CGDisplayChangeSummaryFlags, void* userInfo) {
    auto* self = static_cast<MacDisplayCache*>(userInfo);
    if (self) self->dirty.store(true, std::memory_order_release);
  }

  void ensureRegistered() {
    static std::once_flag once;
    std::call_once(once, [this] {
      CGDisplayRegisterReconfigurationCallback(&MacDisplayCache::onReconfig, this);
    });
  }

  MonitorRect query(std::vector<MonitorRect>* outMons) {
    ensureRegistered();
    int64_t now = nowMs();
    std::lock_guard<std::mutex> lk(mu);
    bool needRefresh = dirty.exchange(false, std::memory_order_acq_rel) ||
                       mons.empty() ||
                       (now - lastRefreshMs >= kDisplayCacheFallbackTtlMs);
    if (needRefresh) {
      CGDirectDisplayID displays[16];
      uint32_t count = 0;
      if (CGGetActiveDisplayList(16, displays, &count) != kCGErrorSuccess || count == 0) {
        CGRect b = CGDisplayBounds(CGMainDisplayID());
        MonitorRect m{int(std::lround(b.origin.x)), int(std::lround(b.origin.y)),
                      std::max(1, int(std::lround(b.size.width))),
                      std::max(1, int(std::lround(b.size.height))), true};
        mons.assign(1, m);
        bounds = m;
      } else {
        CGDirectDisplayID mainId = CGMainDisplayID();
        double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
        std::vector<MonitorRect> fresh;
        fresh.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
          CGRect b = CGDisplayBounds(displays[i]);
          minX = std::min(minX, double(b.origin.x));
          minY = std::min(minY, double(b.origin.y));
          maxX = std::max(maxX, double(b.origin.x + b.size.width));
          maxY = std::max(maxY, double(b.origin.y + b.size.height));
          fresh.push_back(MonitorRect{
              int(std::lround(b.origin.x)), int(std::lround(b.origin.y)),
              std::max(1, int(std::lround(b.size.width))),
              std::max(1, int(std::lround(b.size.height))),
              displays[i] == mainId});
        }
        mons = std::move(fresh);
        bounds = MonitorRect{
            int(std::lround(minX)), int(std::lround(minY)),
            std::max(1, int(std::lround(maxX - minX))),
            std::max(1, int(std::lround(maxY - minY))), true};
      }
      lastRefreshMs = now;
    }
    if (outMons) *outMons = mons;
    return bounds;
  }
};

MacDisplayCache& displayCache() {
  static MacDisplayCache cache;
  return cache;
}

MonitorRect queryMacVirtualBounds(std::vector<MonitorRect>* outMons = nullptr) {
  return displayCache().query(outMons);
}

int64_t queryDoubleClickMsThreadSafe() {
  CFPropertyListRef val = CFPreferencesCopyAppValue(CFSTR("com.apple.mouse.doubleClickThreshold"),
                                                    kCFPreferencesAnyApplication);
  if (val) {
    double secs = 0.5;
    if (CFGetTypeID(val) == CFNumberGetTypeID()) {
      CFNumberGetValue(static_cast<CFNumberRef>(val), kCFNumberDoubleType, &secs);
    }
    CFRelease(val);
    if (secs > 0.05 && secs < 5.0) return int64_t(secs * 1000.0);
  }
  return 500;
}

void toggleMacCapsLock() {
  // Pass mach_port_t(0) (kIOMasterPortDefault / kIOMainPortDefault) for macOS 11+ without deprecation warnings.
  io_service_t svc = IOServiceGetMatchingService(0, IOServiceMatching(kIOHIDSystemClass));
  if (!svc) return;
  io_connect_t conn = 0;
  if (IOServiceOpen(svc, mach_task_self(), kIOHIDParamConnectType, &conn) == KERN_SUCCESS) {
    bool cur = false;
    if (IOHIDGetModifierLockState(conn, kIOHIDCapsLockState, &cur) == KERN_SUCCESS) {
      IOHIDSetModifierLockState(conn, kIOHIDCapsLockState, !cur);
    }
    IOServiceClose(conn);
  }
  IOObjectRelease(svc);
}

struct MacScreenInfo : IScreenInfo {
  int width() const override { return virtualBounds().w; }
  int height() const override { return virtualBounds().h; }
  MonitorRect virtualBounds() const override { return queryMacVirtualBounds(nullptr); }
  std::vector<MonitorRect> monitors() const override {
    std::vector<MonitorRect> mons;
    queryMacVirtualBounds(&mons);
    return mons;
  }
  bool cursorPos(int& x, int& y) const override {
    CGEventRef e = CGEventCreate(nullptr);
    if (!e) return false;
    CGPoint p = CGEventGetLocation(e);
    CFRelease(e);
    MonitorRect vb = virtualBounds();
    x = int(std::floor(p.x)) - vb.x;
    y = int(std::floor(p.y)) - vb.y;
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
  IOPMAssertionID wakeAssertionId = 0;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  int curX = 0, curY = 0;  // global CG coordinates
  bool hasPos = false;
  bool cursorHidden = false;
  bool remoteDisassociated = false;

  int64_t doubleClickMs = 500;
  int64_t lastClickMs = 0;
  int lastClickBtn = 0;
  int lastClickX = 0, lastClickY = 0;
  int clickCount = 1;

  MacInjector() {
    source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    if (!source) source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    doubleClickMs = queryDoubleClickMsThreadSafe();
  }
  ~MacInjector() override {
    std::lock_guard<std::mutex> lk(mu);
    showCursorLocked();
    CGAssociateMouseAndMouseCursorPosition(true);
    remoteDisassociated = false;
    if (wakeAssertionId != 0) {
      IOPMAssertionRelease(wakeAssertionId);
      wakeAssertionId = 0;
    }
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

  void moveTo(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    MonitorRect vb = queryMacVirtualBounds();
    int gx = vb.x + x;
    int gy = vb.y + y;
    int prevX = hasPos ? curX : gx;
    int prevY = hasPos ? curY : gy;
    curX = gx;
    curY = gy;
    hasPos = true;

    CGEventType type = kCGEventMouseMoved;
    CGMouseButton btn = kCGMouseButtonLeft;
    int otherBtnNum = -1;
    if (pressedButtons.count(1)) {
      type = kCGEventLeftMouseDragged;
      btn = kCGMouseButtonLeft;
    } else if (pressedButtons.count(2)) {
      type = kCGEventRightMouseDragged;
      btn = kCGMouseButtonRight;
    } else if (pressedButtons.count(3)) {
      type = kCGEventOtherMouseDragged;
      btn = kCGMouseButtonCenter;
      otherBtnNum = 2;
    } else if (pressedButtons.count(4)) {
      type = kCGEventOtherMouseDragged;
      btn = CGMouseButton(3);
      otherBtnNum = 3;
    } else if (pressedButtons.count(5)) {
      type = kCGEventOtherMouseDragged;
      btn = CGMouseButton(4);
      otherBtnNum = 4;
    }

    CGEventRef e = CGEventCreateMouseEvent(source, type, CGPointMake(gx, gy), btn);
    if (e) {
      CGEventSetIntegerValueField(e, kCGMouseEventDeltaX, gx - prevX);
      CGEventSetIntegerValueField(e, kCGMouseEventDeltaY, gy - prevY);
      if (otherBtnNum >= 0) CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, otherBtnNum);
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
    MonitorRect vb = queryMacVirtualBounds();
    int gx = vb.x + parkX;
    int gy = vb.y + parkY;
    CGAssociateMouseAndMouseCursorPosition(false);
    CGWarpMouseCursorPosition(CGPointMake(gx, gy));
    hideCursorLocked();
    remoteDisassociated = true;
    curX = gx;
    curY = gy;
    hasPos = true;
  }

  void endRemoteCapture(int returnX, int returnY) override {
    std::lock_guard<std::mutex> lk(mu);
    MonitorRect vb = queryMacVirtualBounds();
    int gx = vb.x + returnX;
    int gy = vb.y + returnY;
    CGWarpMouseCursorPosition(CGPointMake(gx, gy));
    CGAssociateMouseAndMouseCursorPosition(true);
    showCursorLocked();
    remoteDisassociated = false;
    curX = gx;
    curY = gy;
    hasPos = true;
  }

  void recenterRemotePark(int parkX, int parkY) override {
    std::lock_guard<std::mutex> lk(mu);
    // Only warp/disassociate if remote capture is still active (prevents race with endRemoteCapture).
    if (!remoteDisassociated) return;
    MonitorRect vb = queryMacVirtualBounds();
    int gx = vb.x + parkX;
    int gy = vb.y + parkY;
    CGAssociateMouseAndMouseCursorPosition(false);
    CGWarpMouseCursorPosition(CGPointMake(gx, gy));
    curX = gx;
    curY = gy;
    hasPos = true;
  }

  void warpLocal(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    MonitorRect vb = queryMacVirtualBounds();
    int gx = vb.x + x;
    int gy = vb.y + y;
    bool wasDisassociated = remoteDisassociated;
    if (!wasDisassociated) CGAssociateMouseAndMouseCursorPosition(false);
    CGWarpMouseCursorPosition(CGPointMake(gx, gy));
    if (!wasDisassociated) CGAssociateMouseAndMouseCursorPosition(true);
    curX = gx;
    curY = gy;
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

    CGMouseButton btn = kCGMouseButtonLeft;
    CGEventType type = down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
    int otherBtnNum = -1;
    switch (which) {
      case 2:
        btn = kCGMouseButtonRight;
        type = down ? kCGEventRightMouseDown : kCGEventRightMouseUp;
        break;
      case 3:
        btn = kCGMouseButtonCenter;
        type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        otherBtnNum = 2;
        break;
      case 4:
        btn = CGMouseButton(3);
        type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        otherBtnNum = 3;
        break;
      case 5:
        btn = CGMouseButton(4);
        type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        otherBtnNum = 4;
        break;
      default:
        break;
    }
    CGEventRef e = CGEventCreateMouseEvent(source, type, pt, btn);
    if (e) {
      CGEventSetIntegerValueField(e, kCGMouseEventClickState, clickCount);
      if (otherBtnNum >= 0) CGEventSetIntegerValueField(e, kCGMouseEventButtonNumber, otherBtnNum);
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
    // Protocol convention: +dx = right, +dy = up.
    // macOS CGEventCreateScrollWheelEvent axis2 positive = left, so negate dx!
    CGEventRef e = CGEventCreateScrollWheelEvent(source, kCGScrollEventUnitLine, 2, dy * 3, -dx * 3);
    if (e) {
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void wheelSmooth(int dx120, int dy120) override {
    std::lock_guard<std::mutex> lk(mu);
    int py = int(std::lround(double(dy120) / 10.0));
    int px = int(std::lround(double(-dx120) / 10.0));
    if (py == 0 && dy120 != 0) py = (dy120 > 0) ? 1 : -1;
    if (px == 0 && dx120 != 0) px = (-dx120 > 0) ? 1 : -1;
    CGEventRef e = CGEventCreateScrollWheelEvent(source, kCGScrollEventUnitPixel, 2, py, px);
    if (e) {
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void injectMediaKeyLocked(int nxKeyType, bool down) {
    @autoreleasepool {
      NSInteger data1 = (NSInteger(nxKeyType) << 16) | (down ? 0x0A00 : 0x0B00);
      NSEvent* ev = [NSEvent otherEventWithType:NSEventTypeSystemDefined
                                       location:NSZeroPoint
                                  modifierFlags:(down ? 0x0A00 : 0x0B00)
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:8
                                          data1:data1
                                          data2:-1];
      CGEventRef cg = [ev CGEvent];
      if (cg) CGEventPost(kCGHIDEventTap, cg);
    }
  }

  void keyLocked(uint16_t hidUsage, bool down) {
    if (isMediaHid(hidUsage)) {
      int nx = macMediaKeyFromHid(hidUsage);
      if (nx >= 0) injectMediaKeyLocked(nx, down);
      return;
    }
    if (hidUsage == hid::kCapsLock) {
      // macOS ignores plain CGEventCreateKeyboardEvent for Caps Lock; toggle HID modifier lock state.
      if (down) toggleMacCapsLock();
      return;
    }
    int vk = macVkFromHid(hidUsage);
    if (vk < 0) return;
    if (down) pressedKeys.insert(hidUsage);
    else pressedKeys.erase(hidUsage);

    CGEventRef e = CGEventCreateKeyboardEvent(source, CGKeyCode(vk), down);
    if (!e) return;
    CGEventFlags preserved = CGEventGetFlags(e) & (kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn);
    CGEventFlags f = preserved | currentModFlagsLocked();
    if (isModifierHid(hidUsage)) {
      CGEventSetType(e, kCGEventFlagsChanged);
    }
    CGEventSetFlags(e, f);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
  }

  void key(uint16_t hidUsage, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    keyLocked(hidUsage, down);
  }

  void keyUnicode(uint32_t codepoint, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    UniChar chars[2];
    UniCharCount len = 0;
    if (codepoint <= 0xFFFF) {
      chars[0] = UniChar(codepoint);
      len = 1;
    } else if (codepoint <= 0x10FFFF) {
      uint32_t cp = codepoint - 0x10000;
      chars[0] = UniChar(0xD800 + (cp >> 10));
      chars[1] = UniChar(0xDC00 + (cp & 0x3FF));
      len = 2;
    } else {
      return;
    }
    CGEventRef e = CGEventCreateKeyboardEvent(source, 0, down);
    if (e) {
      CGEventKeyboardSetUnicodeString(e, len, chars);
      CGEventSetFlags(e, currentModFlagsLocked());
      CGEventPost(kCGHIDEventTap, e);
      CFRelease(e);
    }
  }

  void wakeDisplay() override {
    std::lock_guard<std::mutex> lk(mu);
    IOPMAssertionDeclareUserActivity(CFSTR("OpenSynergy remote control"), kIOPMUserActiveLocal, &wakeAssertionId);
  }

  void showSwitchCue(int x, int y) override {
    // Do not enqueue UI work on headless CLI processes without an NSApplication runloop.
    if (!NSApp) return;
    MonitorRect vb = queryMacVirtualBounds();
    double gx = double(vb.x + x);
    double gy = double(vb.y + y);
    CGRect mainB = CGDisplayBounds(CGMainDisplayID());
    double mainH = mainB.size.height;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!NSApp) return;
      double sz = 54.0;
      double cocoaY = mainH - gy - sz * 0.5;
      NSRect frame = NSMakeRect(gx - sz * 0.5, cocoaY, sz, sz);
      NSWindow* w = [[NSWindow alloc] initWithContentRect:frame
                                                styleMask:NSWindowStyleMaskBorderless
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
      [w setReleasedWhenClosed:NO];
      w.opaque = NO;
      w.backgroundColor = [NSColor clearColor];
      w.ignoresMouseEvents = YES;
      w.level = NSStatusWindowLevel;
      w.hasShadow = NO;
      w.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;
      OsynCueView* v = [[[OsynCueView alloc] initWithFrame:NSMakeRect(0, 0, sz, sz)] autorelease];
      w.contentView = v;
      [w orderFrontRegardless];
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.32 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [w orderOut:nil];
        [w release];
      });
    });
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

  bool wasRemote = false;
  double fracX = 0.0, fracY = 0.0;
  int64_t enterRemoteMs = 0;
  bool pendingWarp = false;
  double warpDx = 0.0, warpDy = 0.0;
  int64_t warpMs = 0;

  ~MacCapture() override { stop(); }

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
    wasRemote = false;
    fracX = fracY = 0.0;
    pendingWarp = false;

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
      mask |= CGEventMaskBit(14);  // NX_SYSDEFINED (media keys)

      tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, tapCallback, this);
      if (!tap) {
        OSYN_LOGE("CGEventTapCreate failed (check Accessibility permission)");
        startedPromise->set_value(false);
        return;
      }
      CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
      if (!src) {
        OSYN_LOGE("CFMachPortCreateRunLoopSource failed");
        CFMachPortInvalidate(tap);
        CFRelease(tap);
        tap = nullptr;
        startedPromise->set_value(false);
        return;
      }
      CGEventTapEnable(tap, true);
      CFRunLoopRef rl = CFRunLoopGetCurrent();
      CFRunLoopAddSource(rl, src, kCFRunLoopDefaultMode);

      bool alreadyStopping = false;
      {
        std::lock_guard<std::mutex> lk(rlMu);
        runloop = rl;
        alreadyStopping = stopping;
      }
      startedPromise->set_value(true);
      if (!alreadyStopping) CFRunLoopRun();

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
      stop();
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
      if ((flags & (devThis | devOther)) == 0) return true;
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

    // Media keys come through NX_SYSDEFINED (type 14), subtype 8.
    if (int(type) == 14) {
      if (!engine->isRemoteActive()) return event;
      @autoreleasepool {
        NSEvent* nsEv = [NSEvent eventWithCGEvent:event];
        if (nsEv && nsEv.subtype == 8) {
          NSInteger d1 = nsEv.data1;
          int keyCode = int((d1 & 0xFFFF0000) >> 16);
          int keyFlags = int(d1 & 0x0000FFFF);
          int keyState = (keyFlags & 0xFF00) >> 8;  // 0x0A = down, 0x0B = up
          if (keyState == 0x0A || keyState == 0x0B) {
            uint16_t h = hidFromMacMediaKey(keyCode);
            if (h != hid::kNone) {
              if (engine->localKey(h, keyState == 0x0A)) return nullptr;
            }
          }
        }
      }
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
        MonitorRect vb = queryMacVirtualBounds();
        CGPoint p = CGEventGetLocation(event);
        bool nowRemote = engine->isRemoteActive();
        if (nowRemote && !cap->wasRemote) {
          // Arm enterRemoteMs on ANY transition into remote (edge, hotkey, or GUI).
          cap->enterRemoteMs = nowMs();
          cap->fracX = 0.0;
          cap->fracY = 0.0;
          cap->pendingWarp = false;
        }
        cap->wasRemote = nowRemote;

        if (nowRemote) {
          auto [px, py] = engine->parkPoint();
          double gpx = double(vb.x + px);
          double gpy = double(vb.y + py);
          double rawDx = CGEventGetDoubleValueField(event, kCGMouseEventDeltaX);
          double rawDy = CGEventGetDoubleValueField(event, kCGMouseEventDeltaY);

          if (nowMs() - cap->enterRemoteMs < kRemoteEnterGuardMs &&
              (std::abs(rawDx) > kMaxRemoteDeltaPx || std::abs(rawDy) > kMaxRemoteDeltaPx)) {
            cap->fracX = 0.0;
            cap->fracY = 0.0;
            cap->pendingWarp = false;
            return nullptr;
          }

          if (cap->pendingWarp) {
            double remX = rawDx - cap->warpDx;
            double remY = rawDy - cap->warpDy;
            double rawMag = std::hypot(rawDx, rawDy);
            double remMag = std::hypot(remX, remY);
            if (rawMag >= 40.0 && remMag < rawMag * 0.5) {
              rawDx = remX;
              rawDy = remY;
              cap->pendingWarp = false;
            } else if (std::abs(p.x - gpx) < 40.0 && std::abs(p.y - gpy) < 40.0) {
              cap->pendingWarp = false;
            } else {
              cap->warpDx = gpx - p.x;
              cap->warpDy = gpy - p.y;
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
            auto [curPx, curPy] = engine->parkPoint();
            double cgpx = double(vb.x + curPx);
            double cgpy = double(vb.y + curPy);
            double distX = p.x - cgpx;
            double distY = p.y - cgpy;
            double maxDrift = std::max(kRecenterMinDriftPx,
                                       std::min(double(vb.w), double(vb.h)) * 0.2);
            if ((!cap->pendingWarp || nowMs() - cap->warpMs > 150) &&
                (std::abs(distX) > maxDrift || std::abs(distY) > maxDrift)) {
              cap->pendingWarp = true;
              cap->warpDx = -distX;
              cap->warpDy = -distY;
              cap->warpMs = nowMs();
              // Synchronized through Engine/MacInjector lock to prevent racing endRemoteCapture().
              engine->recenterRemoteParkIfActive();
            }
          } else {
            cap->wasRemote = false;
            cap->fracX = 0.0;
            cap->fracY = 0.0;
            cap->pendingWarp = false;
          }
          return nullptr;
        }
        cap->fracX = 0.0;
        cap->fracY = 0.0;
        cap->pendingWarp = false;
        int relX = int(std::floor(p.x)) - vb.x;
        int relY = int(std::floor(p.y)) - vb.y;
        bool consumed = engine->localMouseMove(relX, relY);
        if (!consumed) return event;
        if (engine->isRemoteActive()) {
          cap->wasRemote = true;
          cap->enterRemoteMs = nowMs();
        }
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
        bool down = (type == kCGEventOtherMouseDown);
        if (btnNum == 2) return engine->localMouseButton(3, down) ? nullptr : event;
        if (btnNum == 3) return engine->localMouseButton(4, down) ? nullptr : event;
        if (btnNum == 4) return engine->localMouseButton(5, down) ? nullptr : event;
        return engine->isRemoteActive() ? nullptr : event;
      }
      case kCGEventScrollWheel: {
        if (!engine->isRemoteActive()) return event;
        bool continuous = CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous) != 0;
        if (continuous) {
          // Trackpad / Magic Mouse smooth scroll: send high-res 1/120th notch deltas.
          // Negate Axis 2 so wire convention is +dx = right!
          double ptY = CGEventGetDoubleValueField(event, kCGScrollWheelEventPointDeltaAxis1);
          double ptX = -CGEventGetDoubleValueField(event, kCGScrollWheelEventPointDeltaAxis2);
          int dy120 = int(std::lround(ptY * 10.0));
          int dx120 = int(std::lround(ptX * 10.0));
          if (dx120 != 0 || dy120 != 0) engine->localMouseWheelSmooth(dx120, dy120);
        } else {
          int64_t rawY = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1);
          // Negate Axis 2 so wire convention is +dx = right (matches Windows WM_MOUSEHWHEEL)!
          int64_t rawX = -CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis2);
          int dy = int(std::max<int64_t>(-5, std::min<int64_t>(5, rawY)));
          int dx = int(std::max<int64_t>(-5, std::min<int64_t>(5, rawX)));
          engine->localMouseWheel(dx, dy);
        }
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
