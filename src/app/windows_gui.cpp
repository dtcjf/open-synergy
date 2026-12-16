// OpenSynergy Windows GUI (Win32/GDI Unicode, Windows 7 SP1 x86 compatible).
// Uses only APIs available on Windows 7 SP1 (no Win8/10+ APIs).
// Features: resizable layout, clear Server/Client workspaces, live LAN IP copy,
// interactive snapping layout canvas with quick placement, tooltips, inline guides, and Help window.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include "Config.h"
#include "Engine.h"
#include "GuiHelpText.h"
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

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::wstring utf8ToWide(const char* s) {
  return s ? utf8ToWide(std::string(s)) : L"";
}

std::string wideToUtf8(const std::wstring& w) {
  if (w.empty()) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  if (need <= 0) return "";
  std::string out(size_t(need), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &out[0], need, nullptr, nullptr);
  return out;
}

std::wstring toCrLf(const std::wstring& s) {
  std::wstring out;
  out.reserve(s.size() + 64);
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == L'\n' && (i == 0 || s[i - 1] != L'\r')) out.push_back(L'\r');
    out.push_back(s[i]);
  }
  return out;
}

std::string trimStr(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

std::string getTextUtf8(HWND h) {
  int len = GetWindowTextLengthW(h);
  if (len <= 0) return "";
  std::wstring w(size_t(len) + 1, L'\0');
  int got = GetWindowTextW(h, &w[0], len + 1);
  w.resize(size_t(std::max(0, got)));
  return trimStr(wideToUtf8(w));
}

void setTextW(HWND h, const std::wstring& s) {
  if (h) SetWindowTextW(h, s.c_str());
}

void setTextUtf8(HWND h, const std::string& s) {
  setTextW(h, utf8ToWide(s));
}

void copyTextToClipboard(HWND owner, const std::wstring& text) {
  if (!OpenClipboard(owner)) return;
  EmptyClipboard();
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (mem) {
    void* dst = GlobalLock(mem);
    if (dst) {
      std::memcpy(dst, text.c_str(), bytes);
      GlobalUnlock(mem);
      SetClipboardData(CF_UNICODETEXT, mem);
    } else {
      GlobalFree(mem);
    }
  }
  CloseClipboard();
}

// ---- Global UI handles & state ----
HWND g_main = nullptr, g_helpWin = nullptr, g_tooltip = nullptr;
HFONT g_uiFont = nullptr, g_boldFont = nullptr, g_smallFont = nullptr, g_monoFont = nullptr;

// Header
HWND g_headerGrp = nullptr, g_status = nullptr, g_ipInfo = nullptr,
     g_copyIpBtn = nullptr, g_refreshIpBtn = nullptr,
     g_startBtn = nullptr, g_saveBtn = nullptr, g_helpBtn = nullptr;
COLORREF g_statusColor = RGB(96, 96, 96);

// Section 1: Role & Config
HWND g_cfgGrp = nullptr, g_roleServer = nullptr, g_roleClient = nullptr, g_roleDesc = nullptr,
     g_nameLbl = nullptr, g_name = nullptr, g_portLbl = nullptr, g_port = nullptr,
     g_serverLbl = nullptr, g_serverHost = nullptr, g_backendLbl = nullptr, g_backend = nullptr;

// Section 2A: Server workspace
HWND g_srvGrp = nullptr, g_srvSummary = nullptr, g_srvHint = nullptr, g_layout = nullptr,
     g_addLbl = nullptr, g_newName = nullptr, g_newIpLbl = nullptr, g_newIp = nullptr, g_addBtn = nullptr,
     g_quickLbl = nullptr, g_placeLeftBtn = nullptr, g_placeRightBtn = nullptr,
     g_placeTopBtn = nullptr, g_placeBottomBtn = nullptr, g_removeBtn = nullptr,
     g_list = nullptr;

// Section 2B: Client workspace
HWND g_cliGrp = nullptr, g_cliTarget = nullptr, g_cliIdentity = nullptr,
     g_cliScreen = nullptr, g_cliConn = nullptr, g_cliGuide = nullptr;
COLORREF g_cliConnColor = RGB(96, 96, 96);

// Section 3: Logs
HWND g_logGrp = nullptr, g_logHint = nullptr, g_copyLogBtn = nullptr, g_clearLogBtn = nullptr,
     g_log = nullptr;

// Help window child controls
HWND g_helpEdit = nullptr, g_helpCloseBtn = nullptr;

osyn::AppConfig g_cfg;
osyn::Engine* g_engine = nullptr;
std::set<std::string> g_connectedNames;
std::string g_activeScreen;
std::string g_configPath;
std::string g_configPathDisplay;
std::string g_primaryLanIp;
std::string g_allLanIps;
int g_localScreenW = 1920, g_localScreenH = 1080;
int g_selectedIndex = -1;
bool g_syncingUI = false;

const UINT_PTR kTimerStatus = 1;
const UINT kMsgLog = WM_USER + 100;

enum {
  kIdRoleServer = 100, kIdRoleClient, kIdName, kIdPort, kIdServerHost, kIdBackend,
  kIdStart, kIdSave, kIdHelp, kIdCopyIp, kIdRefreshIp,
  kIdAdd, kIdRemove, kIdNewName, kIdNewIp, kIdList,
  kIdPlaceLeft, kIdPlaceRight, kIdPlaceTop, kIdPlaceBottom,
  kIdLog, kIdCopyLog, kIdClearLog, kIdHelpClose
};

void applyFont(HWND h, HFONT f) {
  if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
}

void addTooltip(HWND target, const char* utf8Text) {
  if (!g_tooltip || !target || !utf8Text) return;
  std::wstring w = utf8ToWide(utf8Text);
  TOOLINFOW ti{};
  ti.cbSize = sizeof(ti);
  ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
  ti.hwnd = g_main;
  ti.uId = reinterpret_cast<UINT_PTR>(target);
  ti.lpszText = const_cast<LPWSTR>(w.c_str());
  SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

void setCueBanner(HWND edit, const char* utf8Text) {
  if (!edit || !utf8Text) return;
  std::wstring w = utf8ToWide(utf8Text);
  SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(w.c_str()));
}

void appendLog(const std::string& line) {
  if (!g_main || !g_log) return;
  std::wstring* copy = new std::wstring(utf8ToWide(line) + L"\r\n");
  if (!PostMessageW(g_main, kMsgLog, reinterpret_cast<WPARAM>(copy), 0)) {
    delete copy;
  }
}

void setStatusText(const std::string& text, COLORREF col) {
  g_statusColor = col;
  setTextUtf8(g_status, text);
  if (g_status) InvalidateRect(g_status, nullptr, TRUE);
}

bool isClientSelectedRole() {
  return SendMessageW(g_roleClient, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void refreshLanIps(bool logResult) {
  auto ips = osyn::localIPv4Addresses();
  g_primaryLanIp = ips.empty() ? "" : ips[0];
  g_allLanIps.clear();
  for (size_t i = 0; i < ips.size(); ++i) {
    if (i) g_allLanIps += " / ";
    g_allLanIps += ips[i];
  }
  if (g_allLanIps.empty()) {
    setTextUtf8(g_ipInfo, u8"本机局域网 IP：未检测到（请确认已连接局域网）");
    EnableWindow(g_copyIpBtn, FALSE);
  } else {
    setTextUtf8(g_ipInfo, std::string(u8"本机局域网 IP：") + g_allLanIps +
                          u8"（主机模式下将此 IP 填入被控机）");
    EnableWindow(g_copyIpBtn, TRUE);
  }
  if (logResult) {
    appendLog(std::string(u8"已刷新本机局域网 IP：") +
              (g_allLanIps.empty() ? std::string(u8"未检测到") : g_allLanIps));
  }
}

void updateServerSummary() {
  size_t total = g_cfg.screens.size();
  size_t online = g_connectedNames.size();
  std::string focus = u8"未启动";
  if (g_engine && g_cfg.role == osyn::Role::Server) {
    focus = g_activeScreen.empty() ? (std::string(u8"本机 (") + g_cfg.name + ")") : g_activeScreen;
  }
  char buf[256];
  std::snprintf(buf, sizeof(buf), u8"共 %u 台屏幕 · 在线被控机 %u 台 · 当前焦点：%s",
                unsigned(total), unsigned(online), focus.c_str());
  setTextUtf8(g_srvSummary, buf);
}

void updateServerActionButtons() {
  bool isServer = !isClientSelectedRole();
  bool validClient = isServer && g_selectedIndex >= 0 &&
                     g_selectedIndex < int(g_cfg.screens.size()) &&
                     !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_placeLeftBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeRightBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeTopBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeBottomBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_removeBtn, validClient ? TRUE : FALSE);
}

void updateClientSummaryCard() {
  std::string host = getTextUtf8(g_serverHost);
  if (host.empty()) host = u8"未填写";
  int port = std::atoi(getTextUtf8(g_port).c_str());
  if (port <= 0 || port > 65535) port = 24800;
  std::string myName = getTextUtf8(g_name);
  if (myName.empty()) myName = "WinPC";

  setTextUtf8(g_cliTarget, std::string(u8"目标主机地址：") + host + " : " + std::to_string(port));
  setTextUtf8(g_cliIdentity, std::string(u8"本机识别名称：") + myName +
                             u8"（须与主机屏幕列表中填写的名称完全一致）");
  setTextUtf8(g_cliScreen, std::string(u8"本机屏幕分辨率：") + std::to_string(g_localScreenW) +
                           " x " + std::to_string(g_localScreenH) +
                           u8"（握手后自动上报给主机并同步画布尺寸）");
  if (!g_engine || g_cfg.role != osyn::Role::Client) {
    g_cliConnColor = RGB(96, 96, 96);
    setTextUtf8(g_cliConn, u8"连接状态：未启动（填写上方「主机 IP」后点击右上角「启动共享」）");
  } else if (g_engine->connected()) {
    g_cliConnColor = RGB(22, 130, 62);
    setTextUtf8(g_cliConn, std::string(u8"连接状态：● 已连接到主机 ") + g_cfg.serverHost +
                           ":" + std::to_string(g_cfg.serverPort) + u8"，等待主机移入鼠标");
  } else {
    g_cliConnColor = RGB(196, 108, 12);
    setTextUtf8(g_cliConn, std::string(u8"连接状态：● 正在连接主机 ") + g_cfg.serverHost +
                           ":" + std::to_string(g_cfg.serverPort) + u8"（断线自动重连）...");
  }
  if (g_cliConn) InvalidateRect(g_cliConn, nullptr, TRUE);
}

void refreshList() {
  if (!g_list) return;
  SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
  for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
    const auto& s = g_cfg.screens[i];
    bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
    bool isActive = g_engine && g_cfg.role == osyn::Role::Server &&
                    ((s.isHost && g_activeScreen.empty()) ||
                     (!s.isHost && g_activeScreen == s.name));
    std::string st;
    if (s.isHost) st = isActive ? u8"主机 · ▶ 控制中" : u8"主机(本机)";
    else if (online) st = isActive ? u8"● 已连接 · ▶ 控制中" : u8"● 已连接";
    else st = u8"○ 等待连接";

    std::string note = s.ip.empty() ? (s.isHost ? g_primaryLanIp : "-") : s.ip;
    char buf[384];
    std::snprintf(buf, sizeof(buf), "%s%s   |   %s   |   (%d, %d)   |   %dx%d   |   %s",
                  s.isHost ? u8"★ " : "   ", s.name.c_str(), st.c_str(),
                  s.x, s.y, s.w, s.h, note.c_str());
    std::wstring wline = utf8ToWide(buf);
    SendMessageW(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wline.c_str()));
  }
  if (g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size())) {
    SendMessageW(g_list, LB_SETCURSEL, WPARAM(g_selectedIndex), 0);
  }
  updateServerSummary();
  updateServerActionButtons();
  if (g_layout) InvalidateRect(g_layout, nullptr, FALSE);
}

void showGroup(HWND const* ctrls, size_t count, bool visible) {
  int cmd = visible ? SW_SHOW : SW_HIDE;
  for (size_t i = 0; i < count; ++i) {
    if (ctrls[i]) ShowWindow(ctrls[i], cmd);
  }
}

void updateRoleAndStateControls() {
  bool isClient = isClientSelectedRole();
  bool running = (g_engine != nullptr);

  EnableWindow(g_roleServer, running ? FALSE : TRUE);
  EnableWindow(g_roleClient, running ? FALSE : TRUE);
  EnableWindow(g_name, running ? FALSE : TRUE);
  EnableWindow(g_port, running ? FALSE : TRUE);
  EnableWindow(g_backend, running ? FALSE : TRUE);
  EnableWindow(g_serverHost, (!running && isClient) ? TRUE : FALSE);

  if (running) {
    setTextUtf8(g_roleDesc, osyn::ui::kRoleRunningLockHint);
  } else {
    setTextUtf8(g_roleDesc, isClient ? osyn::ui::kRoleClientDesc : osyn::ui::kRoleServerDesc);
  }

  HWND srvCtrls[] = {
    g_srvGrp, g_srvSummary, g_srvHint, g_layout,
    g_addLbl, g_newName, g_newIpLbl, g_newIp, g_addBtn,
    g_quickLbl, g_placeLeftBtn, g_placeRightBtn, g_placeTopBtn, g_placeBottomBtn, g_removeBtn,
    g_list
  };
  HWND cliCtrls[] = {
    g_cliGrp, g_cliTarget, g_cliIdentity, g_cliScreen, g_cliConn, g_cliGuide
  };
  showGroup(srvCtrls, sizeof(srvCtrls) / sizeof(srvCtrls[0]), !isClient);
  showGroup(cliCtrls, sizeof(cliCtrls) / sizeof(cliCtrls[0]), isClient);
  if (g_main) InvalidateRect(g_main, nullptr, TRUE);

  if (isClient) {
    updateClientSummaryCard();
  } else {
    updateServerSummary();
    updateServerActionButtons();
  }
}

void applyUIToConfig() {
  g_cfg.role = isClientSelectedRole() ? osyn::Role::Client : osyn::Role::Server;
  g_cfg.name = getTextUtf8(g_name);
  if (g_cfg.name.empty()) {
    g_cfg.name = "WinPC";
    g_syncingUI = true;
    setTextUtf8(g_name, g_cfg.name);
    g_syncingUI = false;
  }
  g_cfg.port = std::atoi(getTextUtf8(g_port).c_str());
  if (g_cfg.port <= 0 || g_cfg.port > 65535) {
    g_cfg.port = 24800;
    g_syncingUI = true;
    setTextUtf8(g_port, "24800");
    g_syncingUI = false;
  }
  g_cfg.serverPort = g_cfg.port;
  g_cfg.serverHost = getTextUtf8(g_serverHost);
  if (g_cfg.serverHost.empty()) g_cfg.serverHost = "127.0.0.1";
  g_cfg.backend = (SendMessageW(g_backend, CB_GETCURSEL, 0, 0) == 1) ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;
}

void refreshUIFromConfig() {
  g_syncingUI = true;
  SendMessageW(g_roleServer, BM_SETCHECK, g_cfg.role == osyn::Role::Server ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_roleClient, BM_SETCHECK, g_cfg.role == osyn::Role::Client ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_name, g_cfg.name);
  int displayPort = (g_cfg.role == osyn::Role::Client) ? g_cfg.serverPort : g_cfg.port;
  setTextUtf8(g_port, std::to_string(displayPort));
  setTextUtf8(g_serverHost, g_cfg.serverHost);
  SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
  g_syncingUI = false;
  updateRoleAndStateControls();
  refreshList();
}

void updateStatusDisplay() {
  if (!g_engine) return;
  char buf[256];
  if (g_cfg.role == osyn::Role::Server) {
    auto clients = g_engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    std::string act = g_engine->activeScreen();
    bool changed = (connSet != g_connectedNames) || (act != g_activeScreen);
    g_connectedNames = std::move(connSet);
    g_activeScreen = act;

    if (!g_engine->captureActive() && g_cfg.backend == osyn::Backend::Real) {
      std::snprintf(buf, sizeof(buf), u8"● 主机运行异常（端口 %d）：键鼠钩子失败，请右键以「管理员身份」运行",
                    g_engine->boundPort());
      setStatusText(buf, RGB(196, 36, 36));
    } else {
      std::snprintf(buf, sizeof(buf), u8"● 主机运行中 · 端口 %d · 已连接 %u 台 · 当前控制：%s",
                    g_engine->boundPort(), unsigned(clients.size()),
                    act.empty() ? u8"本机" : act.c_str());
      setStatusText(buf, RGB(22, 130, 62));
    }
    if (changed) refreshList();
    else updateServerSummary();
  } else {
    if (g_engine->connected()) {
      std::snprintf(buf, sizeof(buf), u8"● 已连接到主机 %s:%d",
                    g_cfg.serverHost.c_str(), g_cfg.serverPort);
      setStatusText(buf, RGB(22, 130, 62));
    } else {
      std::snprintf(buf, sizeof(buf), u8"● 正在连接主机 %s:%d（断线自动重连）...",
                    g_cfg.serverHost.c_str(), g_cfg.serverPort);
      setStatusText(buf, RGB(196, 108, 12));
    }
    updateClientSummaryCard();
  }
}

void startStop() {
  if (g_engine) {
    g_engine->stop();
    delete g_engine;
    g_engine = nullptr;
    g_connectedNames.clear();
    g_activeScreen.clear();
    setTextUtf8(g_startBtn, u8"启动共享");
    setStatusText(u8"● 未启动（点击右侧「启动共享」开始运行）", RGB(96, 96, 96));
    updateRoleAndStateControls();
    refreshList();
    appendLog(u8"已停止键鼠共享服务。");
    return;
  }
  applyUIToConfig();
  if (g_cfg.role == osyn::Role::Client && (g_cfg.serverHost.empty() || g_cfg.serverHost == "0.0.0.0")) {
    appendLog(u8"启动失败：请先填写有效的主机局域网 IP。");
    return;
  }
  g_engine = new osyn::Engine(g_cfg);
  if (!g_engine->start()) {
    setStatusText(u8"● 启动失败（请查看下方运行日志）", RGB(196, 36, 36));
    delete g_engine;
    g_engine = nullptr;
    updateRoleAndStateControls();
    return;
  }
  g_cfg.screens = g_engine->screensSnapshot();
  setTextUtf8(g_startBtn, u8"停止共享");
  updateRoleAndStateControls();
  refreshList();
  updateStatusDisplay();
}

void placeSelectedClient(osyn::Direction dir) {
  if (g_selectedIndex < 0 || g_selectedIndex >= int(g_cfg.screens.size())) return;
  if (g_cfg.screens[size_t(g_selectedIndex)].isHost) return;
  const osyn::ScreenRect* h = g_cfg.hostScreen();
  if (!h) return;
  osyn::ScreenRect hostCopy = *h;
  osyn::ScreenRect& s = g_cfg.screens[size_t(g_selectedIndex)];
  switch (dir) {
    case osyn::Direction::Left:
      s.x = hostCopy.x - s.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case osyn::Direction::Right:
      s.x = hostCopy.x + hostCopy.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case osyn::Direction::Up:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y - s.h;
      break;
    case osyn::Direction::Down:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y + hostCopy.h;
      break;
    default: return;
  }
  osyn::snapScreenToNeighbors(g_cfg.screens, size_t(g_selectedIndex), 60, true);
  if (g_engine && g_cfg.role == osyn::Role::Server) {
    g_engine->updateScreens(g_cfg.screens);
  }
  refreshList();
}

HWND mkGroup(HWND parent, const char* title) {
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(),
                           WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                           0, 0, 100, 100, parent, nullptr, nullptr, nullptr);
  applyFont(h, g_boldFont ? g_boldFont : g_uiFont);
  return h;
}

HWND mkButton(HWND parent, int id, const char* title, const char* tip = nullptr) {
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                           0, 0, 80, 24, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  if (tip) addTooltip(h, tip);
  return h;
}

HWND mkRadio(HWND parent, int id, const char* title, bool firstInGroup, const char* tip = nullptr) {
  DWORD st = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | (firstInGroup ? WS_GROUP : 0);
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(), st,
                           0, 0, 180, 22, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  if (tip) addTooltip(h, tip);
  return h;
}

HWND mkEdit(HWND parent, int id, const char* text, DWORD extraStyle = 0, const char* tip = nullptr) {
  HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                           0, 0, 100, 22, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  if (tip) addTooltip(h, tip);
  return h;
}

HWND mkLabel(HWND parent, const char* text, HFONT font = nullptr, DWORD extraStyle = 0) {
  HWND h = CreateWindowExW(0, L"STATIC", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS | extraStyle,
                           0, 0, 100, 18, parent, nullptr, nullptr, nullptr);
  applyFont(h, font ? font : g_uiFont);
  return h;
}

// ---- Help window ----
LRESULT CALLBACK helpProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      std::wstring full = toCrLf(utf8ToWide(osyn::ui::kFullHelpBody)) +
                          L"\r\n\r\n" + utf8ToWide(u8"当前配置文件路径：") + utf8ToWide(g_configPathDisplay);
      g_helpEdit = CreateWindowExW(
          WS_EX_CLIENTEDGE, L"EDIT", full.c_str(),
          WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
          12, 12, 620, 440, hwnd, nullptr, nullptr, nullptr);
      applyFont(g_helpEdit, g_uiFont);
      g_helpCloseBtn = CreateWindowExW(
          0, L"BUTTON", utf8ToWide(u8"我知道了").c_str(),
          WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
          542, 462, 90, 28, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdHelpClose)), nullptr, nullptr);
      applyFont(g_helpCloseBtn, g_uiFont);
      return 0;
    }
    case WM_SIZE: {
      int cw = LOWORD(lParam), ch = HIWORD(lParam);
      if (g_helpEdit) MoveWindow(g_helpEdit, 12, 12, std::max(100, cw - 24), std::max(80, ch - 62), TRUE);
      if (g_helpCloseBtn) MoveWindow(g_helpCloseBtn, std::max(12, cw - 102), std::max(12, ch - 38), 90, 28, TRUE);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(wParam) == kIdHelpClose) {
        DestroyWindow(hwnd);
        return 0;
      }
      break;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      g_helpWin = nullptr;
      g_helpEdit = nullptr;
      g_helpCloseBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showHelpWindow() {
  if (g_helpWin && IsWindow(g_helpWin)) {
    ShowWindow(g_helpWin, SW_RESTORE);
    SetForegroundWindow(g_helpWin);
    return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = helpProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyHelpWin";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    reg = true;
  }
  g_helpWin = CreateWindowExW(
      0, L"OpenSynergyHelpWin", utf8ToWide(osyn::ui::kFullHelpTitle).c_str(),
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT, CW_USEDEFAULT, 680, 560, g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ---- Layout canvas ----
int g_dragIndex = -1;
POINT g_lastPt = {};
double g_dragScale = 1.0;
int g_dragOx = 0, g_dragOy = 0;
const int kLegendHeight = 24;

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
    if (g_cfg.screens.size() == 1) {
      const auto& h = g_cfg.screens[0];
      maxX = std::max(maxX, double(h.x + h.w + std::max(1000, h.w)));
    }
  }
  double spanW = std::max(100.0, maxX - minX);
  double spanH = std::max(100.0, maxY - minY);
  minX -= spanW * 0.08; maxX += spanW * 0.08;
  minY -= spanH * 0.10; maxY += spanH * 0.10;

  double pad = 14.0;
  double availW = std::max(20.0, double(rc.right - rc.left) - pad * 2);
  double availH = std::max(20.0, double(rc.bottom - rc.top - kLegendHeight) - pad * 2);
  double sx = availW / (maxX - minX);
  double sy = availH / (maxY - minY);
  scale = std::max(1e-4, std::min(sx, sy));
  double usedW = (maxX - minX) * scale;
  double usedH = (maxY - minY) * scale;
  double extraX = (availW - usedW) * 0.5 / scale;
  double extraY = (availH - usedH) * 0.5 / scale;
  ox = int(std::lround(minX - extraX));
  oy = int(std::lround(minY - extraY));
}

LRESULT CALLBACK layoutProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      int cw = std::max(1, int(rc.right - rc.left));
      int ch = std::max(1, int(rc.bottom - rc.top));
      int canvasH = std::max(1, ch - kLegendHeight);

      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw, ch);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      HBRUSH bg = CreateSolidBrush(RGB(31, 36, 44));
      FillRect(dc, &rc, bg);
      DeleteObject(bg);

      // Subtle reference grid
      HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(41, 47, 57));
      HPEN oldGridPen = reinterpret_cast<HPEN>(SelectObject(dc, gridPen));
      for (int gx = 24; gx < cw; gx += 24) { MoveToEx(dc, gx, 0, nullptr); LineTo(dc, gx, canvasH); }
      for (int gy = 24; gy < canvasH; gy += 24) { MoveToEx(dc, 0, gy, nullptr); LineTo(dc, cw, gy); }
      SelectObject(dc, oldGridPen);
      DeleteObject(gridPen);

      double scale; int ox, oy;
      if (g_dragIndex >= 0 && g_dragScale > 0) {
        scale = g_dragScale; ox = g_dragOx; oy = g_dragOy;
      } else {
        computeTransform(hwnd, scale, ox, oy);
      }

      HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
      SetBkMode(dc, TRANSPARENT);

      // Empty-state onboarding ghost box when only host screen exists.
      if (g_cfg.screens.size() == 1) {
        const auto& h = g_cfg.screens[0];
        int gx = 14 + int((h.x + h.w + 40 - ox) * scale);
        int gy = 14 + int((h.y - oy) * scale);
        int gw = std::max(72, int(h.w * scale));
        int gh = std::max(44, int(h.h * scale));
        HBRUSH gbr = CreateSolidBrush(RGB(39, 45, 55));
        HPEN gpen = CreatePen(PS_DASH, 1, RGB(150, 162, 178));
        HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, gbr));
        HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, gpen));
        Rectangle(dc, gx, gy, gx + gw, gy + gh);
        SelectObject(dc, op); DeleteObject(gpen);
        SelectObject(dc, ob); DeleteObject(gbr);

        RECT gr = {gx + 6, gy + 8, gx + gw - 6, gy + gh - 6};
        SetTextColor(dc, RGB(195, 205, 218));
        std::wstring tip = utf8ToWide(u8"在下方添加被控机\n可拖至主机左/右/上/下侧");
        DrawTextW(dc, tip.c_str(), int(tip.size()), &gr, DT_CENTER | DT_WORDBREAK);
      }

      for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
        auto& s = g_cfg.screens[i];
        bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
        bool isActive = g_engine && g_cfg.role == osyn::Role::Server &&
                        ((s.isHost && g_activeScreen.empty()) ||
                         (!s.isHost && g_activeScreen == s.name));
        bool isSelected = (int(i) == g_selectedIndex);
        bool isDragging = (int(i) == g_dragIndex);

        int x = 14 + int((s.x - ox) * scale);
        int y = 14 + int((s.y - oy) * scale);
        int w = std::max(24, int(s.w * scale));
        int h = std::max(24, int(s.h * scale));
        COLORREF fillCol = s.isHost ? RGB(43, 108, 176)
                                    : (online ? RGB(46, 143, 89) : RGB(84, 99, 112));
        COLORREF borderCol = isActive ? RGB(250, 191, 61)
                                      : ((isDragging || isSelected) ? RGB(148, 214, 255) : RGB(215, 224, 232));
        int penW = isActive ? 3 : ((isDragging || isSelected) ? 2 : 1);

        HBRUSH br = CreateSolidBrush(fillCol);
        HBRUSH oldBr = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, penW, borderCol);
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        RoundRect(dc, x, y, x + w, y + h, 6, 6);
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, oldBr); DeleteObject(br);

        int saved = SaveDC(dc);
        IntersectClipRect(dc, x + 2, y + 2, x + w - 2, y + h - 2);

        SetTextColor(dc, RGB(255, 255, 255));
        if (g_boldFont) SelectObject(dc, g_boldFont);
        std::wstring title = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
        RECT tr = {x + 7, y + 5, x + w - 7, y + 24};
        DrawTextW(dc, title.c_str(), int(title.size()), &tr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (g_smallFont) SelectObject(dc, g_smallFont);
        if (h >= 38) {
          std::string st = s.isHost ? u8"主机" : (online ? u8"● 在线" : u8"○ 离线");
          char subBuf[96];
          std::snprintf(subBuf, sizeof(subBuf), "%s  ·  %dx%d", st.c_str(), s.w, s.h);
          std::wstring sub = utf8ToWide(subBuf);
          SetTextColor(dc, RGB(232, 238, 244));
          RECT sr = {x + 7, y + 23, x + w - 7, y + 40};
          DrawTextW(dc, sub.c_str(), int(sub.size()), &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (h >= 56 && !s.ip.empty()) {
          std::wstring note = utf8ToWide(std::string(u8"备注：") + s.ip);
          RECT nr = {x + 7, y + 39, x + w - 7, y + 55};
          DrawTextW(dc, note.c_str(), int(note.size()), &nr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (isActive && w >= 66 && h >= 36) {
          RECT pr = {x + w - 62, y + h - 22, x + w - 6, y + h - 5};
          HBRUSH pb = CreateSolidBrush(RGB(250, 198, 70));
          FillRect(dc, &pr, pb);
          DeleteObject(pb);
          SetTextColor(dc, RGB(30, 24, 6));
          std::wstring badge = utf8ToWide(u8"▶ 控制中");
          DrawTextW(dc, badge.c_str(), int(badge.size()), &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        RestoreDC(dc, saved);
      }

      // Highlight touching shared edges in bright green + crossing icon badge.
      auto edges = osyn::sharedEdges(g_cfg.screens);
      if (!edges.empty()) {
        HPEN edgePen = CreatePen(PS_SOLID, 4, RGB(71, 245, 122));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, edgePen));
        for (auto& e : edges) {
          int x1 = 14 + int((e.x1 - ox) * scale);
          int y1 = 14 + int((e.y1 - oy) * scale);
          int x2 = 14 + int((e.x2 - ox) * scale);
          int y2 = 14 + int((e.y2 - oy) * scale);
          MoveToEx(dc, x1, y1, nullptr);
          LineTo(dc, x2, y2);

          int mx = (x1 + x2) / 2;
          int my = (y1 + y2) / 2;
          RECT br = {mx - 9, my - 8, mx + 9, my + 8};
          HBRUSH bbr = CreateSolidBrush(RGB(82, 248, 128));
          FillRect(dc, &br, bbr);
          DeleteObject(bbr);
          SetTextColor(dc, RGB(12, 42, 20));
          std::wstring sym = (std::abs(x1 - x2) <= 1) ? L"\x21C4" : L"\x21C5";
          DrawTextW(dc, sym.c_str(), int(sym.size()), &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(dc, oldPen);
        DeleteObject(edgePen);
      }

      // Bottom legend bar
      RECT legRc = {0, canvasH, cw, ch};
      HBRUSH legBg = CreateSolidBrush(RGB(23, 26, 33));
      FillRect(dc, &legRc, legBg);
      DeleteObject(legBg);
      HPEN sepPen = CreatePen(PS_SOLID, 1, RGB(52, 58, 70));
      HPEN oldSep = reinterpret_cast<HPEN>(SelectObject(dc, sepPen));
      MoveToEx(dc, 0, canvasH, nullptr); LineTo(dc, cw, canvasH);
      SelectObject(dc, oldSep); DeleteObject(sepPen);

      if (g_smallFont) SelectObject(dc, g_smallFont);
      int lx = 10;
      int ly = canvasH + 5;
      auto drawSwatch = [&](COLORREF col, const char* txt, bool isLine) {
        HBRUSH sb = CreateSolidBrush(col);
        RECT sr = isLine ? RECT{lx, ly + 5, lx + 14, ly + 8}
                         : RECT{lx, ly + 2, lx + 10, ly + 12};
        FillRect(dc, &sr, sb);
        DeleteObject(sb);
        lx += isLine ? 18 : 14;
        std::wstring wt = utf8ToWide(txt);
        SetTextColor(dc, RGB(212, 218, 226));
        SIZE sz{};
        GetTextExtentPoint32W(dc, wt.c_str(), int(wt.size()), &sz);
        TextOutW(dc, lx, ly, wt.c_str(), int(wt.size()));
        lx += sz.cx + 14;
      };
      drawSwatch(RGB(43, 108, 176), u8"★ 主机", false);
      drawSwatch(RGB(46, 143, 89), u8"● 在线被控机", false);
      drawSwatch(RGB(84, 99, 112), u8"○ 离线被控机", false);
      drawSwatch(RGB(71, 245, 122), u8"可穿越边缘", true);
      drawSwatch(RGB(250, 191, 61), u8"▶ 当前控制中", false);

      if (oldFont) SelectObject(dc, oldFont);
      BitBlt(screenDc, 0, 0, cw, ch, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp);
      DeleteObject(bmp);
      DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_LBUTTONDOWN: {
      RECT rc{};
      GetClientRect(hwnd, &rc);
      if (GET_Y_LPARAM(lParam) > (rc.bottom - rc.top - kLegendHeight)) return 0;
      computeTransform(hwnd, g_dragScale, g_dragOx, g_dragOy);
      if (g_dragScale <= 0) return 0;
      int lx = g_dragOx + int((GET_X_LPARAM(lParam) - 14) / g_dragScale);
      int ly = g_dragOy + int((GET_Y_LPARAM(lParam) - 14) / g_dragScale);
      g_dragIndex = -1;
      for (int i = int(g_cfg.screens.size()) - 1; i >= 0; --i) {
        auto& s = g_cfg.screens[size_t(i)];
        if (lx >= s.x && lx < s.x + s.w && ly >= s.y && ly < s.y + s.h) {
          g_dragIndex = i;
          g_selectedIndex = i;
          break;
        }
      }
      g_lastPt.x = GET_X_LPARAM(lParam);
      g_lastPt.y = GET_Y_LPARAM(lParam);
      SetCapture(hwnd);
      if (g_selectedIndex >= 0 && g_list) {
        SendMessageW(g_list, LB_SETCURSEL, WPARAM(g_selectedIndex), 0);
      }
      updateServerActionButtons();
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
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void relayout(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  int W = std::max(760, int(rc.right - rc.left));
  int H = std::max(600, int(rc.bottom - rc.top));
  int pad = 12;
  int cw = W - pad * 2;
  int y = pad;

  // 1. Header group
  int headerH = 72;
  MoveWindow(g_headerGrp, pad, y, cw, headerH, TRUE);
  {
    int btnH = 26;
    int helpW = 84, saveW = 84, startW = 96;
    int bx = pad + cw - 12 - helpW;
    MoveWindow(g_helpBtn, bx, y + 25, helpW, btnH, TRUE);
    bx -= 8 + saveW;
    MoveWindow(g_saveBtn, bx, y + 25, saveW, btnH, TRUE);
    bx -= 8 + startW;
    MoveWindow(g_startBtn, bx, y + 25, startW, btnH, TRUE);

    int leftW = std::max(200, bx - (pad + 12) - 10);
    MoveWindow(g_status, pad + 12, y + 18, leftW, 20, TRUE);
    int refW = 50, cpW = 68;
    int ipW = std::max(140, leftW - refW - cpW - 14);
    MoveWindow(g_ipInfo, pad + 12, y + 45, ipW, 18, TRUE);
    MoveWindow(g_copyIpBtn, pad + 12 + ipW + 4, y + 42, cpW, 22, TRUE);
    MoveWindow(g_refreshIpBtn, pad + 12 + ipW + 4 + cpW + 4, y + 42, refW, 22, TRUE);
  }
  y += headerH + 8;

  // 2. Config group
  int cfgH = 104;
  MoveWindow(g_cfgGrp, pad, y, cw, cfgH, TRUE);
  {
    MoveWindow(g_roleServer, pad + 14, y + 20, 235, 20, TRUE);
    MoveWindow(g_roleClient, pad + 258, y + 20, 235, 20, TRUE);
    MoveWindow(g_roleDesc, pad + 14, y + 44, cw - 28, 18, TRUE);

    int ry = y + 68;
    int x = pad + 14;
    MoveWindow(g_nameLbl, x, ry + 3, 56, 18, TRUE); x += 58;
    MoveWindow(g_name, x, ry, 126, 22, TRUE); x += 136;
    MoveWindow(g_portLbl, x, ry + 3, 34, 18, TRUE); x += 36;
    MoveWindow(g_port, x, ry, 58, 22, TRUE); x += 68;
    MoveWindow(g_serverLbl, x, ry + 3, 48, 18, TRUE); x += 50;
    int bLblW = 58, bCbW = 138;
    int srvW = std::max(110, (pad + cw - 14) - x - bLblW - bCbW - 14);
    MoveWindow(g_serverHost, x, ry, srvW, 22, TRUE); x += srvW + 10;
    MoveWindow(g_backendLbl, x, ry + 3, bLblW, 18, TRUE); x += bLblW + 2;
    MoveWindow(g_backend, x, ry - 1, bCbW, 120, TRUE);
  }
  y += cfgH + 8;

  // 3 & 4. Workspace + Logs
  int remH = std::max(260, H - y - pad - 8);
  int logH = std::max(126, std::min(188, int(remH * 0.28)));
  int workH = std::max(200, remH - logH);

  // Server workspace
  MoveWindow(g_srvGrp, pad, y, cw, workH, TRUE);
  {
    int sy = y + 20;
    MoveWindow(g_srvSummary, pad + 14, sy, cw - 28, 18, TRUE); sy += 20;
    MoveWindow(g_srvHint, pad + 14, sy, cw - 28, 18, TRUE); sy += 22;

    int toolH = 62;
    int innerRem = std::max(130, (y + workH - 10) - sy - toolH - 10);
    int canvasH = std::max(120, int(innerRem * 0.62));
    MoveWindow(g_layout, pad + 12, sy, cw - 24, canvasH, TRUE);
    sy += canvasH + 8;

    int addW = 88;
    int nameLblW = 82, ipLblW = 102;
    int fieldsW = std::max(150, cw - 24 - nameLblW - ipLblW - addW - 22);
    int nw = int(fieldsW * 0.52);
    int iw = fieldsW - nw;
    int ax = pad + 12;
    MoveWindow(g_addLbl, ax, sy + 3, nameLblW, 18, TRUE); ax += nameLblW + 2;
    MoveWindow(g_newName, ax, sy, nw, 22, TRUE); ax += nw + 8;
    MoveWindow(g_newIpLbl, ax, sy + 3, ipLblW, 18, TRUE); ax += ipLblW + 2;
    MoveWindow(g_newIp, ax, sy, iw, 22, TRUE);
    MoveWindow(g_addBtn, pad + cw - 12 - addW, sy - 1, addW, 24, TRUE);
    sy += 28;

    MoveWindow(g_quickLbl, pad + 12, sy + 4, 126, 18, TRUE);
    int qx = pad + 140;
    int qbW = 88;
    MoveWindow(g_placeLeftBtn, qx, sy, qbW, 23, TRUE); qx += qbW + 6;
    MoveWindow(g_placeRightBtn, qx, sy, qbW, 23, TRUE); qx += qbW + 6;
    MoveWindow(g_placeTopBtn, qx, sy, qbW, 23, TRUE); qx += qbW + 6;
    MoveWindow(g_placeBottomBtn, qx, sy, qbW, 23, TRUE);
    int rmW = 114;
    MoveWindow(g_removeBtn, pad + cw - 12 - rmW, sy, rmW, 23, TRUE);
    sy += 30;

    MoveWindow(g_list, pad + 12, sy, cw - 24, std::max(54, (y + workH - 10) - sy), TRUE);
  }

  // Client workspace
  MoveWindow(g_cliGrp, pad, y, cw, workH, TRUE);
  {
    int cy = y + 24;
    MoveWindow(g_cliTarget, pad + 16, cy, cw - 32, 19, TRUE); cy += 22;
    MoveWindow(g_cliIdentity, pad + 16, cy, cw - 32, 19, TRUE); cy += 22;
    MoveWindow(g_cliScreen, pad + 16, cy, cw - 32, 19, TRUE); cy += 22;
    MoveWindow(g_cliConn, pad + 16, cy, cw - 32, 20, TRUE); cy += 26;
    MoveWindow(g_cliGuide, pad + 14, cy, cw - 28, std::max(80, (y + workH - 12) - cy), TRUE);
  }

  y += workH + 8;

  // Log group
  MoveWindow(g_logGrp, pad, y, cw, logH, TRUE);
  {
    int clrW = 72, cpW = 72;
    MoveWindow(g_clearLogBtn, pad + cw - 12 - clrW, y + 16, clrW, 22, TRUE);
    MoveWindow(g_copyLogBtn, pad + cw - 12 - clrW - 6 - cpW, y + 16, cpW, 22, TRUE);
    MoveWindow(g_logHint, pad + 14, y + 19, std::max(120, cw - 28 - clrW - cpW - 14), 17, TRUE);
    MoveWindow(g_log, pad + 12, y + 42, cw - 24, std::max(50, logH - 52), TRUE);
  }
}

LRESULT CALLBACK mainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_main = hwnd;
      g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                  WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                  hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
      if (g_tooltip) {
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, 360);
        SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);
      }

      // Header
      g_headerGrp = mkGroup(hwnd, u8"服务状态与本机网络");
      g_status = mkLabel(hwnd, u8"● 未启动（点击右侧「启动共享」开始运行）", g_boldFont);
      g_ipInfo = mkLabel(hwnd, u8"本机局域网 IP：检测中...", g_smallFont);
      g_copyIpBtn = mkButton(hwnd, kIdCopyIp, u8"复制 IP", osyn::ui::kTooltipCopyIp);
      g_refreshIpBtn = mkButton(hwnd, kIdRefreshIp, u8"刷新", u8"重新检测本机局域网 IP");
      g_startBtn = mkButton(hwnd, kIdStart, u8"启动共享", u8"启动或停止 OpenSynergy 键鼠共享服务");
      g_saveBtn = mkButton(hwnd, kIdSave, u8"保存配置", osyn::ui::kTooltipSaveConfig);
      g_helpBtn = mkButton(hwnd, kIdHelp, u8"使用说明", u8"查看完整的配置步骤、功能说明与常见问题排查");

      // Section 1: Role & Config
      g_cfgGrp = mkGroup(hwnd, u8"① 角色与连接配置");
      g_roleServer = mkRadio(hwnd, kIdRoleServer, u8"主机 (Server) · 接物理键鼠", true, osyn::ui::kTooltipRole);
      g_roleClient = mkRadio(hwnd, kIdRoleClient, u8"被控机 (Client) · 接收控制", false, osyn::ui::kTooltipRole);
      g_roleDesc = mkLabel(hwnd, osyn::ui::kRoleServerDesc, g_smallFont);
      g_nameLbl = mkLabel(hwnd, u8"本机名称");
      g_name = mkEdit(hwnd, kIdName, "", 0, osyn::ui::kTooltipName);
      setCueBanner(g_name, u8"例如 WinPC");
      g_portLbl = mkLabel(hwnd, u8"端口");
      g_port = mkEdit(hwnd, kIdPort, "24800", 0, osyn::ui::kTooltipPort);
      g_serverLbl = mkLabel(hwnd, u8"主机 IP");
      g_serverHost = mkEdit(hwnd, kIdServerHost, "127.0.0.1", 0, osyn::ui::kTooltipServerHost);
      setCueBanner(g_serverHost, u8"例如 192.168.1.20");
      g_backendLbl = mkLabel(hwnd, u8"输入后端");
      g_backend = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  0, 0, 138, 120, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdBackend)), nullptr, nullptr);
      applyFont(g_backend, g_uiFont);
      {
        std::wstring b0 = utf8ToWide(u8"真实键鼠 (默认)");
        std::wstring b1 = utf8ToWide(u8"虚拟测试 (Null)");
        SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b0.c_str()));
        SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b1.c_str()));
        SendMessageW(g_backend, CB_SETCURSEL, 0, 0);
      }
      addTooltip(g_backend, osyn::ui::kTooltipBackend);

      // Section 2A: Server workspace
      g_srvGrp = mkGroup(hwnd, u8"② 屏幕布局与被控机管理");
      g_srvSummary = mkLabel(hwnd, "", g_smallFont);
      g_srvHint = mkLabel(hwnd, osyn::ui::kServerLayoutHint, g_smallFont);

      WNDCLASSEXW wc{};
      wc.cbSize = sizeof(wc);
      wc.lpfnWndProc = layoutProc;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpszClassName = L"OpenSynergyLayout";
      wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      RegisterClassExW(&wc);
      g_layout = CreateWindowExW(WS_EX_CLIENTEDGE, L"OpenSynergyLayout", L"", WS_CHILD | WS_VISIBLE,
                                 0, 0, 400, 160, hwnd, nullptr, nullptr, nullptr);
      addTooltip(g_layout, osyn::ui::kTooltipLayoutCanvas);

      g_addLbl = mkLabel(hwnd, u8"被控机名称：");
      g_newName = mkEdit(hwnd, kIdNewName, "", 0, u8"输入被控机端的「本机名称」（须完全一致，区分大小写）");
      setCueBanner(g_newName, u8"如 MacPC（须与被控机端一致）");
      g_newIpLbl = mkLabel(hwnd, u8"备注/IP(可选)：");
      g_newIp = mkEdit(hwnd, kIdNewIp, "", 0, u8"可选备注或 IP，仅作记录；实际连接按名称匹配");
      setCueBanner(g_newIp, u8"仅记录用，可留空");
      g_addBtn = mkButton(hwnd, kIdAdd, u8"添加 / 更新", u8"添加新的被控机，或更新同名被控机备注");

      g_quickLbl = mkLabel(hwnd, u8"选中屏幕快捷定位：", g_smallFont);
      g_placeLeftBtn = mkButton(hwnd, kIdPlaceLeft, u8"← 放主机左", osyn::ui::kTooltipQuickPlace);
      g_placeRightBtn = mkButton(hwnd, kIdPlaceRight, u8"→ 放主机右", osyn::ui::kTooltipQuickPlace);
      g_placeTopBtn = mkButton(hwnd, kIdPlaceTop, u8"↑ 放主机上", osyn::ui::kTooltipQuickPlace);
      g_placeBottomBtn = mkButton(hwnd, kIdPlaceBottom, u8"↓ 放主机下", osyn::ui::kTooltipQuickPlace);
      g_removeBtn = mkButton(hwnd, kIdRemove, u8"删除选中被控机", u8"移除当前选中的被控机屏幕（主机屏幕不可删除）");

      g_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
                               0, 0, 400, 80, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdList)), nullptr, nullptr);
      applyFont(g_list, g_uiFont);

      // Section 2B: Client workspace
      g_cliGrp = mkGroup(hwnd, u8"② 被控机状态与操作指南");
      g_cliTarget = mkLabel(hwnd, "", g_boldFont);
      g_cliIdentity = mkLabel(hwnd, "");
      g_cliScreen = mkLabel(hwnd, "", g_smallFont);
      g_cliConn = mkLabel(hwnd, "", g_boldFont);
      g_cliGuide = CreateWindowExW(
          WS_EX_CLIENTEDGE, L"EDIT", utf8ToWide(osyn::ui::kClientGuideStepsWin).c_str(),
          WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
          0, 0, 400, 140, hwnd, nullptr, nullptr, nullptr);
      applyFont(g_cliGuide, g_uiFont);

      // Section 3: Logs
      g_logGrp = mkGroup(hwnd, u8"③ 运行日志");
      g_logHint = mkLabel(hwnd, u8"记录连接握手、跨屏切换与异常排查信息（防防火墙拦截请放行主机 TCP 端口）", g_smallFont);
      g_copyLogBtn = mkButton(hwnd, kIdCopyLog, u8"复制日志", u8"复制全部运行日志到剪贴板");
      g_clearLogBtn = mkButton(hwnd, kIdClearLog, u8"清空日志", u8"清空当前显示的运行日志");
      g_log = mkEdit(hwnd, kIdLog, "", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      applyFont(g_log, g_monoFont ? g_monoFont : g_uiFont);
      SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);

      refreshLanIps(false);
      refreshUIFromConfig();
      relayout(hwnd);
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = 820;
      mm->ptMinTrackSize.y = 650;
      return 0;
    }
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) relayout(hwnd);
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, TRANSPARENT);
      if (ctrl == g_status) {
        SetTextColor(hdc, g_statusColor);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
      }
      if (ctrl == g_cliConn) {
        SetTextColor(hdc, g_cliConnColor);
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
      }
      if (ctrl == g_roleDesc || ctrl == g_srvHint || ctrl == g_logHint ||
          ctrl == g_ipInfo || ctrl == g_quickLbl || ctrl == g_cliScreen) {
        SetTextColor(hdc, RGB(88, 96, 106));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
      }
      break;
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
      if ((id == kIdRoleServer || id == kIdRoleClient) && code == BN_CLICKED) {
        updateRoleAndStateControls();
      } else if (id == kIdName && code == EN_CHANGE && !g_syncingUI && !g_engine) {
        std::string nm = getTextUtf8(g_name);
        if (!nm.empty()) {
          g_cfg.name = nm;
          if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = nm;
          refreshList();
        }
        updateClientSummaryCard();
      } else if ((id == kIdServerHost || id == kIdPort) && code == EN_CHANGE && !g_syncingUI) {
        updateClientSummaryCard();
      } else if (id == kIdStart && code == BN_CLICKED) {
        startStop();
      } else if (id == kIdSave && code == BN_CLICKED) {
        applyUIToConfig();
        std::string err;
        if (osyn::saveConfig(g_configPath, g_cfg, err)) {
          appendLog(std::string(u8"配置已保存到：") + g_configPathDisplay);
        } else {
          appendLog(std::string(u8"保存配置失败：") + err);
        }
      } else if (id == kIdHelp && code == BN_CLICKED) {
        showHelpWindow();
      } else if (id == kIdCopyIp && code == BN_CLICKED) {
        if (!g_primaryLanIp.empty()) {
          copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp));
          appendLog(std::string(u8"已复制本机局域网 IP：") + g_primaryLanIp);
        }
      } else if (id == kIdRefreshIp && code == BN_CLICKED) {
        refreshLanIps(true);
      } else if (id == kIdCopyLog && code == BN_CLICKED) {
        int len = GetWindowTextLengthW(g_log);
        if (len > 0) {
          std::wstring buf(size_t(len) + 1, L'\0');
          GetWindowTextW(g_log, &buf[0], len + 1);
          buf.resize(size_t(len));
          copyTextToClipboard(hwnd, buf);
        }
      } else if (id == kIdClearLog && code == BN_CLICKED) {
        SetWindowTextW(g_log, L"");
      } else if (id == kIdList && code == LBN_SELCHANGE) {
        int sel = int(SendMessageW(g_list, LB_GETCURSEL, 0, 0));
        g_selectedIndex = (sel >= 0 && sel < int(g_cfg.screens.size())) ? sel : -1;
        updateServerActionButtons();
        if (g_layout) InvalidateRect(g_layout, nullptr, FALSE);
      } else if (id == kIdPlaceLeft && code == BN_CLICKED) {
        placeSelectedClient(osyn::Direction::Left);
      } else if (id == kIdPlaceRight && code == BN_CLICKED) {
        placeSelectedClient(osyn::Direction::Right);
      } else if (id == kIdPlaceTop && code == BN_CLICKED) {
        placeSelectedClient(osyn::Direction::Up);
      } else if (id == kIdPlaceBottom && code == BN_CLICKED) {
        placeSelectedClient(osyn::Direction::Down);
      } else if (id == kIdAdd && code == BN_CLICKED) {
        std::string n = getTextUtf8(g_newName), ip = getTextUtf8(g_newIp);
        if (n.empty()) {
          appendLog(u8"添加被控机失败：请先输入被控机名称（须与被控机端「本机名称」完全一致）。");
          return 0;
        }
        applyUIToConfig();
        if (const osyn::ScreenRect* h = g_cfg.hostScreen(); h && n == h->name) {
          appendLog(u8"添加被控机失败：被控机名称不能与本机（主机）名称相同。");
          return 0;
        }
        osyn::ScreenRect* h = g_cfg.hostScreen();
        bool replaced = false;
        for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
          auto& e = g_cfg.screens[i];
          if (!e.isHost && e.name == n) {
            e.ip = ip;
            e.port = g_cfg.port;
            g_selectedIndex = int(i);
            replaced = true;
            break;
          }
        }
        if (!replaced) {
          osyn::ScreenRect s;
          s.name = n;
          s.ip = ip;
          s.x = h ? h->x + h->w : 1920;
          s.y = h ? h->y : 0;
          s.w = 1920;
          s.h = 1080;
          s.port = g_cfg.port;
          s.isHost = false;
          g_cfg.screens.push_back(s);
          g_selectedIndex = int(g_cfg.screens.size() - 1);
          osyn::snapScreenToNeighbors(g_cfg.screens, size_t(g_selectedIndex), 120, true);
          setTextW(g_newName, L"");
          setTextW(g_newIp, L"");
        }
        if (g_engine && g_cfg.role == osyn::Role::Server) {
          g_engine->updateScreens(g_cfg.screens);
        }
        refreshList();
        appendLog(replaced ? (std::string(u8"已更新被控机「") + n + u8"」的备注信息。")
                           : (std::string(u8"已添加被控机「") + n + u8"」，可在画布中拖动或使用快捷按钮调整位置。"));
      } else if (id == kIdRemove && code == BN_CLICKED) {
        int sel = g_selectedIndex;
        if (sel < 0) sel = int(SendMessageW(g_list, LB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < int(g_cfg.screens.size())) {
          if (g_cfg.screens[size_t(sel)].isHost) {
            appendLog(u8"无法删除本机（主机）屏幕。");
          } else {
            std::string removedName = g_cfg.screens[size_t(sel)].name;
            g_cfg.screens.erase(g_cfg.screens.begin() + sel);
            g_selectedIndex = -1;
            if (g_engine && g_cfg.role == osyn::Role::Server) {
              g_engine->updateScreens(g_cfg.screens);
            }
            refreshList();
            appendLog(std::string(u8"已移除被控机「") + removedName + u8"」。");
          }
        }
      }
      return 0;
    }
    case kMsgLog: {
      std::wstring* line = reinterpret_cast<std::wstring*>(wParam);
      if (line && g_log) {
        int len = int(SendMessageW(g_log, WM_GETTEXTLENGTH, 0, 0));
        if (len > 100000) {
          SendMessageW(g_log, EM_SETSEL, 0, 20000);
          SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
          len = int(SendMessageW(g_log, WM_GETTEXTLENGTH, 0, 0));
        }
        SendMessageW(g_log, EM_SETSEL, len, len);
        SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line->c_str()));
      }
      delete line;
      return 0;
    }
    case WM_DESTROY:
      KillTimer(hwnd, kTimerStatus);
      osyn::Logger::instance().setSink(nullptr);
      if (g_engine) { g_engine->stop(); delete g_engine; g_engine = nullptr; }
      if (g_helpWin && IsWindow(g_helpWin)) DestroyWindow(g_helpWin);
      g_log = nullptr;
      g_main = nullptr;
      PostQuitMessage(0);
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  (void)hInstance;
  SetProcessDPIAware();

  INITCOMMONCONTROLSEX icc{};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
  InitCommonControlsEx(&icc);

  NONCLIENTMETRICSW ncm{};
  ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
    g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW boldLf = ncm.lfMessageFont;
    boldLf.lfWeight = FW_SEMIBOLD;
    g_boldFont = CreateFontIndirectW(&boldLf);
    LOGFONTW smallLf = ncm.lfMessageFont;
    if (smallLf.lfHeight < 0) smallLf.lfHeight = std::min<LONG>(-11, smallLf.lfHeight + 1);
    g_smallFont = CreateFontIndirectW(&smallLf);
  }
  if (!g_uiFont) g_uiFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  if (!g_boldFont) g_boldFont = g_uiFont;
  if (!g_smallFont) g_smallFont = g_uiFont;
  g_monoFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

  char homeA[MAX_PATH] = {};
  if (GetEnvironmentVariableA("USERPROFILE", homeA, MAX_PATH) == 0) {
    GetEnvironmentVariableA("HOME", homeA, MAX_PATH);
  }
  g_configPath = homeA[0] ? (std::string(homeA) + "\\.open-synergy.conf") : ".open-synergy.conf";

  wchar_t homeW[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"USERPROFILE", homeW, MAX_PATH) == 0) {
    GetEnvironmentVariableW(L"HOME", homeW, MAX_PATH);
  }
  std::string homeUtf8 = wideToUtf8(homeW);
  g_configPathDisplay = homeUtf8.empty() ? ".open-synergy.conf" : (homeUtf8 + "\\.open-synergy.conf");

  g_cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded;
    std::string err;
    if (osyn::loadConfig(g_configPath, loaded, err)) g_cfg = loaded;
  }
  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    g_localScreenW = sc->width();
    g_localScreenH = sc->height();
    if (const osyn::ScreenRect* h = g_cfg.hostScreen()) {
      osyn::updateScreenSizePreserveAdjacency(g_cfg.screens, h->name, g_localScreenW, g_localScreenH);
    }
  }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = mainProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"OpenSynergyMain";
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassExW(&wc)) return 1;

  g_main = CreateWindowExW(
      0, L"OpenSynergyMain", utf8ToWide(u8"OpenSynergy — 跨系统键鼠共享").c_str(),
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
      CW_USEDEFAULT, CW_USEDEFAULT, 940, 740, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!g_main) return 1;

  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);

  appendLog(std::string(u8"OpenSynergy 已就绪。配置文件：") + g_configPathDisplay);
  appendLog(std::string(u8"本机局域网 IP：") +
            (g_allLanIps.empty() ? std::string(u8"未检测到") : g_allLanIps) +
            u8"（悬停各控件或点击右上角「使用说明」可查看完整功能与配置步骤）");

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  HFONT defFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  if (g_monoFont) DeleteObject(g_monoFont);
  if (g_boldFont && g_boldFont != g_uiFont && g_boldFont != defFont) DeleteObject(g_boldFont);
  if (g_smallFont && g_smallFont != g_uiFont && g_smallFont != defFont) DeleteObject(g_smallFont);
  if (g_uiFont && g_uiFont != defFont) DeleteObject(g_uiFont);
  return 0;
}
