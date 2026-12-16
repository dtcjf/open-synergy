// macOS platform layer: CGEventTap capture, CGEvent injection, screen info.
// Apple Silicon (arm64). Requires Accessibility trust for the host process
// (the .app bundle); without it the event tap cannot be created.
#import <ApplicationServices/ApplicationServices.h>
#import <Cocoa/Cocoa.h>
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <future>
#include <thread>

namespace osyn {
namespace {

struct MacScreenInfo : IScreenInfo {
  int width() const override {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    return int(b.size.width);
  }
  int height() const override {
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    return int(b.size.height);
  }
  bool cursorPos(int& x, int& y) const override {
    CGEventRef e = CGEventCreate(nullptr);
    if (!e) return false;
    CGPoint p = CGEventGetLocation(e);
    CFRelease(e);
    x = int(p.x); y = int(p.y);
    return true;
  }
};

CGEventFlags modifierFlagForHid(uint16_t hid) {
  switch (hid) {
    case hid::kLCtrl: case hid::kRCtrl: return kCGEventFlagMaskControl;
    case hid::kLShift: case hid::kRShift: return kCGEventFlagMaskShift;
    case hid::kLAlt: case hid::kRAlt: return kCGEventFlagMaskAlternate;
    case hid::kLGui: case hid::kRGui: return kCGEventFlagMaskCommand;
    default: return 0;
  }
}

struct MacInjector : IInputInjector {
  CGEventSourceRef source = nullptr;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  int curX = 0, curY = 0;

  MacInjector() { source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState); }
  ~MacInjector() { if (source) CFRelease(source); }

  CGPoint cursorPoint() const {
    if (!source) return CGPointMake(curX, curY);
    CGEventRef e = CGEventCreate(source);
    CGPoint p = e ? CGEventGetLocation(e) : CGPointMake(curX, curY);
    if (e) CFRelease(e);
    return p;
  }

  void moveTo(int x, int y) override {
    curX = x; curY = y;
    CGWarpMouseCursorPosition(CGPointMake(x, y));
  }
  void warpLocal(int x, int y) override { moveTo(x, y); }

  void button(int which, bool down) override {
    if (down) pressedButtons.insert(which); else pressedButtons.erase(which);
    CGMouseButton btn = (which == 2) ? kCGMouseButtonRight : (which == 3) ? kCGMouseButtonCenter : kCGMouseButtonLeft;
    CGEventType type;
    switch (which) {
      case 2: type = down ? kCGEventRightMouseDown : kCGEventRightMouseUp; break;
      case 3: type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp; break;
      default: type = down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp; break;
    }
    CGEventRef e = CGEventCreateMouseEvent(source, type, cursorPoint(), btn);
    if (e) { CGEventPost(kCGSessionEventTap, e); CFRelease(e); }
  }
  void wheel(int dx, int dy) override {
    CGEventRef e = CGEventCreateScrollWheelEvent(source, kCGScrollEventUnitLine, 2, dy, dx);
    if (e) { CGEventPost(kCGSessionEventTap, e); CFRelease(e); }
  }
  void key(uint16_t hidUsage, bool down) override {
    int vk = macVkFromHid(hidUsage);
    if (vk < 0) return;
    if (down) pressedKeys.insert(hidUsage); else pressedKeys.erase(hidUsage);
    CGEventRef e = CGEventCreateKeyboardEvent(source, CGKeyCode(vk), down);
    if (!e) return;
    CGEventFlags f = 0;
    for (uint16_t h : pressedKeys) f |= modifierFlagForHid(h);
    if (modifierFlagForHid(hidUsage)) {
      if (down) f |= modifierFlagForHid(hidUsage);
      else f &= ~modifierFlagForHid(hidUsage);
    }
    if (f) CGEventSetFlags(e, f);
    CGEventPost(kCGSessionEventTap, e);
    CFRelease(e);
  }
  void releaseAll() override {
    auto ks = pressedKeys; auto bs = pressedButtons;
    for (int b : bs) button(b, false);
    for (uint16_t h : ks) key(h, false);
  }
};

CGEventRef tapCallback(CGEventTapProxy /*proxy*/, CGEventType type, CGEventRef event, void* refcon) {
  Engine* engine = static_cast<Engine*>(refcon);
  if (!engine) return event;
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
      CGEventFlags flags = CGEventGetFlags(event);
      bool down = false;
      switch (h) {
        case hid::kLShift: case hid::kRShift: down = (flags & kCGEventFlagMaskShift) != 0; break;
        case hid::kLCtrl: case hid::kRCtrl: down = (flags & kCGEventFlagMaskControl) != 0; break;
        case hid::kLAlt: case hid::kRAlt: down = (flags & kCGEventFlagMaskAlternate) != 0; break;
        case hid::kLGui: case hid::kRGui: down = (flags & kCGEventFlagMaskCommand) != 0; break;
        case hid::kCapsLock: down = (flags & kCGEventFlagMaskAlphaShift) != 0; break;
        default: down = true; break;
      }
      bool consumed = engine->localKey(h, down);
      return consumed ? nullptr : event;
    }
    case kCGEventMouseMoved:
    case kCGEventLeftMouseDragged:
    case kCGEventRightMouseDragged:
    case kCGEventOtherMouseDragged: {
      CGPoint p = CGEventGetLocation(event);
      bool consumed = engine->localMouseMove(int(p.x), int(p.y));
      return consumed ? nullptr : event;
    }
    case kCGEventLeftMouseDown: case kCGEventLeftMouseUp:
      return engine->localMouseButton(1, type == kCGEventLeftMouseDown) ? nullptr : event;
    case kCGEventRightMouseDown: case kCGEventRightMouseUp:
      return engine->localMouseButton(2, type == kCGEventRightMouseDown) ? nullptr : event;
    case kCGEventOtherMouseDown: case kCGEventOtherMouseUp:
      return engine->localMouseButton(3, type == kCGEventOtherMouseDown) ? nullptr : event;
    case kCGEventScrollWheel: {
      int64_t dy = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis1);
      int64_t dx = CGEventGetIntegerValueField(event, kCGScrollWheelEventDeltaAxis2);
      bool consumed = engine->localMouseWheel(int(dx), int(dy));
      return consumed ? nullptr : event;
    }
    default:
      return event;
  }
}

struct MacCapture : IInputCapture {
  CFMachPortRef tap = nullptr;
  CFRunLoopRef runloop = nullptr;
  std::thread thread;
  std::promise<bool> startedPromise;
  bool startedFlag = false;

  bool start() override {
    if (!AXIsProcessTrusted()) {
      OSYN_LOGE("macOS Accessibility permission not granted. Open System Settings > Privacy & Security > Accessibility and enable OpenSynergy, then restart it.");
      return false;
    }
    thread = std::thread([this]() {
      CGEventMask mask = 0;
      mask |= CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
      mask |= CGEventMaskBit(kCGEventMouseMoved);
      mask |= CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventLeftMouseUp) | CGEventMaskBit(kCGEventLeftMouseDragged);
      mask |= CGEventMaskBit(kCGEventRightMouseDown) | CGEventMaskBit(kCGEventRightMouseUp) | CGEventMaskBit(kCGEventRightMouseDragged);
      mask |= CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventOtherMouseUp) | CGEventMaskBit(kCGEventOtherMouseDragged);
      mask |= CGEventMaskBit(kCGEventScrollWheel);
      // refcon: engine pointer is set by owner below via global trampoline storage
      tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, tapCallback, enginePtr);
      if (!tap) {
        OSYN_LOGE("CGEventTapCreate failed (permission?)");
        startedPromise.set_value(false);
        return;
      }
      CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
      runloop = CFRunLoopGetCurrent();
      CFRunLoopAddSource(runloop, src, kCFRunLoopDefaultMode);
      startedPromise.set_value(true);
      CFRunLoopRun();
      CFRunLoopRemoveSource(runloop, src, kCFRunLoopDefaultMode);
      CFRelease(src);
      CFMachPortInvalidate(tap);
      CFRelease(tap);
      tap = nullptr;
      runloop = nullptr;
    });
    auto fut = startedPromise.get_future();
    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      OSYN_LOGE("capture thread did not start in time");
      return false;
    }
    startedFlag = fut.get();
    return startedFlag;
  }

  void stop() override {
    if (runloop) CFRunLoopStop(runloop);
    if (thread.joinable()) thread.join();
  }
  Engine* enginePtr = nullptr;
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
