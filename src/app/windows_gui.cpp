// OpenSynergy Windows GUI (Win32/GDI only, Windows 7 compatible).
// Build with Visual Studio 2019 (v142), Win32 (x86). No APIs beyond Win7.
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include "Config.h"
#include "Engine.h"
#include "Logger.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
HWND g_main = nullptr, g_role = nullptr, g_name = nullptr, g_port = nullptr,
     g_serverHost = nullptr, g_backend = nullptr, g_status = nullptr, g_log = nullptr,
     g_layout = nullptr, g_list = nullptr, g_newName = nullptr, g_newIp = nullptr,
     g_startBtn = nullptr;
osyn::AppConfig g_cfg;
osyn::Engine* g_engine = nullptr;
std::string g_configPath;
const UINT_PTR kTimerStatus = 1;
const UINT kMsgLog = WM_USER + 100;

std::string getText(HWND h) {
  char buf[512] = {};
  GetWindowTextA(h, buf, sizeof(buf));
  return buf;
}
void setText(HWND h, const std::string& s) { SetWindowTextA(h, s.c_str()); }
void appendLog(const std::string& line) {
  if (!g_log) return;
  std::string* copy = new std::string(line + "\r\n");
  PostMessageA(g_main, kMsgLog, reinterpret_cast<WPARAM>(copy), 0);
}

void refreshList() {
  SendMessageA(g_list, LB_RESETCONTENT, 0, 0);
  for (auto& s : g_cfg.screens) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s  %s  x=%d y=%d %dx%d",
                  s.isHost ? "* " : "  ", s.name.c_str(), s.ip.c_str(), s.x, s.y, s.w, s.h);
    SendMessageA(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf));
  }
  InvalidateRect(g_layout, nullptr, TRUE);
}

void applyUIToConfig() {
  g_cfg.role = (SendMessageA(g_role, CB_GETCURSEL, 0, 0) == 1) ? osyn::Role::Client : osyn::Role::Server;
  g_cfg.name = getText(g_name); if (g_cfg.name.empty()) g_cfg.name = "WinPC";
  g_cfg.port = std::atoi(getText(g_port).c_str()); if (g_cfg.port <= 0) g_cfg.port = 24800;
  g_cfg.serverPort = g_cfg.port;
  g_cfg.serverHost = getText(g_serverHost); if (g_cfg.serverHost.empty()) g_cfg.serverHost = "127.0.0.1";
  g_cfg.backend = (SendMessageA(g_backend, CB_GETCURSEL, 0, 0) == 1) ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;
}
void refreshUIFromConfig() {
  SendMessageA(g_role, CB_SETCURSEL, g_cfg.role == osyn::Role::Client ? 1 : 0, 0);
  setText(g_name, g_cfg.name);
  char buf[32]; std::snprintf(buf, sizeof(buf), "%d", g_cfg.port); setText(g_port, buf);
  setText(g_serverHost, g_cfg.serverHost);
  SendMessageA(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
  refreshList();
}

void startStop() {
  if (g_engine) {
    g_engine->stop();
    delete g_engine; g_engine = nullptr;
    setText(g_startBtn, "Start");
    setText(g_status, "Stopped");
    return;
  }
  applyUIToConfig();
  g_engine = new osyn::Engine(g_cfg);
  if (!g_engine->start()) {
    setText(g_status, "Failed to start (see log)");
    delete g_engine; g_engine = nullptr;
    return;
  }
  setText(g_startBtn, "Stop");
  setText(g_status, "Running");
}

HWND mkButton(HWND parent, int id, const char* title, int x, int y, int w, int h) {
  return CreateWindowExA(0, "BUTTON", title, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         x, y, w, h, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
}
HWND mkEdit(HWND parent, int id, const char* text, int x, int y, int w, int h = 22, DWORD style = 0) {
  return CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", text, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | style,
                         x, y, w, h, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
}
HWND mkLabel(HWND parent, const char* text, int x, int y, int w) {
  return CreateWindowExA(0, "STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, 18, parent, nullptr, nullptr, nullptr);
}
HWND mkCombo(HWND parent, int id, const char* a, const char* b, int x, int y, int w) {
  HWND h = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                           x, y, w, 120, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  SendMessageA(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));
  SendMessageA(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
  SendMessageA(h, CB_SETCURSEL, 0, 0);
  return h;
}

// ---- Layout canvas ----
int g_dragIndex = -1;
POINT g_lastPt = {};
void computeTransform(HWND hwnd, double& scale, int& ox, int& oy) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  double minX = 0, minY = 0, maxX = 1920, maxY = 1080;
  if (!g_cfg.screens.empty()) {
    bool first = true;
    for (auto& s : g_cfg.screens) {
      if (first) { minX = s.x; minY = s.y; maxX = s.x + s.w; maxY = s.y + s.h; first = false; }
      minX = std::min(minX, double(s.x)); minY = std::min(minY, double(s.y));
      maxX = std::max(maxX, double(s.x + s.w)); maxY = std::max(maxY, double(s.y + s.h));
    }
  }
  double pad = 12;
  double sx = (rc.right - rc.left - pad * 2) / (maxX - minX > 0 ? (maxX - minX) : 1);
  double sy = (rc.bottom - rc.top - pad * 2) / (maxY - minY > 0 ? (maxY - minY) : 1);
  scale = std::min(sx, sy);
  ox = int(minX); oy = int(minY);
}
LRESULT CALLBACK layoutProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps{}; HDC dc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      HBRUSH bg = CreateSolidBrush(RGB(40, 40, 40));
      FillRect(dc, &rc, bg); DeleteObject(bg);
      double scale; int ox, oy; computeTransform(hwnd, scale, ox, oy);
      for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
        auto& s = g_cfg.screens[i];
        int x = 12 + int((s.x - ox) * scale), y = 12 + int((s.y - oy) * scale);
        int w = std::max(10, int(s.w * scale)), h = std::max(10, int(s.h * scale));
        HBRUSH br = CreateSolidBrush(s.isHost ? RGB(51, 115, 191) : RGB(89, 153, 102));
        HBRUSH old = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, int(i) == g_dragIndex ? 3 : 1, RGB(255, 255, 255));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        Rectangle(dc, x, y, x + w, y + h);
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, old); DeleteObject(br);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
        std::string label = std::string(s.isHost ? "* " : "") + s.name;
        TextOutA(dc, x + 6, y + 5, label.c_str(), int(label.size()));
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_LBUTTONDOWN: {
      double scale; int ox, oy; computeTransform(hwnd, scale, ox, oy);
      int lx = ox + int((GET_X_LPARAM(lParam) - 12) / scale);
      int ly = oy + int((GET_Y_LPARAM(lParam) - 12) / scale);
      g_dragIndex = -1;
      for (int i = int(g_cfg.screens.size()) - 1; i >= 0; --i) {
        auto& s = g_cfg.screens[size_t(i)];
        if (lx >= s.x && lx < s.x + s.w && ly >= s.y && ly < s.y + s.h) { g_dragIndex = i; break; }
      }
      g_lastPt.x = GET_X_LPARAM(lParam); g_lastPt.y = GET_Y_LPARAM(lParam);
      SetCapture(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (g_dragIndex >= 0 && (wParam & MK_LBUTTON)) {
        double scale; int ox, oy; computeTransform(hwnd, scale, ox, oy);
        auto& s = g_cfg.screens[size_t(g_dragIndex)];
        s.x += int((GET_X_LPARAM(lParam) - g_lastPt.x) / scale);
        s.y += int((GET_Y_LPARAM(lParam) - g_lastPt.y) / scale);
        g_lastPt.x = GET_X_LPARAM(lParam); g_lastPt.y = GET_Y_LPARAM(lParam);
        InvalidateRect(hwnd, nullptr, TRUE);
      }
      return 0;
    }
    case WM_LBUTTONUP:
      g_dragIndex = -1; ReleaseCapture();
      refreshList();
      return 0;
    default: break;
  }
  return DefWindowProcA(hwnd, msg, wParam, lParam);
}

enum { kIdRole = 100, kIdName, kIdPort, kIdServerHost, kIdBackend, kIdStart, kIdSave,
       kIdAdd, kIdRemove, kIdNewName, kIdNewIp, kIdList, kIdLog };

LRESULT CALLBACK mainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      mkLabel(hwnd, "Role", 12, 12, 36);
      g_role = mkCombo(hwnd, kIdRole, "Server (host)", "Client", 52, 10, 130);
      mkLabel(hwnd, "This PC name", 192, 12, 90);
      g_name = mkEdit(hwnd, kIdName, "", 284, 10, 120);
      mkLabel(hwnd, "Port", 414, 12, 34);
      g_port = mkEdit(hwnd, kIdPort, "24800", 450, 10, 60);
      mkLabel(hwnd, "Server IP (client)", 520, 12, 110);
      g_serverHost = mkEdit(hwnd, kIdServerHost, "127.0.0.1", 632, 10, 140);
      mkLabel(hwnd, "Backend", 12, 44, 56);
      g_backend = mkCombo(hwnd, kIdBackend, "Real", "Null (test)", 70, 42, 130);
      g_startBtn = mkButton(hwnd, kIdStart, "Start", 210, 42, 90, 26);
      mkButton(hwnd, kIdSave, "Save config", 308, 42, 110, 26);
      g_status = mkLabel(hwnd, "Stopped", 428, 46, 340);
      WNDCLASSEXA wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = layoutProc;
      wc.hInstance = GetModuleHandle(nullptr); wc.lpszClassName = "OpenSynergyLayout";
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
      RegisterClassExA(&wc);
      g_layout = CreateWindowExA(WS_EX_CLIENTEDGE, "OpenSynergyLayout", "", WS_CHILD | WS_VISIBLE,
                                 12, 78, 772, 190, hwnd, nullptr, nullptr, nullptr);
      mkLabel(hwnd, "Drag screens to arrange. New client name/IP:", 12, 274, 260);
      g_newName = mkEdit(hwnd, kIdNewName, "MacPC", 276, 272, 110);
      g_newIp = mkEdit(hwnd, kIdNewIp, "192.168.1.20", 392, 272, 140);
      mkButton(hwnd, kIdAdd, "Add", 540, 272, 70, 24);
      mkButton(hwnd, kIdRemove, "Remove", 618, 272, 80, 24);
      g_list = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
                               12, 304, 772, 110, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdList)), nullptr, nullptr);
      g_log = mkEdit(hwnd, kIdLog, "", 12, 422, 772, 190, ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      refreshUIFromConfig();
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_TIMER:
      if (g_engine) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "Running: %s active=%s connected=%d",
                      g_cfg.role == osyn::Role::Server ? "server" : "client",
                      g_engine->activeScreen().c_str(), g_engine->connected() ? 1 : 0);
        setText(g_status, buf);
      }
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      if (id == kIdStart) startStop();
      else if (id == kIdSave) {
        applyUIToConfig();
        std::string err;
        if (osyn::saveConfig(g_configPath, g_cfg, err)) appendLog("Config saved.");
        else appendLog("Save failed: " + err);
      } else if (id == kIdAdd) {
        std::string n = getText(g_newName), ip = getText(g_newIp);
        if (n.empty()) { appendLog("Add client: enter a name first."); return 0; }
        osyn::ScreenRect* h = g_cfg.hostScreen();
        osyn::ScreenRect s;
        s.name = n; s.ip = ip.empty() ? "127.0.0.1" : ip;
        s.x = h ? h->x + h->w : 1920; s.y = h ? h->y : 0; s.w = 1920; s.h = 1080; s.port = g_cfg.port;
        bool replaced = false;
        for (auto& e : g_cfg.screens) if (!e.isHost && e.name == s.name) { e = s; replaced = true; }
        if (!replaced) g_cfg.screens.push_back(s);
        refreshList();
      } else if (id == kIdRemove) {
        int sel = int(SendMessageA(g_list, LB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < int(g_cfg.screens.size())) {
          if (g_cfg.screens[size_t(sel)].isHost) appendLog("Cannot remove the host screen.");
          else { g_cfg.screens.erase(g_cfg.screens.begin() + sel); refreshList(); }
        }
      }
      return 0;
    }
    case kMsgLog: {
      std::string* line = reinterpret_cast<std::string*>(wParam);
      int len = int(SendMessageA(g_log, WM_GETTEXTLENGTH, 0, 0));
      SendMessageA(g_log, EM_SETSEL, len, len);
      SendMessageA(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line->c_str()));
      delete line;
      return 0;
    }
    case WM_DESTROY:
      KillTimer(hwnd, kTimerStatus);
      if (g_engine) { g_engine->stop(); delete g_engine; g_engine = nullptr; }
      PostQuitMessage(0);
      return 0;
    default: break;
  }
  return DefWindowProcA(hwnd, msg, wParam, lParam);
}
}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  (void)hInstance;
  INITCOMMONCONTROLSEX icc{}; icc.dwSize = sizeof(icc); icc.dwICC = ICC_LISTVIEW_CLASSES;
  InitCommonControlsEx(&icc);

  char home[MAX_PATH] = {};
  if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) == 0)
    GetEnvironmentVariableA("HOME", home, sizeof(home));
  g_configPath = std::string(home) + "\\.open-synergy.conf";
  g_cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig(g_configPath, loaded, err)) g_cfg = loaded;
  }

  WNDCLASSEXA wc{}; wc.cbSize = sizeof(wc); wc.lpfnWndProc = mainProc;
  wc.hInstance = GetModuleHandle(nullptr); wc.lpszClassName = "OpenSynergyMain";
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  if (!RegisterClassExA(&wc)) return 1;
  g_main = CreateWindowExA(0, "OpenSynergyMain", "OpenSynergy",
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, 812, 660, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
  if (!g_main) return 1;
  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);
  appendLog("OpenSynergy ready. Server: add clients, arrange layout, Start. Client: set Server IP, Start.");

  MSG msg{};
  while (GetMessage(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessage(&msg);
  }
  return 0;
}
