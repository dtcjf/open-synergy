// Windows platform layer: WH_KEYBOARD_LL / WH_MOUSE_LL capture, SendInput injection.
// Targets Windows 7 SP1 x86: only APIs available on Win7 are used
// (no GetDpiForSystem, no newer metrics). Build with VS2019 (v142).
#include <windows.h>
#include "Engine.h"
#include "KeyMap.h"
#include "Logger.h"
#include "PlatformReal.h"
#include <future>
#include <set>
#include <thread>

namespace osyn {
namespace {

struct WinScreenInfo : IScreenInfo {
  WinScreenInfo() {
    // Win7 has no per-monitor DPI APIs; declare DPI awareness once.
    static bool aware = false;
    if (!aware) { SetProcessDPIAware(); aware = true; }
  }
  int width() const override { return GetSystemMetrics(SM_CXSCREEN); }
  int height() const override { return GetSystemMetrics(SM_CYSCREEN); }
  bool cursorPos(int& x, int& y) const override {
    POINT pt{}; if (!GetCursorPos(&pt)) return false;
    x = int(pt.x); y = int(pt.y); return true;
  }
};

struct WinInjector : IInputInjector {
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  int screenW = 1920, screenH = 1080;

  WinInjector() {
    screenW = GetSystemMetrics(SM_CXSCREEN);
    screenH = GetSystemMetrics(SM_CYSCREEN);
  }
  static void send(const INPUT& in) { SendInput(1, const_cast<INPUT*>(&in), sizeof(INPUT)); }

  void moveTo(int x, int y) override {
    INPUT in{}; in.type = INPUT_MOUSE;
    in.mi.dx = screenW > 1 ? LONG(x * 65535 / (screenW - 1)) : 0;
    in.mi.dy = screenH > 1 ? LONG(y * 65535 / (screenH - 1)) : 0;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    send(in);
  }
  void warpLocal(int x, int y) override { SetCursorPos(x, y); }

  void button(int which, bool down) override {
    if (down) pressedButtons.insert(which); else pressedButtons.erase(which);
    INPUT in{}; in.type = INPUT_MOUSE;
    switch (which) {
      case 2: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
      case 3: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
      default: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    }
    send(in);
  }
  void wheel(int dx, int dy) override {
    if (dy != 0) {
      INPUT in{}; in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_WHEEL; in.mi.mouseData = DWORD(dy * WHEEL_DELTA);
      send(in);
    }
    if (dx != 0) {
      INPUT in{}; in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_HWHEEL; in.mi.mouseData = DWORD(dx * WHEEL_DELTA);
      send(in);
    }
  }
  void key(uint16_t hidUsage, bool down) override {
    bool ext = false;
    int scan = winScanFromHid(hidUsage, ext);
    int vk = winVkFromHid(hidUsage);
    if (scan < 0 && vk == 0) return;
    if (down) pressedKeys.insert(hidUsage); else pressedKeys.erase(hidUsage);
    INPUT in{}; in.type = INPUT_KEYBOARD;
    if (scan >= 0) {
      in.ki.wScan = WORD(scan);
      in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
      // Virtual-key field also set for apps that read it; SendInput prefers scan when flagged.
      in.ki.wVk = WORD(vk);
    } else {
      in.ki.wVk = WORD(vk);
      in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    }
    send(in);
  }
  void releaseAll() override {
    auto ks = pressedKeys; auto bs = pressedButtons;
    for (int b : bs) button(b, false);
    for (uint16_t h : ks) key(h, false);
  }
};

Engine* g_engine = nullptr;

LRESULT CALLBACK keyboardHook(int code, WPARAM wParam, LPARAM lParam) {
  if (code != HC_ACTION || !g_engine) return CallNextHookEx(nullptr, code, wParam, lParam);
  KBDLLHOOKSTRUCT* kbd = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
  if (kbd->flags & LLKHF_INJECTED) return CallNextHookEx(nullptr, code, wParam, lParam);
  uint16_t h = hidFromWinVk(int(kbd->vkCode));
  if (h == hid::kNone) return CallNextHookEx(nullptr, code, wParam, lParam);
  bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
  bool consumed = g_engine->localKey(h, down);
  return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK mouseHook(int code, WPARAM wParam, LPARAM lParam) {
  if (code != HC_ACTION || !g_engine) return CallNextHookEx(nullptr, code, wParam, lParam);
  MSLLHOOKSTRUCT* m = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
  if (m->flags & LLMHF_INJECTED) return CallNextHookEx(nullptr, code, wParam, lParam);
  bool consumed = false;
  switch (wParam) {
    case WM_MOUSEMOVE:
      consumed = g_engine->localMouseMove(int(m->pt.x), int(m->pt.y));
      break;
    case WM_LBUTTONDOWN: consumed = g_engine->localMouseButton(1, true); break;
    case WM_LBUTTONUP: consumed = g_engine->localMouseButton(1, false); break;
    case WM_RBUTTONDOWN: consumed = g_engine->localMouseButton(2, true); break;
    case WM_RBUTTONUP: consumed = g_engine->localMouseButton(2, false); break;
    case WM_MBUTTONDOWN: consumed = g_engine->localMouseButton(3, true); break;
    case WM_MBUTTONUP: consumed = g_engine->localMouseButton(3, false); break;
    case WM_MOUSEWHEEL: {
      int delta = GET_WHEEL_DELTA_WPARAM(wParam) / int(WHEEL_DELTA);
      consumed = g_engine->localMouseWheel(0, delta);
      break;
    }
    case WM_MOUSEHWHEEL: {
      int delta = GET_WHEEL_DELTA_WPARAM(wParam) / int(WHEEL_DELTA);
      consumed = g_engine->localMouseWheel(delta, 0);
      break;
    }
    default: break;
  }
  return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
}

struct WinCapture : IInputCapture {
  Engine* enginePtr = nullptr;
  std::thread thread;
  DWORD threadId = 0;
  std::promise<bool> startedPromise;
  HHOOK hKeyboard = nullptr, hMouse = nullptr;

  bool start() override {
    g_engine = enginePtr;
    thread = std::thread([this]() {
      threadId = GetCurrentThreadId();
      hKeyboard = SetWindowsHookEx(WH_KEYBOARD_LL, keyboardHook, GetModuleHandle(nullptr), 0);
      hMouse = SetWindowsHookEx(WH_MOUSE_LL, mouseHook, GetModuleHandle(nullptr), 0);
      bool ok = (hKeyboard != nullptr && hMouse != nullptr);
      if (!ok) OSYN_LOGE("SetWindowsHookEx failed (error " + std::to_string(GetLastError()) + ")");
      startedPromise.set_value(ok);
      if (!ok) return;
      MSG msg{};
      while (GetMessage(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
      }
      if (hKeyboard) UnhookWindowsHookEx(hKeyboard);
      if (hMouse) UnhookWindowsHookEx(hMouse);
      hKeyboard = hMouse = nullptr;
    });
    auto fut = startedPromise.get_future();
    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) return false;
    return fut.get();
  }
  void stop() override {
    if (threadId) PostThreadMessage(threadId, WM_QUIT, 0, 0);
    if (thread.joinable()) thread.join();
    g_engine = nullptr;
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
