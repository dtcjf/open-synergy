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
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace osyn {
namespace {

constexpr ULONG_PTR kOsynInjectedTag = 0x4F53594E;  // 'OSYN'
std::atomic<DWORD> g_activeCaptureHookTid{0};

std::wstring desktopName(HDESK h) {
  if (!h) return L"";
  wchar_t buf[128] = {};
  DWORD needed = 0;
  if (!GetUserObjectInformationW(h, UOI_NAME, buf, sizeof(buf), &needed)) return L"";
  return std::wstring(buf);
}

std::wstring winstaName(HWINSTA h) {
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

std::string processSecurityContextSummary() {
  static const std::string staticPart = []() {
    DWORD pid = GetCurrentProcessId();
    DWORD sess = 0xFFFFFFFFu;
    ProcessIdToSessionId(pid, &sess);
    int isSys = 0;
    int uiAccess = -1;
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
      BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)] = {};
      DWORD len = 0;
      if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &len)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf);
        if (IsWellKnownSid(tu->User.Sid, WinLocalSystemSid)) isSys = 1;
      }
      DWORD uia = 0;
      if (GetTokenInformation(tok, TokenUIAccess, &uia, sizeof(uia), &len)) {
        uiAccess = uia ? 1 : 0;
      }
      CloseHandle(tok);
    }
    char out[128];
    std::snprintf(out, sizeof(out), "pid=%lu sess=%lu sys=%d uiAccess=%d",
                  static_cast<unsigned long>(pid), static_cast<unsigned long>(sess),
                  isSys, uiAccess);
    return std::string(out);
  }();
  std::string ws = narrowAscii(winstaName(GetProcessWindowStation()));
  return staticPart + " winsta=" + (ws.empty() ? "?" : ws);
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

// Per-thread desktop attachment state stored via Win32 Fiber-Local Storage (FlsAlloc)
// instead of C++ `thread_local` with a non-trivial destructor.
// CRITICAL for 32-bit MinGW-w64 (i686 / Windows 7): GCC's __cxa_thread_atexit invokes
// registered destructors via __cdecl while C++ class destructors use __thiscall (%ecx),
// causing an instant 0xC0000005 crash whenever a worker thread exits. FLS callbacks use
// the Win32 WINAPI (__stdcall) ABI directly and avoid __cxa_thread_atexit altogether.
struct ThreadDeskState {
  HDESK origDesk = nullptr;
  HDESK desk = nullptr;
  std::wstring name;
  std::wstring lastErrKey;
  DWORD lastErrCode = 0;
  int64_t lastCheckMs = 0;
  int64_t lastSendErrLogMs = 0;
  DWORD lastSendErrCode = 0;
  std::wstring lastSendErrDesk;
  std::wstring verifiedDesk;
};

VOID WINAPI flsDeskStateCleanup(PVOID ptr) {
  auto* st = static_cast<ThreadDeskState*>(ptr);
  if (!st) return;
  if (st->desk) {
    if (st->origDesk) SetThreadDesktop(st->origDesk);
    CloseDesktop(st->desk);
    st->desk = nullptr;
  }
  delete st;
}

ThreadDeskState& getThreadDeskState() {
  static DWORD flsIndex = FLS_OUT_OF_INDEXES;
  static std::once_flag flsOnce;
  std::call_once(flsOnce, []() { flsIndex = FlsAlloc(flsDeskStateCleanup); });
  if (flsIndex != FLS_OUT_OF_INDEXES) {
    auto* st = static_cast<ThreadDeskState*>(FlsGetValue(flsIndex));
    if (!st) {
      st = new ThreadDeskState();
      FlsSetValue(flsIndex, st);
    }
    return *st;
  }
  static std::mutex fallbackMu;
  static std::unordered_map<DWORD, std::unique_ptr<ThreadDeskState>> fallbackMap;
  std::lock_guard<std::mutex> lk(fallbackMu);
  auto& ptr = fallbackMap[GetCurrentThreadId()];
  if (!ptr) ptr = std::make_unique<ThreadDeskState>();
  return *ptr;
}

HDESK tryOpenInputDesktopMasks(DWORD& outErr) {
  // Include DESKTOP_JOURNALPLAYBACK / DESKTOP_JOURNALRECORD (via GENERIC_ALL and explicit
  // mask) — required alongside DESKTOP_WRITEOBJECTS for reliable Win7 Winlogon SendInput.
  constexpr DWORD kFullMask =
      DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS |
      DESKTOP_CREATEMENU | DESKTOP_CREATEWINDOW |
      DESKTOP_ENUMERATE | DESKTOP_HOOKCONTROL |
      DESKTOP_SWITCHDESKTOP | DESKTOP_JOURNALPLAYBACK |
      DESKTOP_JOURNALRECORD;
  constexpr DWORD kMinMask =
      DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_SWITCHDESKTOP;
  const DWORD masks[] = {GENERIC_ALL, kFullMask, MAXIMUM_ALLOWED, kMinMask};
  outErr = 0;
  for (DWORD m : masks) {
    HDESK h = OpenInputDesktop(0, FALSE, m);
    if (h) return h;
    outErr = GetLastError();
  }
  return nullptr;
}

HDESK openActiveInputDesktopWithRecovery(DWORD& outErr) {
  HDESK input = tryOpenInputDesktopMasks(outErr);
  if (input) return input;

  // Recover interactive window station WinSta0 on ANY initial failure (not only
  // ERROR_INVALID_HANDLE), e.g. after session/desktop transitions or Win7 lock screens.
  HWINSTA ws = OpenWindowStationW(L"WinSta0", FALSE, MAXIMUM_ALLOWED);
  if (!ws) ws = OpenWindowStationW(L"WinSta0", FALSE, GENERIC_ALL);
  if (ws) {
    HWINSTA prevWs = GetProcessWindowStation();
    if (SetProcessWindowStation(ws)) {
      if (prevWs && prevWs != ws) CloseWindowStation(prevWs);
      input = tryOpenInputDesktopMasks(outErr);
      if (input) {
        outErr = 0;
        return input;
      }
    } else {
      CloseWindowStation(ws);
    }
  }
  return nullptr;
}

bool isSecureDesktopName(const std::wstring& name) {
  return !name.empty() && _wcsicmp(name.c_str(), L"Default") != 0;
}

bool syncThreadToInputDesktop(bool force, bool forceReattach = false) {
  // Never call SetThreadDesktop on a thread that currently owns WH_KEYBOARD_LL/WH_MOUSE_LL hooks.
  if (g_activeCaptureHookTid.load(std::memory_order_acquire) == GetCurrentThreadId()) {
    return false;
  }

  ThreadDeskState& st = getThreadDeskState();
  int64_t now = nowMs();
  if (!force && !forceReattach && now - st.lastCheckMs < 30) return false;
  st.lastCheckMs = now;

  DWORD openErr = 0;
  HDESK input = openActiveInputDesktopWithRecovery(openErr);
  if (!input) {
    if (st.lastErrKey != L"<OpenInputDesktop>" || st.lastErrCode != openErr) {
      st.lastErrKey = L"<OpenInputDesktop>";
      st.lastErrCode = openErr;
      if (openErr == ERROR_ACCESS_DENIED) {
        OSYN_LOGW("cannot open active desktop (lock screen/UAC requires the OpenSynergy background service; " +
                  processSecurityContextSummary() + ")");
      } else {
        OSYN_LOGW("OpenInputDesktop failed (error " + std::to_string(openErr) + "; " +
                  processSecurityContextSummary() + ")");
      }
    }
    return false;
  }

  std::wstring target = desktopName(input);
  HDESK cur = GetThreadDesktop(GetCurrentThreadId());
  if (!st.origDesk) st.origDesk = cur;
  std::wstring current = desktopName(cur);
  if (!forceReattach && !target.empty() && _wcsicmp(target.c_str(), current.c_str()) == 0) {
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
                  "' (enable the OpenSynergy lock-screen service to control lock screen/UAC; " +
                  processSecurityContextSummary() + ")");
      } else {
        OSYN_LOGW("SetThreadDesktop('" + narrowAscii(target) + "') failed (error " +
                  std::to_string(err) + "; cur=" + narrowAscii(current) + "; " +
                  processSecurityContextSummary() + ")");
      }
    }
    return false;
  }
  bool nameChanged = (_wcsicmp(st.name.c_str(), target.c_str()) != 0);
  if (st.desk) CloseDesktop(st.desk);
  st.desk = input;
  st.name = target;
  st.lastErrKey.clear();
  st.lastErrCode = 0;
  if (nameChanged) {
    st.verifiedDesk.clear();
    OSYN_LOGI("attached input thread to desktop: " + narrowAscii(target) +
              " (" + processSecurityContextSummary() + ")");
  }
  return true;
}

void triggerSoftwareSas() {
  static std::once_flag once;
  using FnSendSas = VOID(WINAPI*)(BOOL);
  static FnSendSas fnSendSas = nullptr;
  std::call_once(once, []() {
    if (HMODULE sas = loadSystemDll(L"sas.dll")) {
      fnSendSas = reinterpret_cast<FnSendSas>(reinterpret_cast<void*>(GetProcAddress(sas, "SendSAS")));
    }
  });
  if (fnSendSas) {
    OSYN_LOGI("triggering Windows Secure Attention Sequence (SendSAS)");
    fnSendSas(FALSE);
  }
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

// Lightweight UI helper for:
//  1) Crash-safe invisible cursor shield window while Windows Server controls a remote client.
//  2) Brief pulsing green ring overlay (visual switch cue) when focus enters a Windows Client.
// Pre-started in WinInjector constructor so WH_MOUSE_LL never blocks on thread creation.
// Never calls SetThreadDesktop on a thread that already created WS_POPUP windows (which
// fails with ERROR_BUSY 170 on Windows due to hidden IME windows); instead spawns a fresh
// clean inner UI thread when the cursor shield needs to follow a desktop switch, and skips
// switch-cue overlays on secure desktops like Winlogon.
class WinOverlayHelper {
 public:
  WinOverlayHelper() = default;
  ~WinOverlayHelper() { stop(); }

  void ensureStarted() {
    std::lock_guard<std::mutex> lk(mu_);
    if (supervisor_.joinable() || stopRequested_.load(std::memory_order_acquire)) return;
    auto ready = std::make_shared<std::promise<void>>();
    auto fut = ready->get_future();
    supervisor_ = std::thread([this, ready]() {
      bool firstReady = false;
      while (!stopRequested_.load(std::memory_order_acquire)) {
        std::wstring activeNow = queryActiveInputDesktopName();
        HDESK targetDesk = nullptr;
        std::wstring targetName = activeNow;
        // Only attach overlay windows to a secure desktop (Winlogon) when the Server cursor
        // shield is actually active; Clients never need overlay windows on Winlogon.
        if (!isSecureDesktopName(activeNow) || shieldVisible_.load(std::memory_order_acquire)) {
          DWORD openErr = 0;
          targetDesk = openActiveInputDesktopWithRecovery(openErr);
          if (targetDesk) targetName = desktopName(targetDesk);
        } else {
          targetName = desktopName(GetThreadDesktop(GetCurrentThreadId()));
        }

        // Start a brand-new clean UI thread bound to targetDesk BEFORE creating any HWND.
        std::atomic<DWORD> innerTid{0};
        auto innerReady = std::make_shared<std::promise<void>>();
        auto innerFut = innerReady->get_future();
        std::thread inner([this, targetDesk, innerReady, &innerTid]() {
          HDESK origDesk = GetThreadDesktop(GetCurrentThreadId());
          bool switched = false;
          if (targetDesk) {
            switched = (SetThreadDesktop(targetDesk) != FALSE);
          }

          MSG msg{};
          PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
          DWORD tid = GetCurrentThreadId();
          innerTid.store(tid, std::memory_order_release);
          activeTid_.store(tid, std::memory_order_release);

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

          HWND shield = CreateWindowExW(
              WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
              L"OpenSynergyCursorShield", L"", WS_POPUP,
              0, 0, 7, 7, nullptr, nullptr, inst, nullptr);
          if (shield) SetLayeredWindowAttributes(shield, 0, 1, LWA_ALPHA);

          HWND cue = CreateWindowExW(
              WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
              L"OpenSynergySwitchCue", L"", WS_POPUP,
              0, 0, 56, 56, nullptr, nullptr, inst, nullptr);
          if (cue) SetLayeredWindowAttributes(cue, RGB(255, 0, 255), 230, LWA_COLORKEY | LWA_ALPHA);

          if (shieldVisible_.load(std::memory_order_acquire) && shield) {
            int sx = lastShieldX_.load(std::memory_order_acquire);
            int sy = lastShieldY_.load(std::memory_order_acquire);
            SetWindowPos(shield, HWND_TOPMOST, sx - 3, sy - 3, 7, 7, SWP_NOACTIVATE | SWP_SHOWWINDOW);
          }

          innerReady->set_value();

          bool quit = false;
          while (!quit && !stopRequested_.load(std::memory_order_acquire)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
              if (msg.message == WM_QUIT) { quit = true; break; }
              if (msg.message == kMsgShieldShow) {
                int sx = int(msg.wParam);
                int sy = int(msg.lParam);
                lastShieldX_.store(sx, std::memory_order_release);
                lastShieldY_.store(sy, std::memory_order_release);
                shieldVisible_.store(true, std::memory_order_release);
                if (shield) {
                  SetWindowPos(shield, HWND_TOPMOST, sx - 3, sy - 3, 7, 7,
                               SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
              } else if (msg.message == kMsgShieldHide) {
                shieldVisible_.store(false, std::memory_order_release);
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
          }

          activeTid_.store(0, std::memory_order_release);
          innerTid.store(0, std::memory_order_release);
          if (shield) DestroyWindow(shield);
          if (cue) DestroyWindow(cue);
          if (switched && origDesk) SetThreadDesktop(origDesk);
          if (targetDesk) CloseDesktop(targetDesk);
        });

        innerFut.wait_for(std::chrono::seconds(2));
        if (!firstReady) {
          firstReady = true;
          ready->set_value();
        }

        // Wait until stop is requested OR the active desktop changes while we actually need to
        // switch (e.g. cursor shield active on Host, or returning to Default desktop).
        while (!stopRequested_.load(std::memory_order_acquire)) {
          Sleep(300);
          if (stopRequested_.load(std::memory_order_acquire)) break;
          std::wstring activeDesk = queryActiveInputDesktopName();
          if (activeDesk.empty() || targetName.empty()) continue;
          if (_wcsicmp(activeDesk.c_str(), targetName.c_str()) != 0) {
            // Only recreate on Winlogon when Server cursor shield is actually active,
            // or when returning back to Default desktop.
            if (!isSecureDesktopName(activeDesk) || shieldVisible_.load(std::memory_order_acquire)) {
              break;
            }
          }
        }

        DWORD tid = innerTid.load(std::memory_order_acquire);
        if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
        if (inner.joinable()) inner.join();
      }
      if (!firstReady) ready->set_value();
    });
    fut.wait_for(std::chrono::seconds(2));
  }

  void showCursorShield(int gx, int gy) {
    lastShieldX_.store(gx, std::memory_order_release);
    lastShieldY_.store(gy, std::memory_order_release);
    shieldVisible_.store(true, std::memory_order_release);
    DWORD t = activeTid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgShieldShow, WPARAM(gx), LPARAM(gy));
  }
  void hideCursorShield() {
    shieldVisible_.store(false, std::memory_order_release);
    DWORD t = activeTid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgShieldHide, 0, 0);
  }
  void flashSwitchCue(int gx, int gy) {
    // Skip visual cue ring on Winlogon / secure desktops (never spawn cue windows over lock screen).
    if (isSecureDesktopName(queryActiveInputDesktopName())) return;
    DWORD t = activeTid_.load(std::memory_order_acquire);
    if (t) PostThreadMessageW(t, kMsgCueFlash, WPARAM(gx), LPARAM(gy));
  }

  void stop() {
    std::thread toJoin;
    {
      std::lock_guard<std::mutex> lk(mu_);
      stopRequested_.store(true, std::memory_order_release);
      DWORD t = activeTid_.load(std::memory_order_acquire);
      if (t) PostThreadMessageW(t, WM_QUIT, 0, 0);
      toJoin = std::move(supervisor_);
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
  std::atomic<DWORD> activeTid_{0};
  std::atomic<bool> shieldVisible_{false};
  std::atomic<int> lastShieldX_{0};
  std::atomic<int> lastShieldY_{0};
  std::thread supervisor_;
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

  static bool send(const INPUT& in, bool forceSync = false) {
    syncThreadToInputDesktop(forceSync, false);
    INPUT tagged = in;
    if (tagged.type == INPUT_MOUSE) tagged.mi.dwExtraInfo = kOsynInjectedTag;
    else if (tagged.type == INPUT_KEYBOARD) tagged.ki.dwExtraInfo = kOsynInjectedTag;
    SetLastError(0);
    if (SendInput(1, &tagged, sizeof(INPUT)) != 0) return true;
    DWORD err1 = GetLastError();

    // Force a fresh OpenInputDesktop + SetThreadDesktop even if the desktop name matches
    // (recovers from stale HDESK handles across lock/unlock/UAC transitions).
    syncThreadToInputDesktop(true, true);
    SetLastError(0);
    if (SendInput(1, &tagged, sizeof(INPUT)) != 0) return true;
    DWORD err2 = GetLastError();

    // Retry once with dwExtraInfo = 0 in case a Win7 security hook filters non-zero extra info.
    INPUT untagged = in;
    if (untagged.type == INPUT_MOUSE) untagged.mi.dwExtraInfo = 0;
    else if (untagged.type == INPUT_KEYBOARD) untagged.ki.dwExtraInfo = 0;
    SetLastError(0);
    if (SendInput(1, &untagged, sizeof(INPUT)) != 0) return true;
    DWORD err3 = GetLastError();

    ThreadDeskState& st = getThreadDeskState();
    int64_t now = nowMs();
    std::wstring curDesk = desktopName(GetThreadDesktop(GetCurrentThreadId()));
    if (now - st.lastSendErrLogMs >= 5000 || st.lastSendErrCode != err1 || st.lastSendErrDesk != curDesk) {
      st.lastSendErrLogMs = now;
      st.lastSendErrCode = err1;
      st.lastSendErrDesk = curDesk;
      std::wstring actDesk = queryActiveInputDesktopName();
      OSYN_LOGW("SendInput(type=" + std::to_string(in.type) + ") failed (err=" +
                std::to_string(err1) + "/" + std::to_string(err2) + "/" + std::to_string(err3) +
                ", threadDesk=" + narrowAscii(curDesk) +
                ", activeDesk=" + narrowAscii(actDesk) +
                ", " + processSecurityContextSummary() + ")");
    }
    return false;
  }

  void syncActiveDesktop() override {
    syncThreadToInputDesktop(true, false);
  }

  void moveTo(int x, int y) override {
    syncThreadToInputDesktop(false, false);
    MonitorRect vb = queryWinVirtualBounds();
    int primW = GetSystemMetrics(SM_CXSCREEN);
    int primH = GetSystemMetrics(SM_CYSCREEN);
    bool multiMon = (vb.x != 0 || vb.y != 0 || vb.w != primW || vb.h != primH);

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
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | (multiMon ? MOUSEEVENTF_VIRTUALDESK : 0);
    bool sent = send(in, false);

    int gx = vb.x + x;
    int gy = vb.y + y;
    ThreadDeskState& st = getThreadDeskState();
    bool onSecure = isSecureDesktopName(st.name);

    if (!sent) {
      mouse_event(in.mi.dwFlags, DWORD(in.mi.dx), DWORD(in.mi.dy), 0, 0);
      SetCursorPos(gx, gy);
    }

    // On secure desktops (e.g. Winlogon), actively verify whether the cursor moved and fall back
    // to SetCursorPos + mouse_event if SendInput was silently ignored, logging once per switch.
    if (onSecure) {
      POINT after{};
      BOOL gotPos = GetCursorPos(&after);
      bool close = gotPos && std::abs(int(after.x) - gx) <= 8 && std::abs(int(after.y) - gy) <= 8;
      if (!close) {
        if (sent) {
          mouse_event(in.mi.dwFlags, DWORD(in.mi.dx), DWORD(in.mi.dy), 0, 0);
        }
        SetLastError(0);
        BOOL setOk = SetCursorPos(gx, gy);
        DWORD setErr = setOk ? 0 : GetLastError();
        POINT after2{};
        BOOL gotPos2 = GetCursorPos(&after2);
        if (st.verifiedDesk != st.name) {
          st.verifiedDesk = st.name;
          OSYN_LOGW("secure-desktop mouse check (" + narrowAscii(st.name) +
                    "): SendInput=" + (sent ? "1" : "0") +
                    " want=(" + std::to_string(gx) + "," + std::to_string(gy) + ")" +
                    " afterSend=(" + (gotPos ? (std::to_string(after.x) + "," + std::to_string(after.y)) : "err") + ")" +
                    " setCursorPos=" + (setOk ? "1" : ("0/err=" + std::to_string(setErr))) +
                    " afterSet=(" + (gotPos2 ? (std::to_string(after2.x) + "," + std::to_string(after2.y)) : "err") + ")");
        }
      } else if (st.verifiedDesk != st.name) {
        st.verifiedDesk = st.name;
        OSYN_LOGI("verified mouse input on desktop: " + narrowAscii(st.name));
      }
    }
  }

  void beginRemoteCapture(int parkX, int parkY) override {
    syncThreadToInputDesktop(true, false);
    MonitorRect vb = queryWinVirtualBounds();
    int gx = vb.x + parkX;
    int gy = vb.y + parkY;
    SetCursorPos(gx, gy);
    overlay.showCursorShield(gx, gy);
  }
  void endRemoteCapture(int returnX, int returnY) override {
    syncThreadToInputDesktop(true, false);
    overlay.hideCursorShield();
    MonitorRect vb = queryWinVirtualBounds();
    SetCursorPos(vb.x + returnX, vb.y + returnY);
  }
  void warpLocal(int x, int y) override {
    syncThreadToInputDesktop(false, false);
    MonitorRect vb = queryWinVirtualBounds();
    SetCursorPos(vb.x + x, vb.y + y);
  }

  void wakeDisplay() override {
    syncThreadToInputDesktop(true, false);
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
    if (SendInput(2, nudge, sizeof(INPUT)) == 0) {
      syncThreadToInputDesktop(true, true);
      if (SendInput(2, nudge, sizeof(INPUT)) == 0) {
        mouse_event(MOUSEEVENTF_MOVE, 1, 0, 0, 0);
        mouse_event(MOUSEEVENTF_MOVE, DWORD(-1), 0, 0, 0);
      }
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
    if (!send(in, true)) {
      mouse_event(in.mi.dwFlags, 0, 0, in.mi.mouseData, 0);
    }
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
      if (!send(in)) mouse_event(MOUSEEVENTF_WHEEL, 0, 0, DWORD(dy120), 0);
    }
    if (dx120 != 0) {
      INPUT in{};
      in.type = INPUT_MOUSE;
      in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
      in.mi.mouseData = DWORD(dx120);
      if (!send(in)) mouse_event(MOUSEEVENTF_HWHEEL, 0, 0, DWORD(dx120), 0);
    }
  }

  void keyLocked(uint16_t hidUsage, bool down) {
    bool ext = false;
    int scan = winScanFromHid(hidUsage, ext);
    int vk = winVkFromHid(hidUsage);
    if (scan < 0 && vk == 0) return;

    // Support Ctrl+Alt+Del on secure/Winlogon desktops via sas.dll SendSAS(FALSE).
    if (down && (hidUsage == hid::kDelete || hidUsage == hid::kKpDot)) {
      bool ctrl = pressedKeys.count(hid::kLCtrl) || pressedKeys.count(hid::kRCtrl);
      bool alt = pressedKeys.count(hid::kLAlt) || pressedKeys.count(hid::kRAlt);
      if (ctrl && alt && isSecureDesktopName(getThreadDeskState().name)) {
        triggerSoftwareSas();
        return;
      }
    }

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
    if (!send(in, true)) {
      DWORD flags = (down ? 0u : KEYEVENTF_KEYUP) | (ext ? KEYEVENTF_EXTENDEDKEY : 0u);
      if (vk != 0) {
        keybd_event(BYTE(vk), BYTE(scan >= 0 ? scan : 0), flags, 0);
      } else if (scan >= 0) {
        keybd_event(0, BYTE(scan), flags | KEYEVENTF_SCANCODE, 0);
      }
    }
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

    // Supervisor spawns a fresh clean hook thread on every desktop transition so
    // SetThreadDesktop is ALWAYS called BEFORE PeekMessage/SetWindowsHookEx (never ERROR_BUSY).
    thread = std::thread([this, startedPromise]() {
      bool initialReported = false;
      std::wstring lastWarnDesk;

      while (!stopRequested.load(std::memory_order_acquire)) {
        DWORD openErr = 0;
        HDESK targetDesk = openActiveInputDesktopWithRecovery(openErr);
        std::wstring targetName = targetDesk ? desktopName(targetDesk) : desktopName(GetThreadDesktop(GetCurrentThreadId()));
        if (!targetDesk && initialReported) {
          std::wstring act = queryActiveInputDesktopName();
          if (lastWarnDesk != act) {
            lastWarnDesk = act;
            OSYN_LOGW("capture OpenInputDesktop('" + narrowAscii(act) +
                      "') failed (error " + std::to_string(openErr) + "; " +
                      processSecurityContextSummary() + ")");
          }
        }

        auto hookReady = std::make_shared<std::promise<bool>>();
        auto hookFut = hookReady->get_future();
        std::atomic<bool> innerDone{false};

        std::thread hookThread([this, targetDesk, targetName, initialReported, hookReady, &innerDone]() {
          HDESK origDesk = GetThreadDesktop(GetCurrentThreadId());
          bool switched = false;
          if (targetDesk) {
            switched = (SetThreadDesktop(targetDesk) != FALSE);
            if (!switched && initialReported) {
              OSYN_LOGW("capture SetThreadDesktop('" + narrowAscii(targetName) +
                        "') failed (error " + std::to_string(GetLastError()) + ")");
            }
          }

          MSG msg{};
          PeekMessageA(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
          DWORD tid = GetCurrentThreadId();
          threadId.store(tid, std::memory_order_release);
          g_activeCaptureHookTid.store(tid, std::memory_order_release);

          if (stopRequested.load(std::memory_order_acquire)) {
            g_activeCaptureHookTid.store(0, std::memory_order_release);
            threadId.store(0, std::memory_order_release);
            if (switched && origDesk) SetThreadDesktop(origDesk);
            if (targetDesk) CloseDesktop(targetDesk);
            innerDone.store(true, std::memory_order_release);
            hookReady->set_value(false);
            return;
          }

          hKeyboard = SetWindowsHookExA(WH_KEYBOARD_LL, keyboardHook, GetModuleHandleA(nullptr), 0);
          hMouse = SetWindowsHookExA(WH_MOUSE_LL, mouseHook, GetModuleHandleA(nullptr), 0);
          bool ok = (hKeyboard != nullptr && hMouse != nullptr);
          if (!ok) {
            OSYN_LOGE("SetWindowsHookEx failed (error " + std::to_string(GetLastError()) + ")");
            if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
            if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
            g_activeCaptureHookTid.store(0, std::memory_order_release);
            threadId.store(0, std::memory_order_release);
            if (switched && origDesk) SetThreadDesktop(origDesk);
            if (targetDesk) CloseDesktop(targetDesk);
            innerDone.store(true, std::memory_order_release);
            hookReady->set_value(false);
            return;
          }

          if (initialReported && !targetName.empty()) {
            if (enginePtr) enginePtr->resetHostHeldKeys();
            OSYN_LOGI("capture hook attached to desktop: " + narrowAscii(targetName));
          }
          hookReady->set_value(true);

          bool quit = false;
          while (!quit && !stopRequested.load(std::memory_order_acquire)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 150, QS_ALLINPUT);
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
              if (msg.message == WM_QUIT) { quit = true; break; }
              TranslateMessage(&msg);
              DispatchMessageA(&msg);
            }
          }

          if (hKeyboard) { UnhookWindowsHookEx(hKeyboard); hKeyboard = nullptr; }
          if (hMouse) { UnhookWindowsHookEx(hMouse); hMouse = nullptr; }
          g_activeCaptureHookTid.store(0, std::memory_order_release);
          threadId.store(0, std::memory_order_release);
          if (switched && origDesk) SetThreadDesktop(origDesk);
          if (targetDesk) CloseDesktop(targetDesk);
          innerDone.store(true, std::memory_order_release);
        });

        bool ok = (hookFut.wait_for(std::chrono::seconds(4)) == std::future_status::ready) && hookFut.get();
        if (!initialReported) {
          initialReported = true;
          startedPromise->set_value(ok);
          if (!ok) {
            if (hookThread.joinable()) hookThread.join();
            return;
          }
        } else if (!ok) {
          if (hookThread.joinable()) hookThread.join();
          Sleep(500);
          continue;
        }
        lastWarnDesk.clear();

        // Monitor active input desktop while hooks run cleanly on hookThread.
        while (!stopRequested.load(std::memory_order_acquire) &&
               !innerDone.load(std::memory_order_acquire)) {
          Sleep(150);
          if (stopRequested.load(std::memory_order_acquire)) break;
          std::wstring activeDesk = queryActiveInputDesktopName();
          if (!activeDesk.empty() && !targetName.empty() &&
              _wcsicmp(activeDesk.c_str(), targetName.c_str()) != 0) {
            // Only restart hook thread if we can actually open the new desktop (prevents
            // thrashing in non-service foreground mode where Winlogon returns ACCESS_DENIED).
            DWORD probeErr = 0;
            HDESK probe = openActiveInputDesktopWithRecovery(probeErr);
            if (probe) {
              CloseDesktop(probe);
              break;
            }
            if (lastWarnDesk != activeDesk) {
              lastWarnDesk = activeDesk;
              OSYN_LOGW("capture OpenInputDesktop('" + narrowAscii(activeDesk) +
                        "') failed (error " + std::to_string(probeErr) + ")");
            }
          }
        }

        DWORD tid = threadId.load(std::memory_order_acquire);
        if (tid != 0) PostThreadMessageA(tid, WM_QUIT, 0, 0);
        if (hookThread.joinable()) hookThread.join();
      }
      if (!initialReported) startedPromise->set_value(false);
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
