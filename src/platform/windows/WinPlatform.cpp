// Windows platform layer: WH_KEYBOARD_LL / WH_MOUSE_LL capture, SendInput injection.
// Targets Windows 7 SP1 x86: only APIs available on Win7 are used
// (no GetDpiForSystem, no newer metrics).
#include <windows.h>
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <future>
#include <mutex>
#include <set>
#include <thread>

namespace osyn {
namespace {

struct WinScreenInfo : IScreenInfo {
  WinScreenInfo() {
    // Win7 has no per-monitor DPI APIs; declare system DPI awareness once.
    static bool aware = false;
    if (!aware) { SetProcessDPIAware(); aware = true; }
  }
  int width() const override { return GetSystemMetrics(SM_CXSCREEN); }
  int height() const override { return GetSystemMetrics(SM_CYSCREEN); }
  bool cursorPos(int& x, int& y) const override {
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    x = int(pt.x);
    y = int(pt.y);
    return true;
  }
};

struct WinInjector : IInputInjector {
  std::mutex mu;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;

  static void send(const INPUT& in) {
    SendInput(1, const_cast<INPUT*>(&in), sizeof(INPUT));
  }

  void moveTo(int x, int y) override {
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (sw > 1) {
      int64_t dx = (int64_t(x) * 65535 + (sw - 1) / 2) / (sw - 1);
      in.mi.dx = LONG(std::min<int64_t>(65535, std::max<int64_t>(0, dx)));
    }
    if (sh > 1) {
      int64_t dy = (int64_t(y) * 65535 + (sh - 1) / 2) / (sh - 1);
      in.mi.dy = LONG(std::min<int64_t>(65535, std::max<int64_t>(0, dy)));
    }
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    send(in);
  }

  void beginRemoteCapture(int parkX, int parkY) override { SetCursorPos(parkX, parkY); }
  void endRemoteCapture(int returnX, int returnY) override { SetCursorPos(returnX, returnY); }
  void warpLocal(int x, int y) override { SetCursorPos(x, y); }

  void buttonLocked(int which, bool down) {
    if (down) pressedButtons.insert(which);
    else pressedButtons.erase(which);
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (which) {
      case 2: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
      case 3: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
      default: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    }
    send(in);
  }

  void button(int which, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    buttonLocked(which, down);
  }

  void wheel(int dx, int dy) override {
    if (dy != 0) {
      INPUT in{};
      in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_WHEEL;
      in.mi.mouseData = DWORD(dy * WHEEL_DELTA);
      send(in);
    }
    if (dx != 0) {
      INPUT in{};
      in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
      in.mi.mouseData = DWORD(dx * WHEEL_DELTA);
      send(in);
    }
  }

  void keyLocked(uint16_t hidUsage, bool down) {
    bool ext = false;
    int scan = winScanFromHid(hidUsage, ext);
    int vk = winVkFromHid(hidUsage);
    if (scan < 0 && vk == 0) return;
    if (down) pressedKeys.insert(hidUsage);
    else pressedKeys.erase(hidUsage);
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    if (scan >= 0) {
      // Per MSDN: wVk should be 0 when KEYEVENTF_SCANCODE is specified.
      in.ki.wVk = 0;
      in.ki.wScan = WORD(scan);
      in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
    } else {
      in.ki.wVk = WORD(vk);
      in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    }
    send(in);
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

struct WinCapture;
std::atomic<WinCapture*> g_capture{nullptr};

struct WinCapture : IInputCapture {
  Engine* enginePtr = nullptr;
  std::thread thread;
  std::atomic<DWORD> threadId{0};
  HHOOK hKeyboard = nullptr, hMouse = nullptr;
  int64_t enterRemoteMs = 0;

  static LRESULT CALLBACK keyboardHook(int code, WPARAM wParam, LPARAM lParam) {
    WinCapture* cap = g_capture.load(std::memory_order_acquire);
    if (code != HC_ACTION || !cap || !cap->enginePtr) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    if (wParam != WM_KEYDOWN && wParam != WM_SYSKEYDOWN &&
        wParam != WM_KEYUP && wParam != WM_SYSKEYUP) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    KBDLLHOOKSTRUCT* kbd = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
    if (kbd->flags & LLKHF_INJECTED) return CallNextHookEx(nullptr, code, wParam, lParam);
    uint16_t h = hidFromWinVk(int(kbd->vkCode));
    if (kbd->vkCode == VK_RETURN && (kbd->flags & LLKHF_EXTENDED)) h = hid::kKpEnter;
    if (h == hid::kNone) return CallNextHookEx(nullptr, code, wParam, lParam);
    bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool consumed = cap->enginePtr->localKey(h, down);
    return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
  }

  static LRESULT CALLBACK mouseHook(int code, WPARAM wParam, LPARAM lParam) {
    WinCapture* cap = g_capture.load(std::memory_order_acquire);
    if (code != HC_ACTION || !cap || !cap->enginePtr) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    MSLLHOOKSTRUCT* m = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
    if (m->flags & LLMHF_INJECTED) return CallNextHookEx(nullptr, code, wParam, lParam);
    Engine* engine = cap->enginePtr;
    bool consumed = false;
    switch (wParam) {
      case WM_MOUSEMOVE: {
        if (engine->isRemoteActive()) {
          // Returning 1 swallows the move so the physical cursor stays parked;
          // m->pt - GetCursorPos() gives the exact hardware relative delta.
          POINT cur{};
          if (GetCursorPos(&cur)) {
            int dx = int(m->pt.x - cur.x);
            int dy = int(m->pt.y - cur.y);
            int sw = GetSystemMetrics(SM_CXSCREEN);
            int sh = GetSystemMetrics(SM_CYSCREEN);
            // Ignore rare queued pre-warp edge event right after entering remote mode.
            if (nowMs() - cap->enterRemoteMs < 40 &&
                (std::abs(dx) > sw / 3 || std::abs(dy) > sh / 3)) {
              return 1;
            }
            consumed = (dx == 0 && dy == 0) ? true : engine->localMouseDelta(dx, dy);
            if (consumed && engine->isRemoteActive()) {
              auto [px, py] = engine->parkPoint();
              if (std::abs(int(cur.x) - px) > 100 || std::abs(int(cur.y) - py) > 100) {
                SetCursorPos(px, py);
              }
            }
          } else {
            consumed = engine->localMouseMove(int(m->pt.x), int(m->pt.y));
          }
        } else {
          consumed = engine->localMouseMove(int(m->pt.x), int(m->pt.y));
          if (consumed && engine->isRemoteActive()) {
            cap->enterRemoteMs = nowMs();
          }
        }
        break;
      }
      case WM_LBUTTONDOWN: consumed = engine->localMouseButton(1, true); break;
      case WM_LBUTTONUP:   consumed = engine->localMouseButton(1, false); break;
      case WM_RBUTTONDOWN: consumed = engine->localMouseButton(2, true); break;
      case WM_RBUTTONUP:   consumed = engine->localMouseButton(2, false); break;
      case WM_MBUTTONDOWN: consumed = engine->localMouseButton(3, true); break;
      case WM_MBUTTONUP:   consumed = engine->localMouseButton(3, false); break;
      case WM_MOUSEWHEEL: {
        // In WH_MOUSE_LL, the wheel delta is in HIWORD(m->mouseData), NOT wParam!
        short raw = static_cast<short>(HIWORD(m->mouseData));
        int delta = int(raw) / int(WHEEL_DELTA);
        if (delta == 0 && raw != 0) delta = (raw > 0) ? 1 : -1;
        consumed = engine->localMouseWheel(0, delta);
        break;
      }
      case WM_MOUSEHWHEEL: {
        short raw = static_cast<short>(HIWORD(m->mouseData));
        int delta = int(raw) / int(WHEEL_DELTA);
        if (delta == 0 && raw != 0) delta = (raw > 0) ? 1 : -1;
        consumed = engine->localMouseWheel(delta, 0);
        break;
      }
      default: break;
    }
    return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
  }

  bool start() override {
    g_capture.store(this, std::memory_order_release);
    auto startedPromise = std::make_shared<std::promise<bool>>();
    auto fut = startedPromise->get_future();

    thread = std::thread([this, startedPromise]() {
      // Force thread message queue creation BEFORE publishing threadId / setting promise,
      // otherwise PostThreadMessage(WM_QUIT) from stop() could race and fail silently!
      MSG msg{};
      PeekMessageA(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
      threadId.store(GetCurrentThreadId(), std::memory_order_release);

      hKeyboard = SetWindowsHookExA(WH_KEYBOARD_LL, keyboardHook, GetModuleHandleA(nullptr), 0);
      hMouse = SetWindowsHookExA(WH_MOUSE_LL, mouseHook, GetModuleHandleA(nullptr), 0);
      bool ok = (hKeyboard != nullptr && hMouse != nullptr);
      if (!ok) {
        OSYN_LOGE("SetWindowsHookEx failed (error " + std::to_string(GetLastError()) + ")");
        if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
        if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
        threadId.store(0, std::memory_order_release);
        startedPromise->set_value(false);
        return;
      }
      startedPromise->set_value(true);
      while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
      }
      if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
      if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
      threadId.store(0, std::memory_order_release);
    });

    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      OSYN_LOGE("Windows hook thread did not start in time");
      return false;
    }
    bool ok = fut.get();
    if (!ok) {
      if (thread.joinable()) thread.join();
      g_capture.store(nullptr, std::memory_order_release);
    }
    return ok;
  }

  void stop() override {
    DWORD tid = threadId.load(std::memory_order_acquire);
    if (tid != 0) PostThreadMessageA(tid, WM_QUIT, 0, 0);
    if (thread.joinable()) thread.join();
    g_capture.store(nullptr, std::memory_order_release);
  }
};

}  // namespace

std::unique_ptr<IScreenInfo> createRealScreenInfo() { return std::make_unique<WinScreenInfo>(); }
std::unique_ptr<IInputInjector> createRealInjector() { return std::make_unique<WinInjector>(); }
std::unique_ptr<IInputCapture> createRealCapture(Engine& engine) {
  auto c = std::make_unique<WinCapture>();
  c->enginePtr = &engine;
  return c;
}

}  // namespace osyn
