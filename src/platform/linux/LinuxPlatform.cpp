// Linux platform layer (X11 + XTest + XRandR + XFixes, or Null fallback on headless builds).
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>

#ifdef OSYN_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/Xfixes.h>
#endif

namespace osyn {
namespace {

#ifdef OSYN_HAVE_X11

struct LinuxScreenInfo : IScreenInfo {
  int width() const override { return virtualBounds().w; }
  int height() const override { return virtualBounds().h; }

  MonitorRect virtualBounds() const override {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return MonitorRect{0, 0, 1920, 1080, true};
    int scr = DefaultScreen(dpy);
    int w = DisplayWidth(dpy, scr);
    int h = DisplayHeight(dpy, scr);
    XCloseDisplay(dpy);
    return MonitorRect{0, 0, std::max(1, w), std::max(1, h), true};
  }

  std::vector<MonitorRect> monitors() const override {
    std::vector<MonitorRect> out;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return {MonitorRect{0, 0, 1920, 1080, true}};
    Window root = DefaultRootWindow(dpy);
    int nMon = 0;
    XRRMonitorInfo* info = XRRGetMonitors(dpy, root, True, &nMon);
    if (info && nMon > 0) {
      for (int i = 0; i < nMon; ++i) {
        out.push_back(MonitorRect{info[i].x, info[i].y, std::max(1, info[i].width),
                                  std::max(1, info[i].height), info[i].primary != 0});
      }
      XRRFreeMonitors(info);
    } else {
      int scr = DefaultScreen(dpy);
      out.push_back(MonitorRect{0, 0, DisplayWidth(dpy, scr), DisplayHeight(dpy, scr), true});
    }
    XCloseDisplay(dpy);
    return out;
  }

  bool cursorPos(int& x, int& y) const override {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    Window root = DefaultRootWindow(dpy), rw, cw;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    Bool ok = XQueryPointer(dpy, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask);
    XCloseDisplay(dpy);
    if (!ok) return false;
    x = rx; y = ry;
    return true;
  }
};

struct LinuxInjector : IInputInjector {
  std::mutex mu;
  Display* dpy = nullptr;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  bool cursorHidden = false;

  LinuxInjector() { dpy = XOpenDisplay(nullptr); }
  ~LinuxInjector() {
    std::lock_guard<std::mutex> lk(mu);
    if (dpy) {
      if (cursorHidden) XFixesShowCursor(dpy, DefaultRootWindow(dpy));
      XFlush(dpy);
      XCloseDisplay(dpy);
      dpy = nullptr;
    }
  }

  bool checkPermission(std::string& reason) const override {
    if (!dpy) {
      reason = "Cannot open X11 display (check $DISPLAY or X11 session; Wayland requires XWayland/X11).";
      return false;
    }
    return true;
  }

  void moveTo(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    XTestFakeMotionEvent(dpy, DefaultScreen(dpy), x, y, CurrentTime);
    XFlush(dpy);
  }

  void beginRemoteCapture(int parkX, int parkY) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    XTestFakeMotionEvent(dpy, DefaultScreen(dpy), parkX, parkY, CurrentTime);
    if (!cursorHidden) {
      XFixesHideCursor(dpy, DefaultRootWindow(dpy));
      cursorHidden = true;
    }
    XFlush(dpy);
  }

  void endRemoteCapture(int returnX, int returnY) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    if (cursorHidden) {
      XFixesShowCursor(dpy, DefaultRootWindow(dpy));
      cursorHidden = false;
    }
    XTestFakeMotionEvent(dpy, DefaultScreen(dpy), returnX, returnY, CurrentTime);
    XFlush(dpy);
  }

  void buttonLocked(int which, bool down) {
    if (!dpy) return;
    if (down) pressedButtons.insert(which); else pressedButtons.erase(which);
    unsigned int xb = 1;
    switch (which) {
      case 1: xb = 1; break;
      case 2: xb = 3; break;
      case 3: xb = 2; break;
      case 4: xb = 8; break;
      case 5: xb = 9; break;
      default: return;
    }
    XTestFakeButtonEvent(dpy, xb, down ? True : False, CurrentTime);
    XFlush(dpy);
  }

  void button(int which, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    buttonLocked(which, down);
  }

  void wheel(int dx, int dy) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    auto pulse = [&](unsigned int b, int n) {
      for (int i = 0; i < n; ++i) {
        XTestFakeButtonEvent(dpy, b, True, CurrentTime);
        XTestFakeButtonEvent(dpy, b, False, CurrentTime);
      }
    };
    if (dy > 0) pulse(4, dy);
    else if (dy < 0) pulse(5, -dy);
    if (dx < 0) pulse(6, -dx);
    else if (dx > 0) pulse(7, dx);
    XFlush(dpy);
  }

  void keyLocked(uint16_t hidUsage, bool down) {
    if (!dpy) return;
    uint32_t sym = x11KeySymFromHid(hidUsage);
    if (sym == 0) return;
    KeyCode kc = XKeysymToKeycode(dpy, KeySym(sym));
    if (kc == 0) return;
    if (down) pressedKeys.insert(hidUsage); else pressedKeys.erase(hidUsage);
    XTestFakeKeyEvent(dpy, kc, down ? True : False, CurrentTime);
    XFlush(dpy);
  }

  void key(uint16_t hidUsage, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    keyLocked(hidUsage, down);
  }

  void wakeDisplay() override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    XResetScreenSaver(dpy);
    XFlush(dpy);
  }

  void releaseAll() override {
    std::lock_guard<std::mutex> lk(mu);
    auto bs = pressedButtons;
    auto ks = pressedKeys;
    for (int b : bs) buttonLocked(b, false);
    for (uint16_t h : ks) keyLocked(h, false);
  }
};

struct LinuxCapture : IInputCapture {
  Engine* enginePtr = nullptr;
  std::atomic<bool> running{false};
  std::thread thread;

  bool start() override {
    Display* test = XOpenDisplay(nullptr);
    if (!test) {
      OSYN_LOGE("Linux X11 capture failed: cannot open $DISPLAY");
      return false;
    }
    XCloseDisplay(test);
    running.store(true, std::memory_order_release);
    thread = std::thread([this]() { loop(); });
    return true;
  }

  void stop() override {
    running.store(false, std::memory_order_release);
    if (thread.joinable()) thread.join();
  }

  void loop() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return;
    Window root = DefaultRootWindow(dpy);
    bool grabbed = false;

    while (running.load(std::memory_order_acquire)) {
      bool remote = enginePtr->isRemoteActive();
      if (remote && !grabbed) {
        XGrabPointer(dpy, root, False,
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        grabbed = true;
      } else if (!remote && grabbed) {
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        XFlush(dpy);
        grabbed = false;
      }

      if (grabbed) {
        while (XPending(dpy) > 0) {
          XEvent ev;
          XNextEvent(dpy, &ev);
          switch (ev.type) {
            case MotionNotify:
              enginePtr->localMouseMove(ev.xmotion.x_root, ev.xmotion.y_root);
              break;
            case ButtonPress:
            case ButtonRelease: {
              bool down = (ev.type == ButtonPress);
              unsigned int b = ev.xbutton.button;
              if (b == 1) enginePtr->localMouseButton(1, down);
              else if (b == 2) enginePtr->localMouseButton(3, down);
              else if (b == 3) enginePtr->localMouseButton(2, down);
              else if (b == 8) enginePtr->localMouseButton(4, down);
              else if (b == 9) enginePtr->localMouseButton(5, down);
              else if (down && b == 4) enginePtr->localMouseWheel(0, 1);
              else if (down && b == 5) enginePtr->localMouseWheel(0, -1);
              else if (down && b == 6) enginePtr->localMouseWheel(-1, 0);
              else if (down && b == 7) enginePtr->localMouseWheel(1, 0);
              break;
            }
            case KeyPress:
            case KeyRelease: {
              KeySym sym = XLookupKeysym(&ev.xkey, 0);
              uint16_t h = hidFromX11KeySym(uint32_t(sym));
              if (h != hid::kNone) enginePtr->localKey(h, ev.type == KeyPress);
              break;
            }
            default: break;
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      } else {
        Window rw, cw;
        int rx = 0, ry = 0, wx = 0, wy = 0;
        unsigned int mask = 0;
        if (XQueryPointer(dpy, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask)) {
          enginePtr->localMouseMove(rx, ry);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      }
    }
    if (grabbed) {
      XUngrabPointer(dpy, CurrentTime);
      XUngrabKeyboard(dpy, CurrentTime);
    }
    XCloseDisplay(dpy);
  }
};

#endif  // OSYN_HAVE_X11

}  // namespace

std::unique_ptr<IScreenInfo> createRealScreenInfo() {
#ifdef OSYN_HAVE_X11
  return std::make_unique<LinuxScreenInfo>();
#else
  return std::make_unique<NullScreenInfo>(1920, 1080);
#endif
}

std::unique_ptr<IInputInjector> createRealInjector() {
#ifdef OSYN_HAVE_X11
  return std::make_unique<LinuxInjector>();
#else
  return std::make_unique<NullInjector>();
#endif
}

std::unique_ptr<IInputCapture> createRealCapture(Engine& engine) {
#ifdef OSYN_HAVE_X11
  auto c = std::make_unique<LinuxCapture>();
  c->enginePtr = &engine;
  return c;
#else
  (void)engine;
  return std::make_unique<NullCapture>();
#endif
}

}  // namespace osyn
