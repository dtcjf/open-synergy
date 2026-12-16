// OpenSynergy Windows GUI (Win32/GDI only, Windows 7 SP1 x86 compatible).
// No APIs beyond Windows 7 SP1 are used.
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include "Config.h"
#include "Engine.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {

HWND g_main = nullptr, g_role = nullptr, g_name = nullptr, g_port = nullptr,
     g_serverHost = nullptr, g_backend = nullptr, g_status = nullptr, g_log = nullptr,
     g_layout = nullptr, g_list = nullptr, g_newName = nullptr, g_newIp = nullptr,
     g_startBtn = nullptr, g_addBtn = nullptr, g_removeBtn = nullptr;
HFONT g_uiFont = nullptr;
HFONT g_monoFont = nullptr;
osyn::AppConfig g_cfg;
osyn::Engine* g_engine = nullptr;
std::set<std::string> g_connectedNames;
std::string g_configPath;
const UINT_PTR kTimerStatus = 1;
const UINT kMsgLog = WM_USER + 100;

std::string trimStr(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

std::string getText(HWND h) {
  char buf[512] = {};
  GetWindowTextA(h, buf, sizeof(buf));
  return trimStr(buf);
}

void setText(HWND h, const std::string& s) { SetWindowTextA(h, s.c_str()); }

void applyFont(HWND h, HFONT f) {
  if (h && f) SendMessageA(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
}

void appendLog(const std::string& line) {
  if (!g_main || !g_log) return;
  std::string* copy = new std::string(line + "\r\n");
  if (!PostMessageA(g_main, kMsgLog, reinterpret_cast<WPARAM>(copy), 0)) {
    delete copy;
  }
}

void refreshList() {
  SendMessageA(g_list, LB_RESETCONTENT, 0, 0);
  for (auto& s : g_cfg.screens) {
    bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s%s%s  %s  x=%d y=%d  %dx%d",
                  s.isHost ? "* " : "  ", s.name.c_str(),
                  online ? " [online]" : "",
                  s.ip.c_str(), s.x, s.y, s.w, s.h);
    SendMessageA(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(buf));
  }
  InvalidateRect(g_layout, nullptr, FALSE);
}

void updateRoleControls() {
  bool isClient = (SendMessageA(g_role, CB_GETCURSEL, 0, 0) == 1);
  EnableWindow(g_serverHost, isClient ? TRUE : FALSE);
  EnableWindow(g_newName, isClient ? FALSE : TRUE);
  EnableWindow(g_newIp, isClient ? FALSE : TRUE);
  EnableWindow(g_addBtn, isClient ? FALSE : TRUE);
  EnableWindow(g_removeBtn, isClient ? FALSE : TRUE);
}

void applyUIToConfig() {
  g_cfg.role = (SendMessageA(g_role, CB_GETCURSEL, 0, 0) == 1) ? osyn::Role::Client : osyn::Role::Server;
  g_cfg.name = getText(g_name);
  if (g_cfg.name.empty()) g_cfg.name = "WinPC";
  g_cfg.port = std::atoi(getText(g_port).c_str());
  if (g_cfg.port <= 0 || g_cfg.port > 65535) g_cfg.port = 24800;
  g_cfg.serverPort = g_cfg.port;
  g_cfg.serverHost = getText(g_serverHost);
  if (g_cfg.serverHost.empty()) g_cfg.serverHost = "127.0.0.1";
  g_cfg.backend = (SendMessageA(g_backend, CB_GETCURSEL, 0, 0) == 1) ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;
}

void refreshUIFromConfig() {
  SendMessageA(g_role, CB_SETCURSEL, g_cfg.role == osyn::Role::Client ? 1 : 0, 0);
  setText(g_name, g_cfg.name);
  int displayPort = (g_cfg.role == osyn::Role::Client) ? g_cfg.serverPort : g_cfg.port;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%d", displayPort);
  setText(g_port, buf);
  setText(g_serverHost, g_cfg.serverHost);
  SendMessageA(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
  updateRoleControls();
  refreshList();
}

void updateStatusDisplay() {
  if (!g_engine) return;
  char buf[256];
  if (g_cfg.role == osyn::Role::Server) {
    auto clients = g_engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    bool changed = (connSet != g_connectedNames);
    g_connectedNames = std::move(connSet);
    std::string act = g_engine->activeScreen();
    if (!g_engine->captureActive() && g_cfg.backend == osyn::Backend::Real) {
      std::snprintf(buf, sizeof(buf), "Server :%d (Hook failed! Run as Admin)", g_engine->boundPort());
    } else {
      std::snprintf(buf, sizeof(buf), "Server :%d | clients=%u | active=%s",
                    g_engine->boundPort(), unsigned(clients.size()),
                    act.empty() ? "host" : act.c_str());
    }
    setText(g_status, buf);
    if (changed) refreshList();
  } else {
    if (g_engine->connected()) {
      std::snprintf(buf, sizeof(buf), "Client connected -> %s:%d",
                    g_cfg.serverHost.c_str(), g_cfg.serverPort);
    } else {
      std::snprintf(buf, sizeof(buf), "Client connecting -> %s:%d ...",
                    g_cfg.serverHost.c_str(), g_cfg.serverPort);
    }
    setText(g_status, buf);
  }
}

void startStop() {
  if (g_engine) {
    g_engine->stop();
    delete g_engine;
    g_engine = nullptr;
    g_connectedNames.clear();
    refreshList();
    setText(g_startBtn, "Start");
    setText(g_status, "Stopped");
    return;
  }
  applyUIToConfig();
  g_engine = new osyn::Engine(g_cfg);
  if (!g_engine->start()) {
    setText(g_status, "Failed to start (see log)");
    delete g_engine;
    g_engine = nullptr;
    return;
  }
  g_cfg.screens = g_engine->screensSnapshot();
  refreshList();
  setText(g_startBtn, "Stop");
  updateStatusDisplay();
}

HWND mkButton(HWND parent, int id, const char* title, int x, int y, int w, int h) {
  HWND ctrl = CreateWindowExA(0, "BUTTON", title, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                              x, y, w, h, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(ctrl, g_uiFont);
  return ctrl;
}

HWND mkEdit(HWND parent, int id, const char* text, int x, int y, int w, int h = 22, DWORD style = 0) {
  HWND ctrl = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", text, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | style,
                              x, y, w, h, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(ctrl, g_uiFont);
  return ctrl;
}

HWND mkLabel(HWND parent, const char* text, int x, int y, int w) {
  HWND ctrl = CreateWindowExA(0, "STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, 18, parent, nullptr, nullptr, nullptr);
  applyFont(ctrl, g_uiFont);
  return ctrl;
}

HWND mkCombo(HWND parent, int id, const char* a, const char* b, int x, int y, int w) {
  HWND h = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                           x, y, w, 120, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  SendMessageA(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));
  SendMessageA(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b));
  SendMessageA(h, CB_SETCURSEL, 0, 0);
  return h;
}

// ---- Layout canvas ----
int g_dragIndex = -1;
POINT g_lastPt = {};
double g_dragScale = 1.0;
int g_dragOx = 0, g_dragOy = 0;

void computeTransform(HWND hwnd, double& scale, int& ox, int& oy) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  double minX = 0, minY = 0, maxX = 1920, maxY = 1080;
  if (!g_cfg.screens.empty()) {
    bool first = true;
    for (auto& s : g_cfg.screens) {
      if (first) { minX = s.x; minY = s.y; maxX = s.x + s.w; maxY = s.y + s.h; first = false; }
      minX = std::min(minX, double(s.x)); minY = std::min(minY, double(s.y));
      maxX = std::max(maxX, double(s.x + s.w)); maxY = std::max(maxY, double(s.y + s.h));
    }
  }
  double spanW = std::max(100.0, maxX - minX);
  double spanH = std::max(100.0, maxY - minY);
  minX -= spanW * 0.08; maxX += spanW * 0.08;
  minY -= spanH * 0.08; maxY += spanH * 0.08;

  double pad = 12;
  double availW = std::max(20.0, double(rc.right - rc.left) - pad * 2);
  double availH = std::max(20.0, double(rc.bottom - rc.top) - pad * 2);
  double sx = availW / (maxX - minX);
  double sy = availH / (maxY - minY);
  scale = std::max(1e-4, std::min(sx, sy));
  ox = int(minX);
  oy = int(minY);
}

LRESULT CALLBACK layoutProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;  // double-buffered paint in WM_PAINT prevents flicker
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      int cw = std::max(1, int(rc.right - rc.left));
      int ch = std::max(1, int(rc.bottom - rc.top));

      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw, ch);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      HBRUSH bg = CreateSolidBrush(RGB(38, 38, 38));
      FillRect(dc, &rc, bg);
      DeleteObject(bg);

      double scale; int ox, oy;
      if (g_dragIndex >= 0 && g_dragScale > 0) {
        scale = g_dragScale; ox = g_dragOx; oy = g_dragOy;
      } else {
        computeTransform(hwnd, scale, ox, oy);
      }

      HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
      for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
        auto& s = g_cfg.screens[i];
        bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
        int x = 12 + int((s.x - ox) * scale);
        int y = 12 + int((s.y - oy) * scale);
        int w = std::max(12, int(s.w * scale));
        int h = std::max(12, int(s.h * scale));
        COLORREF fillCol = s.isHost ? RGB(46, 112, 194)
                                    : (online ? RGB(56, 158, 92) : RGB(97, 117, 107));
        HBRUSH br = CreateSolidBrush(fillCol);
        HBRUSH oldBr = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, int(i) == g_dragIndex ? 3 : 1, RGB(255, 255, 255));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        Rectangle(dc, x, y, x + w, y + h);
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, oldBr); DeleteObject(br);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        std::string label = std::string(s.isHost ? "* " : "") + s.name + (online ? " [online]" : "");
        TextOutA(dc, x + 6, y + 5, label.c_str(), int(label.size()));
        if (h >= 34) {
          char sz[32];
          std::snprintf(sz, sizeof(sz), "%dx%d", s.w, s.h);
          TextOutA(dc, x + 6, y + 21, sz, int(std::strlen(sz)));
        }
      }

      // Highlight touching shared edges in bright green.
      auto edges = osyn::sharedEdges(g_cfg.screens);
      if (!edges.empty()) {
        HPEN edgePen = CreatePen(PS_SOLID, 3, RGB(76, 242, 115));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, edgePen));
        for (auto& e : edges) {
          MoveToEx(dc, 12 + int((e.x1 - ox) * scale), 12 + int((e.y1 - oy) * scale), nullptr);
          LineTo(dc, 12 + int((e.x2 - ox) * scale), 12 + int((e.y2 - oy) * scale));
        }
        SelectObject(dc, oldPen);
        DeleteObject(edgePen);
      }

      if (oldFont) SelectObject(dc, oldFont);
      BitBlt(screenDc, 0, 0, cw, ch, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp);
      DeleteObject(bmp);
      DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_LBUTTONDOWN: {
      computeTransform(hwnd, g_dragScale, g_dragOx, g_dragOy);
      if (g_dragScale <= 0) return 0;
      int lx = g_dragOx + int((GET_X_LPARAM(lParam) - 12) / g_dragScale);
      int ly = g_dragOy + int((GET_Y_LPARAM(lParam) - 12) / g_dragScale);
      g_dragIndex = -1;
      for (int i = int(g_cfg.screens.size()) - 1; i >= 0; --i) {
        auto& s = g_cfg.screens[size_t(i)];
        if (lx >= s.x && lx < s.x + s.w && ly >= s.y && ly < s.y + s.h) {
          g_dragIndex = i;
          break;
        }
      }
      g_lastPt.x = GET_X_LPARAM(lParam);
      g_lastPt.y = GET_Y_LPARAM(lParam);
      SetCapture(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (g_dragIndex >= 0 && (wParam & MK_LBUTTON) && g_dragScale > 0) {
        auto& s = g_cfg.screens[size_t(g_dragIndex)];
        s.x += int(std::lround((GET_X_LPARAM(lParam) - g_lastPt.x) / g_dragScale));
        s.y += int(std::lround((GET_Y_LPARAM(lParam) - g_lastPt.y) / g_dragScale));
        osyn::snapScreenToNeighbors(g_cfg.screens, size_t(g_dragIndex), 90, false);
        g_lastPt.x = GET_X_LPARAM(lParam);
        g_lastPt.y = GET_Y_LPARAM(lParam);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_LBUTTONUP:
      if (g_dragIndex >= 0) {
        osyn::snapScreenToNeighbors(g_cfg.screens, size_t(g_dragIndex), 150, true);
        if (g_engine && g_cfg.role == osyn::Role::Server) {
          g_engine->updateScreens(g_cfg.screens);
        }
      }
      g_dragIndex = -1;
      ReleaseCapture();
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
      g_role = mkCombo(hwnd, kIdRole, "Server (host)", "Client", 52, 10, 125);
      mkLabel(hwnd, "This PC name", 186, 12, 86);
      g_name = mkEdit(hwnd, kIdName, "", 274, 10, 118);
      mkLabel(hwnd, "Port", 402, 12, 32);
      g_port = mkEdit(hwnd, kIdPort, "24800", 436, 10, 58);
      mkLabel(hwnd, "Server IP (client)", 504, 12, 108);
      g_serverHost = mkEdit(hwnd, kIdServerHost, "127.0.0.1", 616, 10, 168);

      mkLabel(hwnd, "Backend", 12, 44, 56);
      g_backend = mkCombo(hwnd, kIdBackend, "Real", "Null (test)", 70, 42, 125);
      g_startBtn = mkButton(hwnd, kIdStart, "Start", 204, 42, 86, 25);
      mkButton(hwnd, kIdSave, "Save config", 298, 42, 100, 25);
      g_status = mkLabel(hwnd, "Stopped", 408, 46, 376);

      WNDCLASSEXA wc{};
      wc.cbSize = sizeof(wc);
      wc.lpfnWndProc = layoutProc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.lpszClassName = "OpenSynergyLayout";
      wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
      RegisterClassExA(&wc);
      g_layout = CreateWindowExA(WS_EX_CLIENTEDGE, "OpenSynergyLayout", "", WS_CHILD | WS_VISIBLE,
                                 12, 78, 772, 190, hwnd, nullptr, nullptr, nullptr);

      mkLabel(hwnd, "Drag screens (auto-snaps). Client name / note:", 12, 276, 266);
      g_newName = mkEdit(hwnd, kIdNewName, "MacPC", 282, 272, 116);
      g_newIp = mkEdit(hwnd, kIdNewIp, "", 404, 272, 130);
      g_addBtn = mkButton(hwnd, kIdAdd, "Add", 542, 271, 70, 24);
      g_removeBtn = mkButton(hwnd, kIdRemove, "Remove", 620, 271, 80, 24);

      g_list = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", "",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
                               12, 304, 772, 110, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdList)), nullptr, nullptr);
      applyFont(g_list, g_uiFont);

      g_log = mkEdit(hwnd, kIdLog, "", 12, 422, 772, 190, ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      applyFont(g_log, g_monoFont ? g_monoFont : g_uiFont);
      SendMessageA(g_log, EM_SETLIMITTEXT, 0, 0);  // lift default 30KB Edit limit

      refreshUIFromConfig();
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_TIMER:
      if (g_engine) {
        if (g_cfg.role == osyn::Role::Server && g_dragIndex < 0) {
          auto snap = g_engine->screensSnapshot();
          if (snap.size() == g_cfg.screens.size()) {
            for (size_t i = 0; i < snap.size(); ++i) {
              if (snap[i].w != g_cfg.screens[i].w || snap[i].h != g_cfg.screens[i].h ||
                  snap[i].x != g_cfg.screens[i].x || snap[i].y != g_cfg.screens[i].y) {
                g_cfg.screens = snap;
                refreshList();
                break;
              }
            }
          }
        }
        updateStatusDisplay();
      }
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int code = HIWORD(wParam);
      if (id == kIdRole && code == CBN_SELCHANGE) {
        updateRoleControls();
      } else if (id == kIdStart && code == BN_CLICKED) {
        startStop();
      } else if (id == kIdSave && code == BN_CLICKED) {
        applyUIToConfig();
        std::string err;
        if (osyn::saveConfig(g_configPath, g_cfg, err)) appendLog("Config saved.");
        else appendLog("Save failed: " + err);
      } else if (id == kIdAdd && code == BN_CLICKED) {
        std::string n = getText(g_newName), ip = getText(g_newIp);
        if (n.empty()) { appendLog("Add client: enter a name first."); return 0; }
        applyUIToConfig();
        if (const osyn::ScreenRect* h = g_cfg.hostScreen(); h && n == h->name) {
          appendLog("Add client: client name cannot match this PC's own name.");
          return 0;
        }
        osyn::ScreenRect* h = g_cfg.hostScreen();
        osyn::ScreenRect s;
        s.name = n;
        s.ip = ip;
        s.x = h ? h->x + h->w : 1920;
        s.y = h ? h->y : 0;
        s.w = 1920;
        s.h = 1080;
        s.port = g_cfg.port;
        s.isHost = false;
        bool replaced = false;
        for (auto& e : g_cfg.screens) {
          if (!e.isHost && e.name == s.name) {
            e.ip = s.ip;
            e.port = s.port;
            replaced = true;
          }
        }
        if (!replaced) {
          g_cfg.screens.push_back(s);
          osyn::snapScreenToNeighbors(g_cfg.screens, g_cfg.screens.size() - 1, 120, true);
        }
        if (g_engine && g_cfg.role == osyn::Role::Server) {
          g_engine->updateScreens(g_cfg.screens);
        }
        refreshList();
      } else if (id == kIdRemove && code == BN_CLICKED) {
        int sel = int(SendMessageA(g_list, LB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < int(g_cfg.screens.size())) {
          if (g_cfg.screens[size_t(sel)].isHost) appendLog("Cannot remove the host screen.");
          else {
            g_cfg.screens.erase(g_cfg.screens.begin() + sel);
            if (g_engine && g_cfg.role == osyn::Role::Server) {
              g_engine->updateScreens(g_cfg.screens);
            }
            refreshList();
          }
        }
      }
      return 0;
    }
    case kMsgLog: {
      std::string* line = reinterpret_cast<std::string*>(wParam);
      if (line && g_log) {
        int len = int(SendMessageA(g_log, WM_GETTEXTLENGTH, 0, 0));
        if (len > 100000) {
          SendMessageA(g_log, EM_SETSEL, 0, 20000);
          SendMessageA(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(""));
          len = int(SendMessageA(g_log, WM_GETTEXTLENGTH, 0, 0));
        }
        SendMessageA(g_log, EM_SETSEL, len, len);
        SendMessageA(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line->c_str()));
      }
      delete line;
      return 0;
    }
    case WM_DESTROY:
      KillTimer(hwnd, kTimerStatus);
      osyn::Logger::instance().setSink(nullptr);
      if (g_engine) { g_engine->stop(); delete g_engine; g_engine = nullptr; }
      g_log = nullptr;
      g_main = nullptr;
      PostQuitMessage(0);
      return 0;
    default: break;
  }
  return DefWindowProcA(hwnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  (void)hInstance;
  // Declare DPI awareness BEFORE creating windows so screen metrics and WH_MOUSE_LL match.
  SetProcessDPIAware();

  INITCOMMONCONTROLSEX icc{};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_LISTVIEW_CLASSES;
  InitCommonControlsEx(&icc);

  // Create clean native Win7 UI font (Segoe UI) and monospace log font (Consolas/Courier).
  NONCLIENTMETRICSA ncm{};
  ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
    g_uiFont = CreateFontIndirectA(&ncm.lfMessageFont);
  }
  if (!g_uiFont) g_uiFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  g_monoFont = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");

  char home[MAX_PATH] = {};
  if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) == 0)
    GetEnvironmentVariableA("HOME", home, sizeof(home));
  g_configPath = home[0] ? (std::string(home) + "\\.open-synergy.conf") : ".open-synergy.conf";

  g_cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded;
    std::string err;
    if (osyn::loadConfig(g_configPath, loaded, err)) g_cfg = loaded;
  }
  // Initialize host screen size from real Windows display dimensions while preserving adjacency.
  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    if (const osyn::ScreenRect* h = g_cfg.hostScreen()) {
      osyn::updateScreenSizePreserveAdjacency(g_cfg.screens, h->name, sc->width(), sc->height());
    }
  }

  WNDCLASSEXA wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = mainProc;
  wc.hInstance = GetModuleHandleA(nullptr);
  wc.lpszClassName = "OpenSynergyMain";
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
  if (!RegisterClassExA(&wc)) return 1;

  g_main = CreateWindowExA(0, "OpenSynergyMain", "OpenSynergy",
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                           CW_USEDEFAULT, CW_USEDEFAULT, 812, 660, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
  if (!g_main) return 1;

  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);

  auto ips = osyn::localIPv4Addresses();
  std::string ipList;
  for (size_t i = 0; i < ips.size(); ++i) { if (i) ipList += ", "; ipList += ips[i]; }
  appendLog("OpenSynergy ready. Local LAN IP: " + (ipList.empty() ? std::string("(none detected)") : ipList));
  appendLog("Server: add client name matching Client's 'This PC name', drag to snap edge (green line), click Start.");
  appendLog("Client: set Role=Client, set Server IP to the Server's LAN IP, click Start.");

  MSG msg{};
  while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageA(&msg);
  }
  if (g_monoFont) DeleteObject(g_monoFont);
  if (g_uiFont && g_uiFont != reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT))) DeleteObject(g_uiFont);
  return 0;
}
