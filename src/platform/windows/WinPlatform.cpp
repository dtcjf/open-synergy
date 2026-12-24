// Windows platform layer: WH_KEYBOARD_LL / WH_MOUSE_LL capture, SendInput injection,
// multi-monitor virtual desktop support, crash-safe remote cursor hiding, Mouse 4/5,
// smooth wheel, Unicode fallback, wake-on-enter, visual switch cue, Win7 SP1 x86 compatible.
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
#include <string>
#include <thread>
#include <vector>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace osyn {
namespace {

constexpr ULONG_PTR kOsynInjectedTag = 0x4F53594E;  // 'OSYN'

std::wstring desktopName(HDESK h) {
  if (!h) return L"";
  wchar_t buf[128] = {};
  DWORD needed = 0;
  if (!GetUserObjectInformationW(h, UOI_NAME, buf, sizeof(buf), &needed)) return L"";
  return std::wstring(buf);
}

std::string narrowAscii(const std::wstring& w) {
  std::string s;
  s.reserve(w.size());
  for (wchar_t c : w) s.push_back((c >= 32 && c < 127) ? char(c) : '?');
  return s;
}

HMODULE loadSystemDll(const wchar_t* name) {
  HMODULE mod = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (mod) return mod;
  wchar_t sysDir[MAX_PATH] = {};
  UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
  if (n > 0 && n < MAX_PATH - 32) {
    std::wstring full = std::wstring(sysDir, n) + L"\\" + name;
    mod = LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  }
  return mod;
}

void enableBestDpiAwareness() {
  static std::once_flag once;
  std::call_once(once, [] {
    // 1. Windows 10 1703+: Per-Monitor V2 DPI Awareness (-4)
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
      using FnSetDpiCtx = BOOL(WINAPI*)(HANDLE);
      auto fn = reinterpret_cast<FnSetDpiCtx>(
          reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
      if (fn && fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) return;
    }
    // 2. Windows 8.1+: Per-Monitor DPI Awareness (2)
    if (HMODULE shcore = loadSystemDll(L"shcore.dll")) {
      using FnSetDpi = HRESULT(WINAPI*)(int);
      auto fn = reinterpret_cast<FnSetDpi>(
          reinterpret_cast<void*>(GetProcAddress(shcore, "SetProcessDpiAwareness")));
      if (fn) {
        HRESULT hr = fn(2);
        if (SUCCEEDED(hr) || hr == E_ACCESSDENIED) return;
      }
    }
    // 3. Windows Vista / 7 SP1 fallback
    SetProcessDPIAware();
  });
}

struct ThreadDeskState {
  HDESK origDesk = nullptr;
  HDESK desk = nullptr;
  std::wstring name;
  std::wstring lastErrKey;
  DWORD lastErrCode = 0;
  int64_t lastCheckMs = 0;
  ~ThreadDeskState() {
    if (desk) {
      if (origDesk) SetThreadDesktop(origDesk);
      CloseDesktop(desk);
      desk = nullptr;
    }
  }
};

HDESK openActiveInputDesktopWithRecovery(DWORD& outErr) {
  outErr = 0;
  constexpr DWORD kDesiredAccess =
      DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS |
      DESKTOP_CREATEMENU | DESKTOP_CREATEWINDOW |
      DESKTOP_ENUMERATE | DESKTOP_HOOKCONTROL |
      DESKTOP_SWITCHDESKTOP;
  HDESK input = OpenInputDesktop(0, FALSE, kDesiredAccess);
  if (!input) input = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
  if (input) return input;
  outErr = GetLastError();
  if (outErr == ERROR_INVALID_HANDLE || outErr == ERROR_FILE_NOT_FOUND) {
    HWINSTA ws = OpenWindowStationW(L"WinSta0", FALSE, MAXIMUM_ALLOWED);
    if (ws) {
      if (SetProcessWindowStation(ws)) {
        input = OpenInputDesktop(0, FALSE, kDesiredAccess);
        if (!input) input = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
        if (input) {
          outErr = 0;
          return input;
        }
        outErr = GetLastError();
      } else {
        CloseWindowStation(ws);
      }
    }
  }
  return nullptr;
}

bool syncThreadToInputDesktop(bool force) {
  thread_local ThreadDeskState st;
  int64_t now = nowMs();
  if (!force && now - st.lastCheckMs < 30) return false;
  st.lastCheckMs = now;

  DWORD openErr = 0;
  HDESK input = openActiveInputDesktopWithRecovery(openErr);
  if (!input) {
    if (st.lastErrKey != L"<OpenInputDesktop>" || st.lastErrCode != openErr) {
      st.lastErrKey = L"<OpenInputDesktop>";
      st.lastErrCode = openErr;
      if (openErr == ERROR_ACCESS_DENIED) {
        OSYN_LOGW("cannot open active desktop (lock screen/UAC requires the OpenSynergy background service)");
      } else {
        OSYN_LOGW("OpenInputDesktop failed (error " + std::to_string(openErr) + ")");
      }
    }
    return false;
  }

  std::wstring target = desktopName(input);
  HDESK cur = GetThreadDesktop(GetCurrentThreadId());
  if (!st.origDesk) st.origDesk = cur;
  std::wstring current = desktopName(cur);
  if (!target.empty() && _wcsicmp(target.c_str(), current.c_str()) == 0) {
    CloseDesktop(input);
    st.name = target;
    st.lastErrKey.clear();
    st.lastErrCode = 0;
    return false;
  }

  if (!SetThreadDesktop(input)) {
    DWORD err = GetLastError();
    CloseDesktop(input);
    if (st.lastErrKey != target || st.lastErrCode != err) {
      st.lastErrKey = target;
      st.lastErrCode = err;
      if (err == ERROR_ACCESS_DENIED) {
        OSYN_LOGW("cannot attach to desktop '" + narrowAscii(target) +
                  "' (enable the OpenSynergy lock-screen service to control lock screen/UAC)");
      } else {
        OSYN_LOGW("SetThreadDesktop('" + narrowAscii(target) + "') failed (error " +
                  std::to_string(err) + ")");
      }
    }
    return false;
  }
  if (st.desk) CloseDesktop(st.desk);
  st.desk = input;
  st.name = target;
  st.lastErrKey.clear();
  st.lastErrCode = 0;
  OSYN_LOGI("attached input thread to desktop: " + narrowAscii(target));
  return true;
}

std::wstring queryActiveInputDesktopName() {
  HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!input) return L"";
  std::wstring name = desktopName(input);
  CloseDesktop(input);
  return name;
}

MonitorRect queryWinVirtualBounds() {
  int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
  int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
  int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (vw <= 0 || vh <= 0) {
    vx = 0; vy = 0;
    vw = std::max(1, GetSystemMetrics(SM_CXSCREEN));
    vh = std::max(1, GetSystemMetrics(SM_CYSCREEN));
  }
  return MonitorRect{vx, vy, vw, vh, true};
}

BOOL CALLBACK enumMonProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
  auto* vec = reinterpret_cast<std::vector<MonitorRect>*>(lParam);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(hMon, &mi)) {
    vec->push_back(MonitorRect{
        int(mi.rcMonitor.left), int(mi.rcMonitor.top),
        std::max(1, int(mi.rcMonitor.right - mi.rcMonitor.left)),
        std::max(1, int(mi.rcMonitor.bottom - mi.rcMonitor.top)),
        (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
  }
  return TRUE;
}

// Lightweight UI helper thread for:
//  1) Crash-safe invisible cursor shield window while Windows Server controls a remote client.
//  2) Brief pulsing green ring overlay (visual switch cue) when focus enters a Windows Client.
// Pre-started in WinInjector constructor so WH_MOUSE_LL never blocks on thread creation,
// and dynamically re-attaches windows when the active input desktop switches (Default <-> Winlogon).
class WinOverlayHelper {
 public:
  WinOverlayHelper() = default;
  ~WinOverlayHelper() { stop(); }

  void ensureStarted() {
    std::lock_guard<std::mutex> lk(mu_);
    if (thread_.joinable() || stopRequested_.load(std::memory_order_acquire)) return;
    auto ready = std::make_shared<std::promise<void>>();
    auto fut = ready->get_future();
    thread_ = std::thread([this, ready]() {
      MSG msg{};
      PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
      tid_.store(GetCurrentThreadId(), std::memory_order_release);
      if (stopRequested_.load(std::memory_order_acquire)) {
        ready->set_value();
        tid_.store(0, std::memory_order_release);
        return;
      }

      HINSTANCE inst = GetModuleHandleW(nullptr);
      WNDCLASSW sc{};
      sc.lpfnWndProc = shieldProc;
      sc.hInstance = inst;
      sc.lpszClassName = L"OpenSynergyCursorShield";
      RegisterClassW(&sc);

      WNDCLASSW cc{};
      cc.lpfnWndProc = cueProc;
      cc.hInstance = inst;
      cc.lpszClassName = L"OpenSynergySwitchCue";
      RegisterClassW(&cc);

      HWND shield = nullptr;
      HWND cue = nullptr;
      auto createOverlays = [&]() {
        shield = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
            L"OpenSynergyCursorShield", L"", WS_POPUP,
            0, 0, 7, 7, nullptr, nullptr, inst, nullptr);
        if (shield) SetLayeredWindowAttributes(shield, 0, 1, LWA_ALPHA);

        cue = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
            L"OpenSynergySwitchCue", L"", WS_POPUP,
            0, 0, 56, 56, nullptr, nullptr, inst, nullptr);
        if (cue) SetLayeredWindowAttributes(cue, RGB(255, 0, 255), 230, LWA_COLORKEY | LWA_ALPHA);
      };
      auto destroyOverlays = [&]() {
        if (shield) { DestroyWindow(shield); shield = nullptr; }
        if (cue) { DestroyWindow(cue); cue = nullptr; }
      };

      HDESK origDesk = GetThreadDesktop(GetCurrentThreadId());
      HDESK ownedDesk = nullptr;
      std::wstring currentDesk = desktopName(origDesk);
      int64_t retryAfterMs = 0;
      int64_t lastDeskCheck = nowMs();

      createOverlays();
      ready->set_value();

      bool shieldVisible = false;
      int lastShieldX = 0, lastShieldY = 0;
      bool quit = false;
      while (!quit && !stopRequested_.load(std::memory_order_acquire)) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 250, QS_ALLINPUT);
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT) { quit = true; break; }
          if (msg.message == kMsgShieldShow) {
            lastShieldX = int(msg.wParam);
            lastShieldY = int(msg.lParam);
            shieldVisible = true;
            if (shield) {
              SetWindowPos(shield, HWND_TOPMOST, lastShieldX - 3, lastShieldY - 3, 7, 7,
                           SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
          } else if (msg.message == kMsgShieldHide) {
            shieldVisible = false;
            if (shield) ShowWindow(shield, SW_HIDE);
          } else if (msg.message == kMsgCueFlash && cue) {
            int gx = int(msg.wParam);
            int gy = int(msg.lParam);
            SetWindowPos(cue, HWND_TOPMOST, gx - 28, gy - 28, 56, 56, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(cue, nullptr, TRUE);
            SetTimer(cue, kTimerCue, 320, nullptr);
          } else {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
          }
        }
        if (quit || stopRequested_.load(std::memory_order_acquire)) break;

        int64_t now = nowMs();
        if (now - lastDeskCheck >= 250 && now >= retryAfterMs) {
          lastDeskCheck = now;
          std::wstring activeDesk = queryActiveInputDesktopName();
          if (!activeDesk.empty() && _wcsicmp(activeDesk.c_str(), currentDesk.c_str()) != 0) {
            HDESK nextDesk = OpenInputDesktop(0, FALSE,
                                              DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS |
                                                  DESKTOP_CREATEWINDOW | DESKTOP_ENUMERATE);
            if (!nextDesk) nextDesk = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
            if (nextDesk) {
              destroyOverlays();
              if (SetThreadDesktop(nextDesk)) {
                if (ownedDesk) CloseDesktop(ownedDesk);
                ownedDesk = nextDesk;
                currentDesk = activeDesk;
                retryAfterMs = 0;
              } else {
                retryAfterMs = now + 500;
                CloseDesktop(nextDesk);
              }
              createOverlays();
              if (shieldVisible && shield) {
                SetWindowPos(shield, HWND_TOPMOST, lastShieldX - 3, lastShieldY - 3, 7, 7,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW);
              }
            } else {
              retryAfterMs = now + 500;
            }
          }
        }
      }
      destroyOverlays();
      if (ownedDesk) {
        if (origDesk) SetThreadDesktop(origDesk);
        CloseDesktop(ownedDesk);
        ownedDesk = nullptr;
      }
      tid_.store(0, std::memory_order_release);
    });
    fut.wait_for(std::chrono::seconds(2));
  }

  void showCursorShield(int gx, int gy) {
    DWORD t = tid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgShieldShow, WPARAM(gx), LPARAM(gy));
  }
  void hideCursorShield() {
    DWORD t = tid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgShieldHide, 0, 0);
  }
  void flashSwitchCue(int gx, int gy) {
    DWORD t = tid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgCueFlash, WPARAM(gx), LPARAM(gy));
  }

  void stop() {
    std::thread toJoin;
    {
      std::lock_guard<std::mutex> lk(mu_);
      stopRequested_.store(true, std::memory_order_release);
      DWORD t = tid_.load(std::memory_order_acquire);
      if (t) PostThreadMessageW(t, WM_QUIT, 0, 0);
      toJoin = std::move(thread_);
    }
    if (toJoin.joinable()) toJoin.join();
  }

 private:
  static constexpr UINT kMsgShieldShow = WM_APP + 1;
  static constexpr UINT kMsgShieldHide = WM_APP + 2;
  static constexpr UINT kMsgCueFlash   = WM_APP + 3;
  static constexpr UINT_PTR kTimerCue  = 10;

  static LRESULT CALLBACK shieldProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SETCURSOR) {
      SetCursor(nullptr);
      return TRUE;
    }
    if (msg == WM_NCHITTEST) return HTCLIENT;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  static LRESULT CALLBACK cueProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_PAINT) {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      HBRUSH keyBr = CreateSolidBrush(RGB(255, 0, 255));
      FillRect(dc, &rc, keyBr);
      DeleteObject(keyBr);
      HPEN pen = CreatePen(PS_SOLID, 4, RGB(72, 245, 122));
      HBRUSH hollow = static_cast<HBRUSH>(GetStockObject(HOLLOW_BRUSH));
      HPEN oldP = static_cast<HPEN>(SelectObject(dc, pen));
      HBRUSH oldB = static_cast<HBRUSH>(SelectObject(dc, hollow));
      Ellipse(dc, 4, 4, rc.right - 4, rc.bottom - 4);
      SelectObject(dc, oldB);
      SelectObject(dc, oldP);
      DeleteObject(pen);
      EndPaint(hwnd, &ps);
      return 0;
    }
    if (msg == WM_TIMER && wParam == kTimerCue) {
      KillTimer(hwnd, kTimerCue);
      ShowWindow(hwnd, SW_HIDE);
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  std::mutex mu_;
  std::atomic<bool> stopRequested_{false};
  std::atomic<DWORD> tid_{0};
  std::thread thread_;
};

struct WinScreenInfo : IScreenInfo {
  WinScreenInfo() { enableBestDpiAwareness(); }
  int width() const override { return queryWinVirtualBounds().w; }
  int height() const override { return queryWinVirtualBounds().h; }
  MonitorRect virtualBounds() const override { return queryWinVirtualBounds(); }
  std::vector<MonitorRect> monitors() const override {
    std::vector<MonitorRect> mons;
    EnumDisplayMonitors(nullptr, nullptr, enumMonProc, reinterpret_cast<LPARAM>(&mons));
    if (mons.empty()) mons.push_back(virtualBounds());
    return mons;
  }
  bool cursorPos(int& x, int& y) const override {
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    MonitorRect vb = virtualBounds();
    x = int(pt.x) - vb.x;
    y = int(pt.y) - vb.y;
    return true;
  }
};

struct WinInjector : IInputInjector {
  std::mutex mu;
  std::set<uint16_t> pressedKeys;
  std::set<int> pressedButtons;
  WinOverlayHelper overlay;

  WinInjector() {
    // Pre-start overlay helper off the WH_MOUSE_LL hook callback path.
    overlay.ensureStarted();
  }
  ~WinInjector() override { overlay.stop(); }

  static void send(const INPUT& in, bool forceSync = false) {
    syncThreadToInputDesktop(forceSync);
    INPUT tagged = in;
    if (tagged.type == INPUT_MOUSE) tagged.mi.dwExtraInfo = kOsynInjectedTag;
    else if (tagged.type == INPUT_KEYBOARD) tagged.ki.dwExtraInfo = kOsynInjectedTag;
    if (SendInput(1, &tagged, sizeof(INPUT)) == 0) {
      if (syncThreadToInputDesktop(true)) {
        SendInput(1, &tagged, sizeof(INPUT));
      }
    }
  }

  void syncActiveDesktop() override {
    syncThreadToInputDesktop(true);
  }

  void moveTo(int x, int y) override {
    syncThreadToInputDesktop(false);
    MonitorRect vb = queryWinVirtualBounds();
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (vb.w > 1) {
      int64_t dx = (int64_t(x) * 65535 + (vb.w - 1) / 2) / (vb.w - 1);
      in.mi.dx = LONG(std::min<int64_t>(65535, std::max<int64_t>(0, dx)));
    }
    if (vb.h > 1) {
      int64_t dy = (int64_t(y) * 65535 + (vb.h - 1) / 2) / (vb.h - 1);
      in.mi.dy = LONG(std::min<int64_t>(65535, std::max<int64_t>(0, dy)));
    }
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    send(in, false);
  }

  void beginRemoteCapture(int parkX, int parkY) override {
    syncThreadToInputDesktop(true);
    MonitorRect vb = queryWinVirtualBounds();
    int gx = vb.x + parkX;
    int gy = vb.y + parkY;
    SetCursorPos(gx, gy);
    overlay.showCursorShield(gx, gy);
  }
  void endRemoteCapture(int returnX, int returnY) override {
    syncThreadToInputDesktop(true);
    overlay.hideCursorShield();
    MonitorRect vb = queryWinVirtualBounds();
    SetCursorPos(vb.x + returnX, vb.y + returnY);
  }
  void warpLocal(int x, int y) override {
    syncThreadToInputDesktop(false);
    MonitorRect vb = queryWinVirtualBounds();
    SetCursorPos(vb.x + x, vb.y + y);
  }

  void wakeDisplay() override {
    syncThreadToInputDesktop(true);
    SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    // Tiny non-zero relative nudge reliably wakes sleeping monitors & unhides the lock-screen cursor.
    INPUT nudge[2]{};
    nudge[0].type = INPUT_MOUSE;
    nudge[0].mi.dx = 1;
    nudge[0].mi.dy = 0;
    nudge[0].mi.dwFlags = MOUSEEVENTF_MOVE;
    nudge[0].mi.dwExtraInfo = kOsynInjectedTag;
    nudge[1].type = INPUT_MOUSE;
    nudge[1].mi.dx = -1;
    nudge[1].mi.dy = 0;
    nudge[1].mi.dwFlags = MOUSEEVENTF_MOVE;
    nudge[1].mi.dwExtraInfo = kOsynInjectedTag;
    if (SendInput(2, nudge, sizeof(INPUT)) == 0 && syncThreadToInputDesktop(true)) {
      SendInput(2, nudge, sizeof(INPUT));
    }
  }

  void showSwitchCue(int x, int y) override {
    MonitorRect vb = queryWinVirtualBounds();
    overlay.flashSwitchCue(vb.x + x, vb.y + y);
  }

  void buttonLocked(int which, bool down) {
    if (down) pressedButtons.insert(which);
    else pressedButtons.erase(which);
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (which) {
      case 2: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
      case 3: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
      case 4:
        in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON1;
        break;
      case 5:
        in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON2;
        break;
      default: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    }
    send(in, true);
  }

  void button(int which, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    buttonLocked(which, down);
  }

  void wheel(int dx, int dy) override {
    wheelSmooth(dx * WHEEL_DELTA, dy * WHEEL_DELTA);
  }

  void wheelSmooth(int dx120, int dy120) override {
    if (dy120 != 0) {
      INPUT in{};
      in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_WHEEL;
      in.mi.mouseData = DWORD(dy120);
      send(in);
    }
    if (dx120 != 0) {
      INPUT in{};
      in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
      in.mi.mouseData = DWORD(dx120);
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
      in.ki.wVk = 0;
      in.ki.wScan = WORD(scan);
      in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
    } else {
      in.ki.wVk = WORD(vk);
      in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    }
    send(in, true);
  }

  void key(uint16_t hidUsage, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    keyLocked(hidUsage, down);
  }

  void keyUnicode(uint32_t codepoint, bool down) override {
    std::lock_guard<std::mutex> lk(mu);
    auto sendUnit = [&](WORD u) {
      INPUT in{};
      in.type = INPUT_KEYBOARD;
      in.ki.wScan = u;
      in.ki.dwFlags = KEYEVENTF_UNICODE | (down ? 0 : KEYEVENTF_KEYUP);
      send(in, true);
    };
    if (codepoint <= 0xFFFF) {
      sendUnit(WORD(codepoint));
    } else if (codepoint <= 0x10FFFF) {
      uint32_t cp = codepoint - 0x10000;
      sendUnit(WORD(0xD800 + (cp >> 10)));
      sendUnit(WORD(0xDC00 + (cp & 0x3FF)));
    }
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
  std::atomic<bool> stopRequested{false};
  HHOOK hKeyboard = nullptr, hMouse = nullptr;
  bool wasRemote = false;
  int64_t enterRemoteMs = 0;

  ~WinCapture() override { stop(); }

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
    Engine* engine = cap->enginePtr;
    // Only ignore our OWN synthetic keys (or third-party injected keys while on host),
    // so AutoHotkey / PowerToys / macro keyboard tools work while controlling remote clients.
    if ((kbd->flags & LLKHF_INJECTED) &&
        (kbd->dwExtraInfo == kOsynInjectedTag || !engine->isRemoteActive())) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    uint16_t h = hidFromWinVk(int(kbd->vkCode));
    if (kbd->vkCode == VK_RETURN && (kbd->flags & LLKHF_EXTENDED)) h = hid::kKpEnter;
    if (h == hid::kNone) return CallNextHookEx(nullptr, code, wParam, lParam);
    bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool consumed = engine->localKey(h, down);
    return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
  }

  static LRESULT CALLBACK mouseHook(int code, WPARAM wParam, LPARAM lParam) {
    WinCapture* cap = g_capture.load(std::memory_order_acquire);
    if (code != HC_ACTION || !cap || !cap->enginePtr) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    MSLLHOOKSTRUCT* m = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
    Engine* engine = cap->enginePtr;
    if ((m->flags & LLMHF_INJECTED) &&
        (m->dwExtraInfo == kOsynInjectedTag || !engine->isRemoteActive())) {
      return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    bool consumed = false;
    switch (wParam) {
      case WM_MOUSEMOVE: {
        MonitorRect vb = queryWinVirtualBounds();
        bool nowRemote = engine->isRemoteActive();
        if (nowRemote && !cap->wasRemote) {
          // Arm enterRemoteMs on ANY transition into remote (edge, hotkey, or GUI).
          cap->enterRemoteMs = nowMs();
        }
        cap->wasRemote = nowRemote;

        if (nowRemote) {
          POINT cur{};
          if (GetCursorPos(&cur)) {
            int dx = int(m->pt.x - cur.x);
            int dy = int(m->pt.y - cur.y);
            if (nowMs() - cap->enterRemoteMs < 40 &&
                (std::abs(dx) > vb.w / 3 || std::abs(dy) > vb.h / 3)) {
              return 1;
            }
            consumed = (dx == 0 && dy == 0) ? true : engine->localMouseDelta(dx, dy);
            if (consumed && engine->isRemoteActive()) {
              auto [px, py] = engine->parkPoint();
              int gpx = vb.x + px;
              int gpy = vb.y + py;
              if (int(cur.x) != gpx || int(cur.y) != gpy) SetCursorPos(gpx, gpy);
            } else if (!engine->isRemoteActive()) {
              cap->wasRemote = false;
            }
          } else {
            consumed = engine->localMouseMove(int(m->pt.x) - vb.x, int(m->pt.y) - vb.y);
            cap->wasRemote = engine->isRemoteActive();
          }
        } else {
          consumed = engine->localMouseMove(int(m->pt.x) - vb.x, int(m->pt.y) - vb.y);
          if (consumed && engine->isRemoteActive()) {
            cap->wasRemote = true;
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
      case WM_XBUTTONDOWN: {
        WORD xb = HIWORD(m->mouseData);
        if (xb == XBUTTON1) consumed = engine->localMouseButton(4, true);
        else if (xb == XBUTTON2) consumed = engine->localMouseButton(5, true);
        break;
      }
      case WM_XBUTTONUP: {
        WORD xb = HIWORD(m->mouseData);
        if (xb == XBUTTON1) consumed = engine->localMouseButton(4, false);
        else if (xb == XBUTTON2) consumed = engine->localMouseButton(5, false);
        break;
      }
      case WM_MOUSEWHEEL: {
        short raw = static_cast<short>(HIWORD(m->mouseData));
        if (raw != 0) {
          if ((int(raw) % int(WHEEL_DELTA)) != 0) consumed = engine->localMouseWheelSmooth(0, int(raw));
          else consumed = engine->localMouseWheel(0, int(raw) / int(WHEEL_DELTA));
        }
        break;
      }
      case WM_MOUSEHWHEEL: {
        short raw = static_cast<short>(HIWORD(m->mouseData));
        if (raw != 0) {
          if ((int(raw) % int(WHEEL_DELTA)) != 0) consumed = engine->localMouseWheelSmooth(int(raw), 0);
          else consumed = engine->localMouseWheel(int(raw) / int(WHEEL_DELTA), 0);
        }
        break;
      }
      default: break;
    }
    return consumed ? 1 : CallNextHookEx(nullptr, code, wParam, lParam);
  }

  bool start() override {
    stopRequested.store(false, std::memory_order_release);
    wasRemote = false;
    g_capture.store(this, std::memory_order_release);
    auto startedPromise = std::make_shared<std::promise<bool>>();
    auto fut = startedPromise->get_future();

    thread = std::thread([this, startedPromise]() {
      MSG msg{};
      PeekMessageA(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
      threadId.store(GetCurrentThreadId(), std::memory_order_release);

      if (stopRequested.load(std::memory_order_acquire)) {
        threadId.store(0, std::memory_order_release);
        startedPromise->set_value(false);
        return;
      }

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
      HDESK origDesk = GetThreadDesktop(GetCurrentThreadId());
      HDESK ownedDesk = nullptr;
      std::wstring currentDesk = desktopName(origDesk);
      std::wstring lastWarnDesk;
      int64_t retryAfterMs = 0;
      int64_t lastDeskCheck = nowMs();
      startedPromise->set_value(true);

      bool quit = false;
      while (!quit && !stopRequested.load(std::memory_order_acquire)) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 150, QS_ALLINPUT);
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT) { quit = true; break; }
          TranslateMessage(&msg);
          DispatchMessageA(&msg);
        }
        if (quit || stopRequested.load(std::memory_order_acquire)) break;

        int64_t now = nowMs();
        if (now - lastDeskCheck >= 150 && now >= retryAfterMs) {
          lastDeskCheck = now;
          std::wstring activeDesk = queryActiveInputDesktopName();
          if (!activeDesk.empty() && _wcsicmp(activeDesk.c_str(), currentDesk.c_str()) != 0) {
            DWORD openErr = 0;
            HDESK nextDesk = openActiveInputDesktopWithRecovery(openErr);
            if (nextDesk) {
              if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
              if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
              if (SetThreadDesktop(nextDesk)) {
                if (ownedDesk) CloseDesktop(ownedDesk);
                ownedDesk = nextDesk;
                currentDesk = activeDesk;
                lastWarnDesk.clear();
                retryAfterMs = 0;
                if (enginePtr) enginePtr->resetHostHeldKeys();
                OSYN_LOGI("capture hook attached to desktop: " + narrowAscii(activeDesk));
              } else {
                DWORD err = GetLastError();
                if (lastWarnDesk != activeDesk) {
                  lastWarnDesk = activeDesk;
                  OSYN_LOGW("capture SetThreadDesktop('" + narrowAscii(activeDesk) +
                            "') failed (error " + std::to_string(err) + ")");
                }
                retryAfterMs = now + 500;
                CloseDesktop(nextDesk);
              }
              hKeyboard = SetWindowsHookExA(WH_KEYBOARD_LL, keyboardHook, GetModuleHandleA(nullptr), 0);
              hMouse = SetWindowsHookExA(WH_MOUSE_LL, mouseHook, GetModuleHandleA(nullptr), 0);
            } else {
              if (lastWarnDesk != activeDesk) {
                lastWarnDesk = activeDesk;
                OSYN_LOGW("capture OpenInputDesktop('" + narrowAscii(activeDesk) +
                          "') failed (error " + std::to_string(openErr) + ")");
              }
              retryAfterMs = now + 500;
            }
          } else if (!hKeyboard || !hMouse) {
            // Retry hook installation if a previous desktop transition transiently failed.
            if (!hKeyboard) hKeyboard = SetWindowsHookExA(WH_KEYBOARD_LL, keyboardHook, GetModuleHandleA(nullptr), 0);
            if (!hMouse) hMouse = SetWindowsHookExA(WH_MOUSE_LL, mouseHook, GetModuleHandleA(nullptr), 0);
          }
        }
      }
      if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
      if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
      if (ownedDesk) {
        if (origDesk) SetThreadDesktop(origDesk);
        CloseDesktop(ownedDesk);
        ownedDesk = nullptr;
      }
      threadId.store(0, std::memory_order_release);
    });

    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      OSYN_LOGE("Windows hook thread did not start in time");
      stop();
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
    stopRequested.store(true, std::memory_order_release);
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
