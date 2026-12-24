// Linux platform layer (X11 + XTest + XRandR + XFixes, or Null fallback on headless builds).
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#ifdef OSYN_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/Xfixes.h>
#include <poll.h>
#endif

namespace osyn {
namespace {

#ifdef OSYN_HAVE_X11

int osynXErrorHandler(Display*, XErrorEvent* ev) {
  if (ev) {
    OSYN_LOGW("X11 non-fatal error code=" + std::to_string(int(ev->error_code)) +
              " req=" + std::to_string(int(ev->request_code)));
  }
  return 0;
}

void ensureX11Initialized() {
  static std::once_flag once;
  std::call_once(once, [] {
    XInitThreads();
    XSetErrorHandler(osynXErrorHandler);
  });
}

struct LinuxScreenInfo : IScreenInfo {
  mutable std::mutex mu_;
  Display* dpy_ = nullptr;
  bool hasRandr15_ = false;
  mutable int64_t lastRefreshMs_ = 0;
  mutable MonitorRect cachedBounds_{0, 0, 1920, 1080, true};
  mutable std::vector<MonitorRect> cachedMons_;

  LinuxScreenInfo() {
    ensureX11Initialized();
    dpy_ = XOpenDisplay(nullptr);
    if (dpy_) {
      int evBase = 0, errBase = 0;
      if (XRRQueryExtension(dpy_, &evBase, &errBase)) {
        int maj = 0, min = 0;
        if (XRRQueryVersion(dpy_, &maj, &min) && (maj > 1 || (maj == 1 && min >= 5))) {
          hasRandr15_ = true;
        }
      }
    }
  }

  ~LinuxScreenInfo() override {
    std::lock_guard<std::mutex> lk(mu_);
    if (dpy_) {
      XCloseDisplay(dpy_);
      dpy_ = nullptr;
    }
  }

  void refreshLocked(bool force) const {
    if (!dpy_) return;
    int64_t now = nowMs();
    if (!force && !cachedMons_.empty() && (now - lastRefreshMs_ < 1000)) return;
    lastRefreshMs_ = now;
    int scr = DefaultScreen(dpy_);
    int dw = std::max(1, DisplayWidth(dpy_, scr));
    int dh = std::max(1, DisplayHeight(dpy_, scr));
    cachedBounds_ = MonitorRect{0, 0, dw, dh, true};
    cachedMons_.clear();
    if (hasRandr15_) {
      Window root = DefaultRootWindow(dpy_);
      int nMon = 0;
      XRRMonitorInfo* info = XRRGetMonitors(dpy_, root, True, &nMon);
      if (info && nMon > 0) {
        int minX = info[0].x, minY = info[0].y;
        int maxX = info[0].x + info[0].width, maxY = info[0].y + info[0].height;
        for (int i = 0; i < nMon; ++i) {
          int mw = std::max(1, info[i].width);
          int mh = std::max(1, info[i].height);
          minX = std::min(minX, info[i].x);
          minY = std::min(minY, info[i].y);
          maxX = std::max(maxX, info[i].x + mw);
          maxY = std::max(maxY, info[i].y + mh);
          cachedMons_.push_back(MonitorRect{info[i].x, info[i].y, mw, mh, info[i].primary != 0});
        }
        XRRFreeMonitors(info);
        cachedBounds_ = MonitorRect{minX, minY, std::max(1, maxX - minX), std::max(1, maxY - minY), true};
        return;
      }
      if (info) XRRFreeMonitors(info);
    }
    cachedMons_.push_back(cachedBounds_);
  }

  int width() const override { return virtualBounds().w; }
  int height() const override { return virtualBounds().h; }

  MonitorRect virtualBounds() const override {
    std::lock_guard<std::mutex> lk(mu_);
    refreshLocked(false);
    return cachedBounds_;
  }

  std::vector<MonitorRect> monitors() const override {
    std::lock_guard<std::mutex> lk(mu_);
    refreshLocked(false);
    if (cachedMons_.empty()) return {cachedBounds_};
    return cachedMons_;
  }

  bool cursorPos(int& x, int& y) const override {
    std::lock_guard<std::mutex> lk(mu_);
    if (!dpy_) return false;
    refreshLocked(false);
    Window root = DefaultRootWindow(dpy_), rw, cw;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(dpy_, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask)) return false;
    x = rx - cachedBounds_.x;
    y = ry - cachedBounds_.y;
    return true;
  }
};

struct LinuxInjector : IInputInjector {
  std::mutex mu;
  Display* dpy = nullptr;
  bool hasXTest = false;
  bool hasXFixes = false;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  bool cursorHidden = false;

  LinuxInjector() {
    ensureX11Initialized();
    dpy = XOpenDisplay(nullptr);
    if (dpy) {
      int ev = 0, err = 0, maj = 0, min = 0;
      hasXTest = XTestQueryExtension(dpy, &ev, &err, &maj, &min) != False;
      hasXFixes = XFixesQueryExtension(dpy, &ev, &err) != False;
    }
  }
  ~LinuxInjector() override {
    std::lock_guard<std::mutex> lk(mu);
    if (dpy) {
      if (cursorHidden && hasXFixes) XFixesShowCursor(dpy, DefaultRootWindow(dpy));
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
    if (!hasXTest) {
      reason = "X11 server does not support the XTest extension required for input injection.";
      return false;
    }
    return true;
  }

  void moveTo(int x, int y) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy || !hasXTest) return;
    XTestFakeMotionEvent(dpy, DefaultScreen(dpy), x, y, CurrentTime);
    XFlush(dpy);
  }

  void beginRemoteCapture(int parkX, int parkY) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    if (hasXTest) XTestFakeMotionEvent(dpy, DefaultScreen(dpy), parkX, parkY, CurrentTime);
    if (!cursorHidden && hasXFixes) {
      XFixesHideCursor(dpy, DefaultRootWindow(dpy));
      cursorHidden = true;
    }
    XFlush(dpy);
  }

  void endRemoteCapture(int returnX, int returnY) override {
    std::lock_guard<std::mutex> lk(mu);
    if (!dpy) return;
    if (cursorHidden && hasXFixes) {
      XFixesShowCursor(dpy, DefaultRootWindow(dpy));
      cursorHidden = false;
    }
    if (hasXTest) XTestFakeMotionEvent(dpy, DefaultScreen(dpy), returnX, returnY, CurrentTime);
    XFlush(dpy);
  }

  void buttonLocked(int which, bool down) {
    if (!dpy || !hasXTest) return;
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
    if (!dpy || !hasXTest) return;
    // Clamp notch counts to prevent INT_MIN negation UB and Xorg freeze DoS.
    dx = std::clamp(dx, -50, 50);
    dy = std::clamp(dy, -50, 50);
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
    if (!dpy || !hasXTest) return;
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
    smoothRemX_ = 0;
    smoothRemY_ = 0;
  }
};

struct LinuxCapture : IInputCapture {
  Engine* enginePtr = nullptr;
  std::atomic<bool> running{false};
  std::thread thread;

  ~LinuxCapture() override { stop(); }

  bool start() override {
    ensureX11Initialized();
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

  static void setPassiveHotkeys(Display* dpy, Window root, bool enable) {
    const unsigned int lockCombos[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
    auto applyKey = [&](KeySym sym, unsigned int baseMod) {
      KeyCode kc = XKeysymToKeycode(dpy, sym);
      if (kc == 0) return;
      for (unsigned int lm : lockCombos) {
        if (enable) {
          XGrabKey(dpy, int(kc), baseMod | lm, root, False, GrabModeAsync, GrabModeAsync);
        } else {
          XUngrabKey(dpy, int(kc), baseMod | lm, root);
        }
      }
    };
    applyKey(XK_Scroll_Lock, 0);
    const unsigned int ctrlAlt = ControlMask | Mod1Mask;
    applyKey(XK_Escape, ctrlAlt);
    applyKey(XK_Left, ctrlAlt);
    applyKey(XK_Right, ctrlAlt);
    applyKey(XK_Up, ctrlAlt);
    applyKey(XK_Down, ctrlAlt);
    for (KeySym k = XK_1; k <= XK_9; ++k) applyKey(k, ctrlAlt);
    XFlush(dpy);
  }

  static uint16_t lookupHidFromXKey(XKeyEvent& kev) {
    KeySym sym0 = XLookupKeysym(&kev, 0);
    uint16_t h = hidFromX11KeySym(uint32_t(sym0));
    if (h == hid::kNone) {
      KeySym sym1 = XLookupKeysym(&kev, 1);
      h = hidFromX11KeySym(uint32_t(sym1));
    }
    return h;
  }

  void loop() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return;
    Window root = DefaultRootWindow(dpy);
    bool grabbed = false;
    bool hostHotkeysActive = false;
    bool prevCtrl = false, prevAlt = false, prevLeftBtn = false;
    int lastRootX = 0, lastRootY = 0;
    bool ignoringWarp = false;
    int warpTargetX = 0, warpTargetY = 0;

    setPassiveHotkeys(dpy, root, true);
    hostHotkeysActive = true;

    while (running.load(std::memory_order_acquire)) {
      bool remote = enginePtr->isRemoteActive();
      if (remote && !grabbed) {
        if (hostHotkeysActive) {
          setPassiveHotkeys(dpy, root, false);
          hostHotkeysActive = false;
        }
        int pg = XGrabPointer(dpy, root, False,
                              ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                              GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        int kg = XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        if (pg != GrabSuccess || kg != GrabSuccess) {
          if (pg == GrabSuccess) XUngrabPointer(dpy, CurrentTime);
          if (kg == GrabSuccess) XUngrabKeyboard(dpy, CurrentTime);
          XFlush(dpy);
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          continue;
        }
        grabbed = true;
        auto [px, py] = enginePtr->parkPoint();
        XWarpPointer(dpy, None, root, 0, 0, 0, 0, px, py);
        XFlush(dpy);
        lastRootX = warpTargetX = px;
        lastRootY = warpTargetY = py;
        ignoringWarp = true;
      } else if (!remote && grabbed) {
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        XFlush(dpy);
        grabbed = false;
        ignoringWarp = false;
        setPassiveHotkeys(dpy, root, true);
        hostHotkeysActive = true;
      }

      if (grabbed) {
        struct pollfd pfd{};
        pfd.fd = ConnectionNumber(dpy);
        pfd.events = POLLIN;
        if (XPending(dpy) == 0) ::poll(&pfd, 1, 8);

        while (XPending(dpy) > 0 && running.load(std::memory_order_acquire)) {
          XEvent ev;
          XNextEvent(dpy, &ev);
          switch (ev.type) {
            case MotionNotify: {
              int rx = ev.xmotion.x_root;
              int ry = ev.xmotion.y_root;
              if (ignoringWarp && rx == warpTargetX && ry == warpTargetY) {
                ignoringWarp = false;
                lastRootX = rx;
                lastRootY = ry;
                break;
              }
              int dx = rx - lastRootX;
              int dy = ry - lastRootY;
              lastRootX = rx;
              lastRootY = ry;
              if (dx != 0 || dy != 0) enginePtr->localMouseDelta(dx, dy);
              if (!enginePtr->isRemoteActive()) break;
              auto [px, py] = enginePtr->parkPoint();
              if (std::abs(rx - px) > 60 || std::abs(ry - py) > 60) {
                XWarpPointer(dpy, None, root, 0, 0, 0, 0, px, py);
                XFlush(dpy);
                warpTargetX = lastRootX = px;
                warpTargetY = lastRootY = py;
                ignoringWarp = true;
              }
              break;
            }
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
              uint16_t h = lookupHidFromXKey(ev.xkey);
              if (h != hid::kNone) enginePtr->localKey(h, ev.type == KeyPress);
              break;
            }
            default:
              break;
          }
          // Break out immediately if Engine switched back to Host so we ungrab without delay.
          if (!enginePtr->isRemoteActive()) break;
        }
      } else {
        // Process passive host hotkeys (ScrollLock, Ctrl+Alt+Arrows/1..9/Esc).
        while (XPending(dpy) > 0) {
          XEvent ev;
          XNextEvent(dpy, &ev);
          if (ev.type == KeyPress || ev.type == KeyRelease) {
            bool ctrl = (ev.xkey.state & ControlMask) != 0;
            bool alt = (ev.xkey.state & Mod1Mask) != 0;
            if (ctrl != prevCtrl) { prevCtrl = ctrl; enginePtr->localKey(hid::kLCtrl, ctrl); }
            if (alt != prevAlt) { prevAlt = alt; enginePtr->localKey(hid::kLAlt, alt); }
            uint16_t h = lookupHidFromXKey(ev.xkey);
            if (h != hid::kNone) enginePtr->localKey(h, ev.type == KeyPress);
          }
        }
        Window rw, cw;
        int rx = 0, ry = 0, wx = 0, wy = 0;
        unsigned int mask = 0;
        if (XQueryPointer(dpy, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask)) {
          bool ctrl = (mask & ControlMask) != 0;
          bool alt = (mask & Mod1Mask) != 0;
          bool leftBtn = (mask & Button1Mask) != 0;
          if (ctrl != prevCtrl) { prevCtrl = ctrl; enginePtr->localKey(hid::kLCtrl, ctrl); }
          if (alt != prevAlt) { prevAlt = alt; enginePtr->localKey(hid::kLAlt, alt); }
          if (leftBtn != prevLeftBtn) { prevLeftBtn = leftBtn; enginePtr->localMouseButton(1, leftBtn); }
          enginePtr->localMouseMove(rx, ry);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      }
    }
    if (grabbed) {
      XUngrabPointer(dpy, CurrentTime);
      XUngrabKeyboard(dpy, CurrentTime);
    }
    if (hostHotkeysActive) setPassiveHotkeys(dpy, root, false);
    XFlush(dpy);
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
