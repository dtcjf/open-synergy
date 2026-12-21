// OpenSynergy Windows GUI (Win32/GDI Unicode, Windows 7 SP1 x86 compatible).
// Uses only APIs available on Windows 7 SP1 (no Win8/10+ APIs).
// Redesigned menu-driven UI:
// - Main window displays ONLY connection status and runtime logs.
// - Server/Client config, Screen Layout, Controlled Machines List, and Help
//   are organized into categorized top menus and dedicated resizable sub-windows.
// - Full DPI scaling + flicker/artifact-free Win32 repainting (no WS_CLIPCHILDREN
//   over BS_GROUPBOX siblings; opaque static backgrounds + RedrawWindow on resize).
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
#include "windows/WinService.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {

// ---- DPI scaling ----
int g_dpi = 96;
int S(int px) { return MulDiv(px, g_dpi, 96); }

// ---- UTF-8 / Wide helpers ----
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
  if (!h) return "";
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

// ---- Global handles & state ----
HWND g_main = nullptr;
HMENU g_menuBar = nullptr;
HWND g_tooltip = nullptr;
HFONT g_uiFont = nullptr, g_boldFont = nullptr, g_smallFont = nullptr, g_monoFont = nullptr;

// Main window (Status + Logs ONLY)
HWND g_statusGrp = nullptr, g_status = nullptr, g_infoLine = nullptr, g_subInfoLine = nullptr;
HWND g_startBtn = nullptr, g_copyIpBtn = nullptr;
HWND g_logGrp = nullptr, g_logHint = nullptr, g_copyLogBtn = nullptr, g_clearLogBtn = nullptr, g_log = nullptr;
COLORREF g_statusColor = RGB(96, 96, 96);

// Config sub-window (Server / Client configuration)
HWND g_cfgWin = nullptr;
HWND g_cfgRoleGrp = nullptr, g_roleServer = nullptr, g_roleClient = nullptr, g_roleDesc = nullptr;
HWND g_nameLbl = nullptr, g_name = nullptr, g_portLbl = nullptr, g_port = nullptr;
HWND g_backendLbl = nullptr, g_backend = nullptr, g_clipSync = nullptr;
// Server-only section in Config window
HWND g_cfgSrvGrp = nullptr, g_cfgIpInfo = nullptr, g_cfgCopyIpBtn = nullptr, g_cfgRefreshIpBtn = nullptr;
HWND g_cfgOpenLayoutBtn = nullptr, g_cfgOpenMachinesBtn = nullptr;
// Client-only section in Config window
HWND g_cfgCliGrp = nullptr, g_serverLbl = nullptr, g_serverHost = nullptr;
HWND g_cliTarget = nullptr, g_cliIdentity = nullptr, g_cliScreen = nullptr, g_cliConn = nullptr;
COLORREF g_cliConnColor = RGB(96, 96, 96);
// Windows Lock-Screen Service section in Config window
HWND g_cfgSvcGrp = nullptr, g_cfgSvcStatus = nullptr, g_cfgSvcBtn = nullptr;
// Bottom buttons in Config window
HWND g_cfgSaveBtn = nullptr, g_cfgCloseBtn = nullptr;

// Screen Layout sub-window
HWND g_layoutWin = nullptr;
HWND g_layoutSummary = nullptr, g_layoutHint = nullptr, g_layout = nullptr;
HWND g_quickLbl = nullptr, g_placeLeftBtn = nullptr, g_placeRightBtn = nullptr;
HWND g_placeTopBtn = nullptr, g_placeBottomBtn = nullptr;
HWND g_layoutMachinesBtn = nullptr, g_layoutSaveBtn = nullptr;

// Controlled Machines List sub-window
HWND g_machinesWin = nullptr;
HWND g_machAddGrp = nullptr, g_addLbl = nullptr, g_newName = nullptr;
HWND g_newIpLbl = nullptr, g_newIp = nullptr, g_addBtn = nullptr;
HWND g_machList = nullptr;  // WC_LISTVIEW
HWND g_removeBtn = nullptr, g_machLayoutBtn = nullptr, g_machSaveBtn = nullptr, g_machCloseBtn = nullptr;

// Help sub-window
HWND g_helpWin = nullptr, g_helpEdit = nullptr, g_helpCloseBtn = nullptr;

// App state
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
osyn::ServiceState g_lastSvcState = osyn::ServiceState::NotInstalled;
DWORD g_lastSvcCheckTick = 0;

const UINT_PTR kTimerStatus = 1;
const UINT kMsgLog = WM_USER + 100;

enum {
  // Menu & global commands
  kIdStart = 100,
  kIdSvc,
  kIdSave,
  kIdExit,
  kIdMenuServerCfg,
  kIdMenuClientCfg,
  kIdMenuClipSync,
  kIdCopyIp,
  kIdRefreshIp,
  kIdMenuLayout,
  kIdMenuMachines,
  kIdHelp,
  kIdAbout,
  // Main window log controls
  kIdLog,
  kIdCopyLog,
  kIdClearLog,
  // Config window controls
  kIdRoleServer,
  kIdRoleClient,
  kIdName,
  kIdPort,
  kIdServerHost,
  kIdBackend,
  kIdClipSync,
  kIdCfgCopyIp,
  kIdCfgRefreshIp,
  kIdCfgOpenLayout,
  kIdCfgOpenMachines,
  kIdCfgSvc,
  kIdCfgSave,
  kIdCfgClose,
  // Layout window controls
  kIdPlaceLeft,
  kIdPlaceRight,
  kIdPlaceTop,
  kIdPlaceBottom,
  kIdLayoutOpenMachines,
  kIdLayoutSave,
  // Machines window controls
  kIdNewName,
  kIdNewIp,
  kIdAdd,
  kIdMachList,
  kIdRemove,
  kIdMachOpenLayout,
  kIdMachSave,
  kIdMachClose,
  // Help window
  kIdHelpClose
};

// Forward declarations
void showConfigWindow(bool switchRole, osyn::Role targetRole);
void showLayoutWindow();
void showMachinesWindow();
void showHelpWindow();
void saveConfigWithLog();
void startStop();
void toggleLockScreenService(HWND hwnd);
void refreshAllViews();
void syncMenuStates();
void updateMainSummary();
void updateConfigWindowFromModel();
void updateLayoutWindowState();
void refreshMachinesList();

// ---- Control creation helpers ----
void applyFont(HWND h, HFONT f) {
  if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
}

void addTooltip(HWND owner, HWND target, const char* utf8Text) {
  if (!g_tooltip || !target || !utf8Text) return;
  std::wstring w = utf8ToWide(utf8Text);
  TOOLINFOW ti{};
  ti.cbSize = sizeof(ti);
  ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
  ti.hwnd = owner;
  ti.uId = reinterpret_cast<UINT_PTR>(target);
  ti.lpszText = const_cast<LPWSTR>(w.c_str());
  SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

void setCueBanner(HWND edit, const char* utf8Text) {
  if (!edit || !utf8Text) return;
  std::wstring w = utf8ToWide(utf8Text);
  SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(w.c_str()));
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
  if (tip) addTooltip(parent, h, tip);
  return h;
}

HWND mkRadio(HWND parent, int id, const char* title, bool firstInGroup, const char* tip = nullptr) {
  DWORD st = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | (firstInGroup ? WS_GROUP : 0);
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(), st,
                           0, 0, 180, 22, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  if (tip) addTooltip(parent, h, tip);
  return h;
}

HWND mkEdit(HWND parent, int id, const char* text, DWORD extraStyle = 0, const char* tip = nullptr) {
  HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                           0, 0, 100, 22, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  if (tip) addTooltip(parent, h, tip);
  return h;
}

HWND mkLabel(HWND parent, const char* text, HFONT font = nullptr, DWORD extraStyle = 0) {
  HWND h = CreateWindowExW(0, L"STATIC", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS | extraStyle,
                           0, 0, 100, 18, parent, nullptr, nullptr, nullptr);
  applyFont(h, font ? font : g_uiFont);
  return h;
}

void showGroup(HWND const* ctrls, size_t count, bool visible) {
  int cmd = visible ? SW_SHOW : SW_HIDE;
  for (size_t i = 0; i < count; ++i) {
    if (ctrls[i]) ShowWindow(ctrls[i], cmd);
  }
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

std::string cliExePathSiblingUtf8() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return "open-synergy-cli.exe";
  std::wstring p(buf, n);
  size_t pos = p.find_last_of(L"\\/");
  std::wstring cli = (pos == std::wstring::npos) ? L"open-synergy-cli.exe"
                                                 : (p.substr(0, pos + 1) + L"open-synergy-cli.exe");
  return wideToUtf8(cli);
}

void refreshLanIps(bool logResult) {
  auto ips = osyn::localIPv4Addresses();
  g_primaryLanIp = ips.empty() ? "" : ips[0];
  g_allLanIps.clear();
  for (size_t i = 0; i < ips.size(); ++i) {
    if (i) g_allLanIps += " / ";
    g_allLanIps += ips[i];
  }
  if (g_copyIpBtn) EnableWindow(g_copyIpBtn, g_primaryLanIp.empty() ? FALSE : TRUE);
  if (g_cfgIpInfo) {
    if (g_allLanIps.empty()) {
      setTextUtf8(g_cfgIpInfo, u8"本机局域网 IP：未检测到（请确认已连接局域网）");
    } else {
      setTextUtf8(g_cfgIpInfo, std::string(u8"本机局域网 IP：") + g_allLanIps);
    }
  }
  if (g_cfgCopyIpBtn) EnableWindow(g_cfgCopyIpBtn, g_primaryLanIp.empty() ? FALSE : TRUE);
  updateMainSummary();
  syncMenuStates();
  if (logResult) {
    appendLog(std::string(u8"已刷新本机局域网 IP：") +
              (g_allLanIps.empty() ? std::string(u8"未检测到") : g_allLanIps));
  }
}

void syncMenuStates() {
  if (!g_menuBar) return;
  bool running = (g_engine != nullptr);
  std::wstring startLabel = utf8ToWide(running ? u8"停止共享(&R)" : u8"启动共享(&R)");
  ModifyMenuW(g_menuBar, kIdStart, MF_BYCOMMAND | MF_STRING, kIdStart, startLabel.c_str());

  std::wstring svcLabel;
  if (g_lastSvcState == osyn::ServiceState::Running) {
    svcLabel = utf8ToWide(u8"停止锁屏后台服务(&L)");
  } else if (g_lastSvcState == osyn::ServiceState::Stopped) {
    svcLabel = utf8ToWide(u8"启动锁屏后台服务(&L)");
  } else {
    svcLabel = utf8ToWide(u8"启用锁屏后台服务(&L)");
  }
  ModifyMenuW(g_menuBar, kIdSvc, MF_BYCOMMAND | MF_STRING, kIdSvc, svcLabel.c_str());

  CheckMenuItem(g_menuBar, kIdMenuClipSync,
                MF_BYCOMMAND | (g_cfg.clipboardSync ? MF_CHECKED : MF_UNCHECKED));
  EnableMenuItem(g_menuBar, kIdMenuClipSync,
                 MF_BYCOMMAND | (running ? MF_GRAYED : MF_ENABLED));
  EnableMenuItem(g_menuBar, kIdCopyIp,
                 MF_BYCOMMAND | (g_primaryLanIp.empty() ? MF_GRAYED : MF_ENABLED));
  DrawMenuBar(g_main);
}

void updateMainSummary() {
  if (!g_infoLine) return;
  std::string ipDisp = g_allLanIps.empty() ? u8"未检测到" : g_allLanIps;
  std::string line;
  if (g_cfg.role == osyn::Role::Server) {
    line = std::string(u8"当前模式：主机 (Server)   |   本机名称：") + g_cfg.name +
           u8"   |   端口：" + std::to_string(g_cfg.port) +
           u8"   |   本机 IP：" + ipDisp;
  } else {
    std::string hostDisp = g_cfg.serverHost.empty() ? u8"未填写" : g_cfg.serverHost;
    line = std::string(u8"当前模式：被控机 (Client)   |   本机名称：") + g_cfg.name +
           u8"   |   目标主机：" + hostDisp + ":" + std::to_string(g_cfg.serverPort) +
           u8"   |   本机 IP：" + ipDisp;
  }
  setTextUtf8(g_infoLine, line);

  if (g_subInfoLine) {
    std::string svcStr = (g_lastSvcState == osyn::ServiceState::Running)
                             ? u8"锁屏后台服务：运行中"
                             : (g_lastSvcState == osyn::ServiceState::Stopped
                                    ? u8"锁屏后台服务：已安装（未运行）"
                                    : u8"锁屏后台服务：未安装");
    std::string clipStr = g_cfg.clipboardSync ? u8"剪贴板同步：开" : u8"剪贴板同步：关";
    setTextUtf8(g_subInfoLine, svcStr + u8"   |   " + clipStr +
                                   u8"   |   请在顶部菜单切换「连接配置」「主机管理」「帮助」");
  }
}

void updateClientSummaryInCfg() {
  if (!g_cfgWin || !IsWindow(g_cfgWin)) return;
  std::string host = g_cfg.serverHost.empty() ? u8"未填写" : g_cfg.serverHost;
  setTextUtf8(g_cliTarget, std::string(u8"目标主机地址：") + host + " : " + std::to_string(g_cfg.serverPort));
  setTextUtf8(g_cliIdentity, std::string(u8"本机识别名称：") + g_cfg.name +
                                 u8"（须与主机控制机器列表中填写的名称完全一致）");
  setTextUtf8(g_cliScreen, std::string(u8"本机屏幕分辨率：") + std::to_string(g_localScreenW) +
                               " x " + std::to_string(g_localScreenH) +
                               u8"（握手后自动上报给主机并同步画布尺寸）");
  if (!g_engine || g_cfg.role != osyn::Role::Client) {
    g_cliConnColor = RGB(96, 96, 96);
    setTextUtf8(g_cliConn, u8"连接状态：未启动（保存配置后在主界面点击「启动共享」）");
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

void refreshServiceStatus(bool force = false) {
  DWORD now = GetTickCount();
  if (!force && now - g_lastSvcCheckTick < 1500) return;
  g_lastSvcCheckTick = now;
  osyn::ServiceState st = osyn::queryWindowsServiceState();
  bool changed = (st != g_lastSvcState);
  g_lastSvcState = st;

  if (g_cfgSvcBtn) {
    if (st == osyn::ServiceState::Running) {
      setTextUtf8(g_cfgSvcBtn, u8"停止锁屏服务");
    } else if (st == osyn::ServiceState::Stopped) {
      setTextUtf8(g_cfgSvcBtn, u8"启动锁屏服务");
    } else {
      setTextUtf8(g_cfgSvcBtn, u8"启用锁屏服务");
    }
  }
  if (g_cfgSvcStatus) {
    if (st == osyn::ServiceState::Running) {
      setTextUtf8(g_cfgSvcStatus, u8"状态：● 运行中（支持 Windows 锁屏、登录界面及 UAC 提权弹窗下远程控制）");
    } else if (st == osyn::ServiceState::Stopped) {
      setTextUtf8(g_cfgSvcStatus, u8"状态：○ 已安装但未运行（点击右侧按钮启动后台服务）");
    } else {
      setTextUtf8(g_cfgSvcStatus, u8"状态：未安装（启用后可在 Windows 锁屏与 UAC 弹窗下远程控制）");
    }
  }
  if (!g_engine) {
    if (st == osyn::ServiceState::Running) {
      setStatusText(u8"● 锁屏后台服务运行中（支持锁屏 / UAC 界面控制）", RGB(22, 130, 62));
    } else {
      setStatusText(u8"● 未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）", RGB(96, 96, 96));
    }
  }
  if (changed || force) {
    updateMainSummary();
    syncMenuStates();
  }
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
    if (changed) {
      refreshMachinesList();
      updateLayoutWindowState();
    } else {
      updateLayoutWindowState();
    }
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
    updateClientSummaryInCfg();
  }
}

void applyConfigWindowToModel() {
  if (!g_cfgWin || !IsWindow(g_cfgWin) || g_engine != nullptr) return;
  g_cfg.role = (SendMessageW(g_roleClient, BM_GETCHECK, 0, 0) == BST_CHECKED)
                   ? osyn::Role::Client
                   : osyn::Role::Server;
  std::string nm = getTextUtf8(g_name);
  if (!nm.empty()) g_cfg.name = nm;
  int p = std::atoi(getTextUtf8(g_port).c_str());
  if (p > 0 && p <= 65535) {
    g_cfg.port = p;
    g_cfg.serverPort = p;
  }
  std::string host = getTextUtf8(g_serverHost);
  if (!host.empty()) g_cfg.serverHost = host;
  g_cfg.backend = (SendMessageW(g_backend, CB_GETCURSEL, 0, 0) == 1)
                      ? osyn::Backend::Null
                      : osyn::Backend::Real;
  g_cfg.clipboardSync = (SendMessageW(g_clipSync, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;
}

void sanitizeConfigBeforeSaveOrStart() {
  if (g_cfg.name.empty()) g_cfg.name = "WinPC";
  if (g_cfg.port <= 0 || g_cfg.port > 65535) g_cfg.port = 24800;
  g_cfg.serverPort = g_cfg.port;
  if (g_cfg.serverHost.empty()) g_cfg.serverHost = "127.0.0.1";
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;
}

void saveConfigWithLog() {
  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();
  std::string err;
  if (osyn::saveConfig(g_configPath, g_cfg, err)) {
    appendLog(std::string(u8"配置已保存到：") + g_configPathDisplay);
    if (osyn::queryWindowsServiceState() == osyn::ServiceState::Running) {
      appendLog(u8"提示：锁屏后台服务正在运行中，如需应用新配置请通过「服务 → 停止锁屏后台服务」再重新启用。");
    }
  } else {
    appendLog(std::string(u8"保存配置失败：") + err);
  }
  refreshAllViews();
}

void toggleLockScreenService(HWND hwnd) {
  (void)hwnd;
  osyn::ServiceState st = osyn::queryWindowsServiceState();
  std::string cliUtf8 = cliExePathSiblingUtf8();
  std::string err;

  if (st == osyn::ServiceState::Running) {
    appendLog(u8"正在停止锁屏后台服务...");
    if (osyn::runElevatedCli(cliUtf8, "--stop-service", err)) {
      appendLog(u8"锁屏后台服务已停止。");
    } else {
      appendLog(std::string(u8"停止锁屏后台服务失败：") + err);
    }
    refreshServiceStatus(true);
    return;
  }

  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_cfg.role == osyn::Role::Client && (g_cfg.serverHost.empty() || g_cfg.serverHost == "0.0.0.0")) {
    appendLog(u8"启用锁屏服务失败：请先在「连接配置 → 客户端配置」中填写有效的主机局域网 IP。");
    return;
  }
  if (!osyn::saveConfig(g_configPath, g_cfg, err)) {
    appendLog(std::string(u8"保存配置失败：") + err);
    return;
  }
  appendLog(std::string(u8"配置已保存到：") + g_configPathDisplay);

  if (g_engine) {
    startStop();
  }

  std::string args = "--install-service --config \"" + g_configPathDisplay + "\"";
  appendLog(u8"正在安装并启动锁屏后台服务（请在 UAC 弹窗中点击「是」）...");
  if (osyn::runElevatedCli(cliUtf8, args, err)) {
    appendLog(u8"锁屏后台服务已启用！Windows 锁屏、登录界面及 UAC 弹窗下均可远程控制（日志：%ProgramData%\\OpenSynergy\\service.log）。");
  } else {
    appendLog(std::string(u8"启用锁屏后台服务失败：") + err);
  }
  refreshServiceStatus(true);
}

void startStop() {
  if (g_engine) {
    g_engine->stop();
    delete g_engine;
    g_engine = nullptr;
    g_connectedNames.clear();
    g_activeScreen.clear();
    setTextUtf8(g_startBtn, u8"启动共享");
    setStatusText(u8"● 未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）", RGB(96, 96, 96));
    appendLog(u8"已停止键鼠共享服务。");
    refreshAllViews();
    return;
  }
  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();

  if (osyn::queryWindowsServiceState() == osyn::ServiceState::Running) {
    int ans = MessageBoxW(
        g_main,
        utf8ToWide(u8"检测到「锁屏后台服务」正在运行中（已支持锁屏 / UAC 控制）。\n是否先停止后台服务，改为在当前窗口前台运行？").c_str(),
        utf8ToWide(u8"OpenSynergy").c_str(),
        MB_YESNO | MB_ICONQUESTION);
    if (ans != IDYES) return;
    std::string stopErr;
    if (!osyn::runElevatedCli(cliExePathSiblingUtf8(), "--stop-service", stopErr)) {
      appendLog(std::string(u8"停止锁屏后台服务失败：") + stopErr);
      return;
    }
    refreshServiceStatus(true);
  }
  if (g_cfg.role == osyn::Role::Client && (g_cfg.serverHost.empty() || g_cfg.serverHost == "0.0.0.0")) {
    appendLog(u8"启动失败：请先在菜单「连接配置 → 客户端配置」中填写有效的主机局域网 IP。");
    showConfigWindow(false, osyn::Role::Client);
    return;
  }
  g_engine = new osyn::Engine(g_cfg);
  if (!g_engine->start()) {
    setStatusText(u8"● 启动失败（请查看下方运行日志）", RGB(196, 36, 36));
    delete g_engine;
    g_engine = nullptr;
    refreshAllViews();
    return;
  }
  g_cfg.screens = g_engine->screensSnapshot();
  setTextUtf8(g_startBtn, u8"停止共享");
  refreshAllViews();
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
  refreshMachinesList();
  updateLayoutWindowState();
}

void refreshAllViews() {
  updateMainSummary();
  syncMenuStates();
  updateConfigWindowFromModel();
  refreshMachinesList();
  updateLayoutWindowState();
}

// ============================================================================
//  1. Interactive Screen Layout Canvas (child of g_layoutWin)
// ============================================================================
int g_dragIndex = -1;
POINT g_lastPt = {};
double g_dragScale = 1.0;
int g_dragOx = 0, g_dragOy = 0;

int legendHeightPx() { return S(26); }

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

  double pad = double(S(14));
  double availW = std::max(20.0, double(rc.right - rc.left) - pad * 2);
  double availH = std::max(20.0, double(rc.bottom - rc.top - legendHeightPx()) - pad * 2);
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

LRESULT CALLBACK layoutCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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
      int legH = legendHeightPx();
      int canvasH = std::max(1, ch - legH);
      int pad = S(14);

      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw, ch);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      HBRUSH bg = CreateSolidBrush(RGB(31, 36, 44));
      FillRect(dc, &rc, bg);
      DeleteObject(bg);

      int gridStep = S(24);
      HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(41, 47, 57));
      HPEN oldGridPen = reinterpret_cast<HPEN>(SelectObject(dc, gridPen));
      for (int gx = gridStep; gx < cw; gx += gridStep) { MoveToEx(dc, gx, 0, nullptr); LineTo(dc, gx, canvasH); }
      for (int gy = gridStep; gy < canvasH; gy += gridStep) { MoveToEx(dc, 0, gy, nullptr); LineTo(dc, cw, gy); }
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

      if (g_cfg.screens.size() == 1) {
        const auto& h = g_cfg.screens[0];
        int gx = pad + int((h.x + h.w + 40 - ox) * scale);
        int gy = pad + int((h.y - oy) * scale);
        int gw = std::max(S(90), int(h.w * scale));
        int gh = std::max(S(54), int(h.h * scale));
        HBRUSH gbr = CreateSolidBrush(RGB(39, 45, 55));
        HPEN gpen = CreatePen(PS_DASH, 1, RGB(150, 162, 178));
        HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, gbr));
        HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, gpen));
        Rectangle(dc, gx, gy, gx + gw, gy + gh);
        SelectObject(dc, op); DeleteObject(gpen);
        SelectObject(dc, ob); DeleteObject(gbr);

        RECT gr = {gx + S(6), gy + S(10), gx + gw - S(6), gy + gh - S(6)};
        SetTextColor(dc, RGB(195, 205, 218));
        std::wstring tip = utf8ToWide(u8"在「控制机器列表」中添加被控机\n可拖至主机左/右/上/下侧");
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

        int x = pad + int((s.x - ox) * scale);
        int y = pad + int((s.y - oy) * scale);
        int w = std::max(S(28), int(s.w * scale));
        int h = std::max(S(28), int(s.h * scale));
        COLORREF fillCol = s.isHost ? RGB(43, 108, 176)
                                    : (online ? RGB(46, 143, 89) : RGB(84, 99, 112));
        COLORREF borderCol = isActive ? RGB(250, 191, 61)
                                      : ((isDragging || isSelected) ? RGB(148, 214, 255) : RGB(215, 224, 232));
        int penW = isActive ? 3 : ((isDragging || isSelected) ? 2 : 1);

        HBRUSH br = CreateSolidBrush(fillCol);
        HBRUSH oldBr = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, penW, borderCol);
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        RoundRect(dc, x, y, x + w, y + h, S(6), S(6));
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, oldBr); DeleteObject(br);

        int saved = SaveDC(dc);
        IntersectClipRect(dc, x + 2, y + 2, x + w - 2, y + h - 2);

        SetTextColor(dc, RGB(255, 255, 255));
        if (g_boldFont) SelectObject(dc, g_boldFont);
        std::wstring title = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
        RECT tr = {x + S(7), y + S(5), x + w - S(7), y + S(24)};
        DrawTextW(dc, title.c_str(), int(title.size()), &tr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (g_smallFont) SelectObject(dc, g_smallFont);
        if (h >= S(38)) {
          std::string st = s.isHost ? u8"主机" : (online ? u8"● 在线" : u8"○ 离线");
          char subBuf[96];
          std::snprintf(subBuf, sizeof(subBuf), "%s  ·  %dx%d", st.c_str(), s.w, s.h);
          std::wstring sub = utf8ToWide(subBuf);
          SetTextColor(dc, RGB(232, 238, 244));
          RECT sr = {x + S(7), y + S(23), x + w - S(7), y + S(40)};
          DrawTextW(dc, sub.c_str(), int(sub.size()), &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (h >= S(56) && !s.ip.empty()) {
          std::wstring note = utf8ToWide(std::string(u8"备注：") + s.ip);
          RECT nr = {x + S(7), y + S(39), x + w - S(7), y + S(55)};
          DrawTextW(dc, note.c_str(), int(note.size()), &nr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (isActive && w >= S(66) && h >= S(36)) {
          RECT pr = {x + w - S(64), y + h - S(22), x + w - S(6), y + h - S(5)};
          HBRUSH pb = CreateSolidBrush(RGB(250, 198, 70));
          FillRect(dc, &pr, pb);
          DeleteObject(pb);
          SetTextColor(dc, RGB(30, 24, 6));
          std::wstring badge = utf8ToWide(u8"▶ 控制中");
          DrawTextW(dc, badge.c_str(), int(badge.size()), &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        RestoreDC(dc, saved);
      }

      auto edges = osyn::sharedEdges(g_cfg.screens);
      if (!edges.empty()) {
        HPEN edgePen = CreatePen(PS_SOLID, std::max(3, S(4)), RGB(71, 245, 122));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, edgePen));
        for (auto& e : edges) {
          int x1 = pad + int((e.x1 - ox) * scale);
          int y1 = pad + int((e.y1 - oy) * scale);
          int x2 = pad + int((e.x2 - ox) * scale);
          int y2 = pad + int((e.y2 - oy) * scale);
          MoveToEx(dc, x1, y1, nullptr);
          LineTo(dc, x2, y2);

          int mx = (x1 + x2) / 2;
          int my = (y1 + y2) / 2;
          RECT br = {mx - S(9), my - S(8), mx + S(9), my + S(8)};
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

      RECT legRc = {0, canvasH, cw, ch};
      HBRUSH legBg = CreateSolidBrush(RGB(23, 26, 33));
      FillRect(dc, &legRc, legBg);
      DeleteObject(legBg);
      HPEN sepPen = CreatePen(PS_SOLID, 1, RGB(52, 58, 70));
      HPEN oldSep = reinterpret_cast<HPEN>(SelectObject(dc, sepPen));
      MoveToEx(dc, 0, canvasH, nullptr); LineTo(dc, cw, canvasH);
      SelectObject(dc, oldSep); DeleteObject(sepPen);

      if (g_smallFont) SelectObject(dc, g_smallFont);
      int lx = S(10);
      int ly = canvasH + S(5);
      auto drawSwatch = [&](COLORREF col, const char* txt, bool isLine) {
        HBRUSH sb = CreateSolidBrush(col);
        RECT sr = isLine ? RECT{lx, ly + S(5), lx + S(14), ly + S(8)}
                         : RECT{lx, ly + S(2), lx + S(10), ly + S(12)};
        FillRect(dc, &sr, sb);
        DeleteObject(sb);
        lx += isLine ? S(18) : S(14);
        std::wstring wt = utf8ToWide(txt);
        SetTextColor(dc, RGB(212, 218, 226));
        SIZE sz{};
        GetTextExtentPoint32W(dc, wt.c_str(), int(wt.size()), &sz);
        TextOutW(dc, lx, ly, wt.c_str(), int(wt.size()));
        lx += sz.cx + S(14);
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
      if (GET_Y_LPARAM(lParam) > (rc.bottom - rc.top - legendHeightPx())) return 0;
      computeTransform(hwnd, g_dragScale, g_dragOx, g_dragOy);
      if (g_dragScale <= 0) return 0;
      int pad = S(14);
      int lx = g_dragOx + int((GET_X_LPARAM(lParam) - pad) / g_dragScale);
      int ly = g_dragOy + int((GET_Y_LPARAM(lParam) - pad) / g_dragScale);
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
      updateLayoutWindowState();
      refreshMachinesList();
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
      refreshMachinesList();
      updateLayoutWindowState();
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
//  2. Config Sub-window (Server / Client configuration)
// ============================================================================
void relayoutConfigWin(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  int W = std::max(S(560), int(rc.right - rc.left));
  int H = std::max(S(380), int(rc.bottom - rc.top));
  int pad = S(12);
  int cw = W - pad * 2;
  int y = pad;

  // Group 1: Role & Basic params
  int roleH = S(142);
  MoveWindow(g_cfgRoleGrp, pad, y, cw, roleH, FALSE);
  {
    int half = (cw - S(36)) / 2;
    MoveWindow(g_roleServer, pad + S(14), y + S(22), half, S(20), FALSE);
    MoveWindow(g_roleClient, pad + S(22) + half, y + S(22), half, S(20), FALSE);
    MoveWindow(g_roleDesc, pad + S(14), y + S(46), cw - S(28), S(20), FALSE);

    int ry = y + S(74);
    int x = pad + S(14);
    int nLblW = S(60), pLblW = S(36), bLblW = S(60), bCbW = S(142), pW = S(68);
    int nW = std::max(S(110), cw - S(28) - nLblW - pLblW - pW - bLblW - bCbW - S(28));
    MoveWindow(g_nameLbl, x, ry + S(3), nLblW, S(18), FALSE); x += nLblW + S(2);
    MoveWindow(g_name, x, ry, nW, S(23), FALSE); x += nW + S(10);
    MoveWindow(g_portLbl, x, ry + S(3), pLblW, S(18), FALSE); x += pLblW + S(2);
    MoveWindow(g_port, x, ry, pW, S(23), FALSE); x += pW + S(10);
    MoveWindow(g_backendLbl, x, ry + S(3), bLblW, S(18), FALSE); x += bLblW + S(2);
    MoveWindow(g_backend, x, ry - S(1), bCbW, S(120), FALSE);

    MoveWindow(g_clipSync, pad + S(14), y + S(108), cw - S(28), S(22), FALSE);
  }
  y += roleH + S(10);

  // Group 2: Role-specific section (Server OR Client)
  int midH = S(136);
  MoveWindow(g_cfgSrvGrp, pad, y, cw, midH, FALSE);
  {
    int refW = S(58), cpW = S(76);
    int ipW = std::max(S(180), cw - S(28) - refW - cpW - S(16));
    MoveWindow(g_cfgIpInfo, pad + S(14), y + S(28), ipW, S(20), FALSE);
    MoveWindow(g_cfgCopyIpBtn, pad + cw - S(14) - refW - S(8) - cpW, y + S(24), cpW, S(25), FALSE);
    MoveWindow(g_cfgRefreshIpBtn, pad + cw - S(14) - refW, y + S(24), refW, S(25), FALSE);

    int btnW = S(156);
    MoveWindow(g_cfgOpenLayoutBtn, pad + S(14), y + S(74), btnW, S(28), FALSE);
    MoveWindow(g_cfgOpenMachinesBtn, pad + S(14) + btnW + S(12), y + S(74), btnW, S(28), FALSE);
  }

  MoveWindow(g_cfgCliGrp, pad, y, cw, midH, FALSE);
  {
    int cy = y + S(24);
    int hLblW = S(58);
    MoveWindow(g_serverLbl, pad + S(14), cy + S(3), hLblW, S(18), FALSE);
    MoveWindow(g_serverHost, pad + S(14) + hLblW + S(4), cy, std::min(S(240), cw - S(32) - hLblW), S(23), FALSE);
    cy += S(30);
    MoveWindow(g_cliTarget, pad + S(14), cy, cw - S(28), S(18), FALSE); cy += S(20);
    MoveWindow(g_cliIdentity, pad + S(14), cy, cw - S(28), S(18), FALSE); cy += S(20);
    MoveWindow(g_cliScreen, pad + S(14), cy, cw - S(28), S(18), FALSE); cy += S(20);
    MoveWindow(g_cliConn, pad + S(14), cy, cw - S(28), S(18), FALSE);
  }
  y += midH + S(10);

  // Group 3: Windows Lock-screen Service
  int svcH = S(62);
  MoveWindow(g_cfgSvcGrp, pad, y, cw, svcH, FALSE);
  {
    int btnW = S(116);
    MoveWindow(g_cfgSvcStatus, pad + S(14), y + S(26), std::max(S(160), cw - S(40) - btnW), S(20), FALSE);
    MoveWindow(g_cfgSvcBtn, pad + cw - S(14) - btnW, y + S(22), btnW, S(26), FALSE);
  }

  // Bottom bar
  int btnH = S(28);
  int closeW = S(86), saveW = S(104);
  int by = std::max(y + svcH + S(12), H - pad - btnH);
  MoveWindow(g_cfgCloseBtn, pad + cw - closeW, by, closeW, btnH, FALSE);
  MoveWindow(g_cfgSaveBtn, pad + cw - closeW - S(8) - saveW, by, saveW, btnH, FALSE);

  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void updateConfigWindowFromModel() {
  if (!g_cfgWin || !IsWindow(g_cfgWin)) return;
  bool isClient = (g_cfg.role == osyn::Role::Client);
  bool running = (g_engine != nullptr);

  g_syncingUI = true;
  SendMessageW(g_roleServer, BM_SETCHECK, !isClient ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_roleClient, BM_SETCHECK, isClient ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_name, g_cfg.name);
  int displayPort = isClient ? g_cfg.serverPort : g_cfg.port;
  setTextUtf8(g_port, std::to_string(displayPort));
  setTextUtf8(g_serverHost, g_cfg.serverHost);
  SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
  SendMessageW(g_clipSync, BM_SETCHECK, g_cfg.clipboardSync ? BST_CHECKED : BST_UNCHECKED, 0);
  g_syncingUI = false;

  EnableWindow(g_roleServer, running ? FALSE : TRUE);
  EnableWindow(g_roleClient, running ? FALSE : TRUE);
  EnableWindow(g_name, running ? FALSE : TRUE);
  EnableWindow(g_port, running ? FALSE : TRUE);
  EnableWindow(g_backend, running ? FALSE : TRUE);
  EnableWindow(g_clipSync, running ? FALSE : TRUE);
  EnableWindow(g_serverHost, (!running && isClient) ? TRUE : FALSE);

  setTextUtf8(g_roleDesc, running ? osyn::ui::kRoleRunningLockHint
                                  : (isClient ? osyn::ui::kRoleClientDesc : osyn::ui::kRoleServerDesc));

  HWND srvCtrls[] = {
    g_cfgSrvGrp, g_cfgIpInfo, g_cfgCopyIpBtn, g_cfgRefreshIpBtn, g_cfgOpenLayoutBtn, g_cfgOpenMachinesBtn
  };
  HWND cliCtrls[] = {
    g_cfgCliGrp, g_serverLbl, g_serverHost, g_cliTarget, g_cliIdentity, g_cliScreen, g_cliConn
  };
  showGroup(srvCtrls, sizeof(srvCtrls) / sizeof(srvCtrls[0]), !isClient);
  showGroup(cliCtrls, sizeof(cliCtrls) / sizeof(cliCtrls[0]), isClient);

  if (g_allLanIps.empty()) {
    setTextUtf8(g_cfgIpInfo, u8"本机局域网 IP：未检测到（请确认已连接局域网）");
  } else {
    setTextUtf8(g_cfgIpInfo, std::string(u8"本机局域网 IP：") + g_allLanIps);
  }
  EnableWindow(g_cfgCopyIpBtn, g_primaryLanIp.empty() ? FALSE : TRUE);
  updateClientSummaryInCfg();
  refreshServiceStatus(true);
  RedrawWindow(g_cfgWin, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

LRESULT CALLBACK configWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_cfgWin = hwnd;
      g_cfgRoleGrp = mkGroup(hwnd, u8"角色与基础连接参数");
      g_roleServer = mkRadio(hwnd, kIdRoleServer, u8"主机 (Server) · 接物理键鼠", true, osyn::ui::kTooltipRole);
      g_roleClient = mkRadio(hwnd, kIdRoleClient, u8"被控机 (Client) · 接收控制", false, osyn::ui::kTooltipRole);
      g_roleDesc = mkLabel(hwnd, "", g_smallFont);

      g_nameLbl = mkLabel(hwnd, u8"本机名称");
      g_name = mkEdit(hwnd, kIdName, "", 0, osyn::ui::kTooltipName);
      setCueBanner(g_name, u8"例如 WinPC");
      g_portLbl = mkLabel(hwnd, u8"端口");
      g_port = mkEdit(hwnd, kIdPort, "24800", 0, osyn::ui::kTooltipPort);
      g_backendLbl = mkLabel(hwnd, u8"输入后端");
      g_backend = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  0, 0, 140, 120, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdBackend)), nullptr, nullptr);
      applyFont(g_backend, g_uiFont);
      {
        std::wstring b0 = utf8ToWide(u8"真实键鼠 (默认)");
        std::wstring b1 = utf8ToWide(u8"虚拟测试 (Null)");
        SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b0.c_str()));
        SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(b1.c_str()));
        SendMessageW(g_backend, CB_SETCURSEL, 0, 0);
      }
      addTooltip(hwnd, g_backend, osyn::ui::kTooltipBackend);

      g_clipSync = CreateWindowExW(0, L"BUTTON", utf8ToWide(osyn::ui::kClipboardSyncLabel).c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX,
                                   0, 0, 260, 22, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdClipSync)), nullptr, nullptr);
      applyFont(g_clipSync, g_uiFont);
      addTooltip(hwnd, g_clipSync, osyn::ui::kTooltipClipboardSync);

      // Server section
      g_cfgSrvGrp = mkGroup(hwnd, u8"服务端（主机）网络与管理");
      g_cfgIpInfo = mkLabel(hwnd, u8"本机局域网 IP：检测中...", g_uiFont);
      g_cfgCopyIpBtn = mkButton(hwnd, kIdCfgCopyIp, u8"复制 IP", osyn::ui::kTooltipCopyIp);
      g_cfgRefreshIpBtn = mkButton(hwnd, kIdCfgRefreshIp, u8"刷新", u8"重新检测本机局域网 IP");
      g_cfgOpenLayoutBtn = mkButton(hwnd, kIdCfgOpenLayout, u8"打开屏幕布局...", u8"可视化拖动屏幕位置并设置穿越边缘");
      g_cfgOpenMachinesBtn = mkButton(hwnd, kIdCfgOpenMachines, u8"打开控制机器列表...", u8"添加、查看或删除被控机");

      // Client section
      g_cfgCliGrp = mkGroup(hwnd, u8"客户端（被控机）目标主机设置");
      g_serverLbl = mkLabel(hwnd, u8"主机 IP");
      g_serverHost = mkEdit(hwnd, kIdServerHost, "127.0.0.1", 0, osyn::ui::kTooltipServerHost);
      setCueBanner(g_serverHost, u8"例如 192.168.1.20");
      g_cliTarget = mkLabel(hwnd, "", g_boldFont);
      g_cliIdentity = mkLabel(hwnd, "");
      g_cliScreen = mkLabel(hwnd, "", g_smallFont);
      g_cliConn = mkLabel(hwnd, "", g_boldFont);

      // Lock-screen service section
      g_cfgSvcGrp = mkGroup(hwnd, u8"Windows 锁屏与 UAC 后台服务");
      g_cfgSvcStatus = mkLabel(hwnd, "", g_smallFont);
      g_cfgSvcBtn = mkButton(hwnd, kIdCfgSvc, u8"启用锁屏服务", osyn::ui::kTooltipLockScreenService);

      // Bottom buttons
      g_cfgSaveBtn = mkButton(hwnd, kIdCfgSave, u8"保存配置", osyn::ui::kTooltipSaveConfig);
      g_cfgCloseBtn = mkButton(hwnd, kIdCfgClose, u8"关闭");

      updateConfigWindowFromModel();
      relayoutConfigWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(600);
      mm->ptMinTrackSize.y = S(440);
      return 0;
    }
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) relayoutConfigWin(hwnd);
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      if (ctrl == g_cliConn) {
        SetTextColor(hdc, g_cliConnColor);
      } else if (ctrl == g_roleDesc || ctrl == g_cliScreen || ctrl == g_cfgSvcStatus) {
        SetTextColor(hdc, RGB(88, 96, 106));
      } else {
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      }
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int code = HIWORD(wParam);
      if ((id == kIdRoleServer || id == kIdRoleClient) && code == BN_CLICKED && !g_syncingUI) {
        applyConfigWindowToModel();
        refreshAllViews();
      } else if ((id == kIdName || id == kIdPort || id == kIdServerHost) && code == EN_CHANGE && !g_syncingUI) {
        applyConfigWindowToModel();
        updateMainSummary();
        updateClientSummaryInCfg();
        refreshMachinesList();
        updateLayoutWindowState();
      } else if (id == kIdBackend && code == CBN_SELCHANGE && !g_syncingUI) {
        applyConfigWindowToModel();
        updateMainSummary();
      } else if (id == kIdClipSync && code == BN_CLICKED && !g_syncingUI) {
        applyConfigWindowToModel();
        updateMainSummary();
        syncMenuStates();
      } else if (id == kIdCfgCopyIp && code == BN_CLICKED) {
        if (!g_primaryLanIp.empty()) {
          copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp));
          appendLog(std::string(u8"已复制本机局域网 IP：") + g_primaryLanIp);
        }
      } else if (id == kIdCfgRefreshIp && code == BN_CLICKED) {
        refreshLanIps(true);
      } else if (id == kIdCfgOpenLayout && code == BN_CLICKED) {
        showLayoutWindow();
      } else if (id == kIdCfgOpenMachines && code == BN_CLICKED) {
        showMachinesWindow();
      } else if (id == kIdCfgSvc && code == BN_CLICKED) {
        toggleLockScreenService(hwnd);
      } else if (id == kIdCfgSave && code == BN_CLICKED) {
        saveConfigWithLog();
      } else if (id == kIdCfgClose && code == BN_CLICKED) {
        DestroyWindow(hwnd);
      }
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      g_cfgWin = nullptr;
      g_cfgRoleGrp = g_roleServer = g_roleClient = g_roleDesc = nullptr;
      g_nameLbl = g_name = g_portLbl = g_port = g_backendLbl = g_backend = g_clipSync = nullptr;
      g_cfgSrvGrp = g_cfgIpInfo = g_cfgCopyIpBtn = g_cfgRefreshIpBtn = nullptr;
      g_cfgOpenLayoutBtn = g_cfgOpenMachinesBtn = nullptr;
      g_cfgCliGrp = g_serverLbl = g_serverHost = g_cliTarget = g_cliIdentity = g_cliScreen = g_cliConn = nullptr;
      g_cfgSvcGrp = g_cfgSvcStatus = g_cfgSvcBtn = g_cfgSaveBtn = g_cfgCloseBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showConfigWindow(bool switchRole, osyn::Role targetRole) {
  if (switchRole && !g_engine) {
    g_cfg.role = targetRole;
    refreshAllViews();
  }
  if (g_cfgWin && IsWindow(g_cfgWin)) {
    updateConfigWindowFromModel();
    ShowWindow(g_cfgWin, SW_RESTORE);
    SetForegroundWindow(g_cfgWin);
    return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = configWinProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyCfgWin";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    reg = true;
  }
  g_cfgWin = CreateWindowExW(
      0, L"OpenSynergyCfgWin", utf8ToWide(u8"连接配置 — 服务端 / 客户端").c_str(),
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT, CW_USEDEFAULT, S(660), S(470),
      g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  3. Screen Layout Sub-window
// ============================================================================
void relayoutLayoutWin(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  int W = std::max(S(620), int(rc.right - rc.left));
  int H = std::max(S(380), int(rc.bottom - rc.top));
  int pad = S(12);
  int cw = W - pad * 2;
  int y = pad;

  MoveWindow(g_layoutSummary, pad, y, cw, S(20), FALSE); y += S(22);
  MoveWindow(g_layoutHint, pad, y, cw, S(18), FALSE); y += S(24);

  int bottomH = S(32);
  int canvasH = std::max(S(160), H - y - pad - bottomH - S(10));
  MoveWindow(g_layout, pad, y, cw, canvasH, FALSE);
  y += canvasH + S(10);

  int lblW = S(120);
  int qbW = S(86);
  int x = pad;
  MoveWindow(g_quickLbl, x, y + S(5), lblW, S(18), FALSE); x += lblW + S(4);
  MoveWindow(g_placeLeftBtn, x, y + S(1), qbW, S(26), FALSE); x += qbW + S(6);
  MoveWindow(g_placeRightBtn, x, y + S(1), qbW, S(26), FALSE); x += qbW + S(6);
  MoveWindow(g_placeTopBtn, x, y + S(1), qbW, S(26), FALSE); x += qbW + S(6);
  MoveWindow(g_placeBottomBtn, x, y + S(1), qbW, S(26), FALSE);

  int saveW = S(84), machW = S(118);
  MoveWindow(g_layoutSaveBtn, pad + cw - saveW, y + S(1), saveW, S(26), FALSE);
  MoveWindow(g_layoutMachinesBtn, pad + cw - saveW - S(8) - machW, y + S(1), machW, S(26), FALSE);

  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void updateLayoutWindowState() {
  if (!g_layoutWin || !IsWindow(g_layoutWin)) return;
  size_t total = g_cfg.screens.size();
  size_t online = g_connectedNames.size();
  std::string focus = u8"未启动";
  if (g_engine && g_cfg.role == osyn::Role::Server) {
    focus = g_activeScreen.empty() ? (std::string(u8"本机 (") + g_cfg.name + ")") : g_activeScreen;
  }
  char buf[320];
  std::snprintf(buf, sizeof(buf), u8"共 %u 台屏幕 · 在线被控机 %u 台 · 当前焦点：%s%s",
                unsigned(total), unsigned(online), focus.c_str(),
                g_cfg.role == osyn::Role::Client ? u8"（提示：当前为被控机模式，布局仅在主机模式生效）" : "");
  setTextUtf8(g_layoutSummary, buf);

  bool validClient = g_selectedIndex >= 0 &&
                     g_selectedIndex < int(g_cfg.screens.size()) &&
                     !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_placeLeftBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeRightBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeTopBtn, validClient ? TRUE : FALSE);
  EnableWindow(g_placeBottomBtn, validClient ? TRUE : FALSE);
  if (g_layout) InvalidateRect(g_layout, nullptr, FALSE);
}

LRESULT CALLBACK layoutWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_layoutWin = hwnd;
      g_layoutSummary = mkLabel(hwnd, "", g_boldFont);
      g_layoutHint = mkLabel(hwnd, osyn::ui::kServerLayoutHint, g_smallFont);

      static bool regCanvas = false;
      if (!regCanvas) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = layoutCanvasProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"OpenSynergyLayout";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        regCanvas = true;
      }
      g_layout = CreateWindowExW(WS_EX_CLIENTEDGE, L"OpenSynergyLayout", L"", WS_CHILD | WS_VISIBLE,
                                 0, 0, 400, 260, hwnd, nullptr, nullptr, nullptr);
      addTooltip(hwnd, g_layout, osyn::ui::kTooltipLayoutCanvas);

      g_quickLbl = mkLabel(hwnd, u8"选中屏幕快捷定位：", g_smallFont);
      g_placeLeftBtn = mkButton(hwnd, kIdPlaceLeft, u8"← 放主机左", osyn::ui::kTooltipQuickPlace);
      g_placeRightBtn = mkButton(hwnd, kIdPlaceRight, u8"→ 放主机右", osyn::ui::kTooltipQuickPlace);
      g_placeTopBtn = mkButton(hwnd, kIdPlaceTop, u8"↑ 放主机上", osyn::ui::kTooltipQuickPlace);
      g_placeBottomBtn = mkButton(hwnd, kIdPlaceBottom, u8"↓ 放主机下", osyn::ui::kTooltipQuickPlace);
      g_layoutMachinesBtn = mkButton(hwnd, kIdLayoutOpenMachines, u8"控制机器列表...", u8"打开控制机器列表添加或删除被控机");
      g_layoutSaveBtn = mkButton(hwnd, kIdLayoutSave, u8"保存配置", osyn::ui::kTooltipSaveConfig);

      updateLayoutWindowState();
      relayoutLayoutWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(740);
      mm->ptMinTrackSize.y = S(420);
      return 0;
    }
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) relayoutLayoutWin(hwnd);
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      if (ctrl == g_layoutHint || ctrl == g_quickLbl) {
        SetTextColor(hdc, RGB(88, 96, 106));
      } else {
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      }
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int code = HIWORD(wParam);
      if (code == BN_CLICKED) {
        if (id == kIdPlaceLeft) placeSelectedClient(osyn::Direction::Left);
        else if (id == kIdPlaceRight) placeSelectedClient(osyn::Direction::Right);
        else if (id == kIdPlaceTop) placeSelectedClient(osyn::Direction::Up);
        else if (id == kIdPlaceBottom) placeSelectedClient(osyn::Direction::Down);
        else if (id == kIdLayoutOpenMachines) showMachinesWindow();
        else if (id == kIdLayoutSave) saveConfigWithLog();
      }
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      g_layoutWin = nullptr;
      g_layoutSummary = g_layoutHint = g_layout = nullptr;
      g_quickLbl = g_placeLeftBtn = g_placeRightBtn = g_placeTopBtn = g_placeBottomBtn = nullptr;
      g_layoutMachinesBtn = g_layoutSaveBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showLayoutWindow() {
  if (g_layoutWin && IsWindow(g_layoutWin)) {
    updateLayoutWindowState();
    ShowWindow(g_layoutWin, SW_RESTORE);
    SetForegroundWindow(g_layoutWin);
    return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = layoutWinProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyLayoutWin";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    reg = true;
  }
  g_layoutWin = CreateWindowExW(
      0, L"OpenSynergyLayoutWin", utf8ToWide(u8"屏幕布局 — 主机管理").c_str(),
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT, CW_USEDEFAULT, S(840), S(540),
      g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  4. Controlled Machines List Sub-window (WC_LISTVIEW)
// ============================================================================
void updateRemoveButtonState() {
  if (!g_removeBtn) return;
  bool validClient = g_selectedIndex >= 0 &&
                     g_selectedIndex < int(g_cfg.screens.size()) &&
                     !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_removeBtn, validClient ? TRUE : FALSE);
}

void refreshMachinesList() {
  if (!g_machList || !IsWindow(g_machList)) return;
  SendMessageW(g_machList, WM_SETREDRAW, FALSE, 0);
  ListView_DeleteAllItems(g_machList);
  for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
    const auto& s = g_cfg.screens[i];
    bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
    bool isActive = g_engine && g_cfg.role == osyn::Role::Server &&
                    ((s.isHost && g_activeScreen.empty()) ||
                     (!s.isHost && g_activeScreen == s.name));

    std::wstring colName = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
    std::string st;
    if (s.isHost) st = isActive ? u8"主机 · ▶ 控制中" : u8"主机（本机）";
    else if (online) st = isActive ? u8"● 已连接 · ▶ 控制中" : u8"● 已连接";
    else st = u8"○ 等待连接";
    std::wstring colStatus = utf8ToWide(st);
    std::wstring colIp = utf8ToWide(s.ip.empty() ? (s.isHost ? g_primaryLanIp : "-") : s.ip);
    char posBuf[64], szBuf[64];
    std::snprintf(posBuf, sizeof(posBuf), "(%d, %d)", s.x, s.y);
    std::snprintf(szBuf, sizeof(szBuf), "%d x %d", s.w, s.h);
    std::wstring colPos = utf8ToWide(posBuf);
    std::wstring colSize = utf8ToWide(szBuf);

    LVITEMW item{};
    item.mask = LVIF_TEXT;
    item.iItem = int(i);
    item.iSubItem = 0;
    item.pszText = const_cast<LPWSTR>(colName.c_str());
    ListView_InsertItem(g_machList, &item);
    ListView_SetItemText(g_machList, int(i), 1, const_cast<LPWSTR>(colStatus.c_str()));
    ListView_SetItemText(g_machList, int(i), 2, const_cast<LPWSTR>(colIp.c_str()));
    ListView_SetItemText(g_machList, int(i), 3, const_cast<LPWSTR>(colPos.c_str()));
    ListView_SetItemText(g_machList, int(i), 4, const_cast<LPWSTR>(colSize.c_str()));
  }
  if (g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size())) {
    ListView_SetItemState(g_machList, g_selectedIndex, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
  }
  SendMessageW(g_machList, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(g_machList, nullptr, TRUE);
  updateRemoveButtonState();
}

void relayoutMachinesWin(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  int W = std::max(S(600), int(rc.right - rc.left));
  int H = std::max(S(360), int(rc.bottom - rc.top));
  int pad = S(12);
  int cw = W - pad * 2;
  int y = pad;

  int addGrpH = S(62);
  MoveWindow(g_machAddGrp, pad, y, cw, addGrpH, FALSE);
  {
    int ry = y + S(24);
    int nameLblW = S(82), ipLblW = S(104), addW = S(92);
    int fieldsW = std::max(S(150), cw - S(28) - nameLblW - ipLblW - addW - S(24));
    int nw = int(fieldsW * 0.52);
    int iw = fieldsW - nw;
    int ax = pad + S(14);
    MoveWindow(g_addLbl, ax, ry + S(3), nameLblW, S(18), FALSE); ax += nameLblW + S(2);
    MoveWindow(g_newName, ax, ry, nw, S(23), FALSE); ax += nw + S(10);
    MoveWindow(g_newIpLbl, ax, ry + S(3), ipLblW, S(18), FALSE); ax += ipLblW + S(2);
    MoveWindow(g_newIp, ax, ry, iw, S(23), FALSE);
    MoveWindow(g_addBtn, pad + cw - S(14) - addW, ry - S(1), addW, S(25), FALSE);
  }
  y += addGrpH + S(10);

  int bottomH = S(30);
  int listH = std::max(S(140), H - y - pad - bottomH - S(10));
  MoveWindow(g_machList, pad, y, cw, listH, FALSE);
  y += listH + S(10);

  int rmW = S(120), layW = S(124), saveW = S(90), closeW = S(78);
  MoveWindow(g_removeBtn, pad, y, rmW, S(27), FALSE);
  MoveWindow(g_machLayoutBtn, pad + rmW + S(8), y, layW, S(27), FALSE);
  MoveWindow(g_machCloseBtn, pad + cw - closeW, y, closeW, S(27), FALSE);
  MoveWindow(g_machSaveBtn, pad + cw - closeW - S(8) - saveW, y, saveW, S(27), FALSE);

  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

LRESULT CALLBACK machinesWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_machinesWin = hwnd;
      g_machAddGrp = mkGroup(hwnd, u8"添加 / 更新被控机");
      g_addLbl = mkLabel(hwnd, u8"被控机名称：");
      g_newName = mkEdit(hwnd, kIdNewName, "", 0, u8"输入被控机端的「本机名称」（须完全一致，区分大小写）");
      setCueBanner(g_newName, u8"如 MacPC（须与被控机端一致）");
      g_newIpLbl = mkLabel(hwnd, u8"备注/IP(可选)：");
      g_newIp = mkEdit(hwnd, kIdNewIp, "", 0, u8"可选备注或 IP，仅作记录；实际连接按名称匹配");
      setCueBanner(g_newIp, u8"仅记录用，可留空");
      g_addBtn = mkButton(hwnd, kIdAdd, u8"添加 / 更新", u8"添加新的被控机，或更新同名被控机备注");

      g_machList = CreateWindowExW(
          WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
          0, 0, 500, 220, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdMachList)), nullptr, nullptr);
      applyFont(g_machList, g_uiFont);
      ListView_SetExtendedListViewStyle(
          g_machList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

      auto addCol = [&](int idx, const char* title, int width) {
        std::wstring wt = utf8ToWide(title);
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<LPWSTR>(wt.c_str());
        col.cx = S(width);
        col.iSubItem = idx;
        ListView_InsertColumn(g_machList, idx, &col);
      };
      addCol(0, u8"屏幕名称", 160);
      addCol(1, u8"状态", 150);
      addCol(2, u8"备注 / IP", 165);
      addCol(3, u8"布局坐标", 115);
      addCol(4, u8"分辨率", 110);

      g_removeBtn = mkButton(hwnd, kIdRemove, u8"删除选中被控机", u8"移除当前选中的被控机（主机不可删除）");
      g_machLayoutBtn = mkButton(hwnd, kIdMachOpenLayout, u8"打开屏幕布局...", u8"在可视化画布中拖动调整屏幕位置");
      g_machSaveBtn = mkButton(hwnd, kIdMachSave, u8"保存配置", osyn::ui::kTooltipSaveConfig);
      g_machCloseBtn = mkButton(hwnd, kIdMachClose, u8"关闭");

      refreshMachinesList();
      relayoutMachinesWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(640);
      mm->ptMinTrackSize.y = S(380);
      return 0;
    }
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) relayoutMachinesWin(hwnd);
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_NOTIFY: {
      NMHDR* hdr = reinterpret_cast<NMHDR*>(lParam);
      if (hdr && hdr->idFrom == kIdMachList && hdr->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* lv = reinterpret_cast<NMLISTVIEW*>(lParam);
        if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED)) {
          g_selectedIndex = lv->iItem;
          updateRemoveButtonState();
          updateLayoutWindowState();
        }
      }
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      int code = HIWORD(wParam);
      if (id == kIdAdd && code == BN_CLICKED) {
        std::string n = getTextUtf8(g_newName), ip = getTextUtf8(g_newIp);
        if (n.empty()) {
          appendLog(u8"添加被控机失败：请先输入被控机名称（须与被控机端「本机名称」完全一致）。");
          return 0;
        }
        sanitizeConfigBeforeSaveOrStart();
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
        refreshMachinesList();
        updateLayoutWindowState();
        appendLog(replaced ? (std::string(u8"已更新被控机「") + n + u8"」的备注信息。")
                           : (std::string(u8"已添加被控机「") + n + u8"」，可在「屏幕布局」中调整位置。"));
      } else if (id == kIdRemove && code == BN_CLICKED) {
        int sel = ListView_GetNextItem(g_machList, -1, LVNI_SELECTED);
        if (sel < 0) sel = g_selectedIndex;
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
            refreshMachinesList();
            updateLayoutWindowState();
            appendLog(std::string(u8"已移除被控机「") + removedName + u8"」。");
          }
        }
      } else if (id == kIdMachOpenLayout && code == BN_CLICKED) {
        showLayoutWindow();
      } else if (id == kIdMachSave && code == BN_CLICKED) {
        saveConfigWithLog();
      } else if (id == kIdMachClose && code == BN_CLICKED) {
        DestroyWindow(hwnd);
      }
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      g_machinesWin = nullptr;
      g_machAddGrp = g_addLbl = g_newName = g_newIpLbl = g_newIp = g_addBtn = nullptr;
      g_machList = g_removeBtn = g_machLayoutBtn = g_machSaveBtn = g_machCloseBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showMachinesWindow() {
  if (g_machinesWin && IsWindow(g_machinesWin)) {
    refreshMachinesList();
    ShowWindow(g_machinesWin, SW_RESTORE);
    SetForegroundWindow(g_machinesWin);
    return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = machinesWinProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyMachinesWin";
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    reg = true;
  }
  g_machinesWin = CreateWindowExW(
      0, L"OpenSynergyMachinesWin", utf8ToWide(u8"控制机器列表 — 主机管理").c_str(),
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT, CW_USEDEFAULT, S(760), S(470),
      g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  5. Help Sub-window
// ============================================================================
LRESULT CALLBACK helpProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      std::wstring full = toCrLf(utf8ToWide(osyn::ui::kFullHelpBody)) +
                          L"\r\n\r\n" + utf8ToWide(osyn::ui::kClientGuideStepsWin) +
                          L"\r\n\r\n" + utf8ToWide(u8"当前配置文件路径：") + utf8ToWide(g_configPathDisplay);
      g_helpEdit = CreateWindowExW(
          WS_EX_CLIENTEDGE, L"EDIT", full.c_str(),
          WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
          0, 0, 620, 440, hwnd, nullptr, nullptr, nullptr);
      applyFont(g_helpEdit, g_uiFont);
      g_helpCloseBtn = CreateWindowExW(
          0, L"BUTTON", utf8ToWide(u8"我知道了").c_str(),
          WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
          0, 0, 90, 28, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdHelpClose)), nullptr, nullptr);
      applyFont(g_helpCloseBtn, g_uiFont);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(500);
      mm->ptMinTrackSize.y = S(380);
      return 0;
    }
    case WM_SIZE: {
      int cw = LOWORD(lParam), ch = HIWORD(lParam);
      int pad = S(12), btnW = S(92), btnH = S(28);
      if (g_helpEdit) MoveWindow(g_helpEdit, pad, pad, std::max(S(100), cw - pad * 2),
                                 std::max(S(80), ch - pad * 3 - btnH), FALSE);
      if (g_helpCloseBtn) MoveWindow(g_helpCloseBtn, std::max(pad, cw - pad - btnW),
                                     std::max(pad, ch - pad - btnH), btnW, btnH, FALSE);
      RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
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
    wc.style = CS_HREDRAW | CS_VREDRAW;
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
      CW_USEDEFAULT, CW_USEDEFAULT, S(680), S(560),
      g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  6. Main Window (ONLY Connection Status + Runtime Logs + Categorized Menu Bar)
// ============================================================================
HMENU buildMainMenu() {
  HMENU bar = CreateMenu();

  HMENU mService = CreatePopupMenu();
  AppendMenuW(mService, MF_STRING, kIdStart, utf8ToWide(u8"启动共享(&R)").c_str());
  AppendMenuW(mService, MF_STRING, kIdSvc, utf8ToWide(u8"启用锁屏后台服务(&L)").c_str());
  AppendMenuW(mService, MF_STRING, kIdSave, utf8ToWide(u8"保存配置(&S)").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdExit, utf8ToWide(u8"退出(&X)").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mService), utf8ToWide(u8"服务(&S)").c_str());

  HMENU mConfig = CreatePopupMenu();
  AppendMenuW(mConfig, MF_STRING, kIdMenuServerCfg, utf8ToWide(u8"服务端配置 (主机模式)...").c_str());
  AppendMenuW(mConfig, MF_STRING, kIdMenuClientCfg, utf8ToWide(u8"客户端配置 (被控机模式)...").c_str());
  AppendMenuW(mConfig, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mConfig, MF_STRING, kIdMenuClipSync, utf8ToWide(osyn::ui::kClipboardSyncLabel).c_str());
  AppendMenuW(mConfig, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mConfig, MF_STRING, kIdCopyIp, utf8ToWide(u8"复制本机局域网 IP").c_str());
  AppendMenuW(mConfig, MF_STRING, kIdRefreshIp, utf8ToWide(u8"刷新本机局域网 IP").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mConfig), utf8ToWide(u8"连接配置(&C)").c_str());

  HMENU mHost = CreatePopupMenu();
  AppendMenuW(mHost, MF_STRING, kIdMenuLayout, utf8ToWide(u8"屏幕布局...").c_str());
  AppendMenuW(mHost, MF_STRING, kIdMenuMachines, utf8ToWide(u8"控制机器列表...").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mHost), utf8ToWide(u8"主机管理(&M)").c_str());

  HMENU mHelp = CreatePopupMenu();
  AppendMenuW(mHelp, MF_STRING, kIdHelp, utf8ToWide(u8"使用说明与快速上手...").c_str());
  AppendMenuW(mHelp, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mHelp, MF_STRING, kIdAbout, utf8ToWide(u8"关于 OpenSynergy").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mHelp), utf8ToWide(u8"帮助(&H)").c_str());

  return bar;
}

void relayoutMain(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  int W = std::max(S(600), int(rc.right - rc.left));
  int H = std::max(S(380), int(rc.bottom - rc.top));
  int pad = S(12);
  int cw = W - pad * 2;
  int y = pad;

  // 1. Connection Status Group
  int statusH = S(96);
  MoveWindow(g_statusGrp, pad, y, cw, statusH, FALSE);
  {
    int startW = S(104), startH = S(28);
    int copyW = S(72), copyH = S(23);
    int rightBtnX = pad + cw - S(14) - startW;
    MoveWindow(g_startBtn, rightBtnX, y + S(20), startW, startH, FALSE);
    MoveWindow(g_copyIpBtn, pad + cw - S(14) - copyW, y + S(54), copyW, copyH, FALSE);

    int row1W = std::max(S(200), rightBtnX - (pad + S(14)) - S(10));
    int row2W = std::max(S(200), (pad + cw - S(14) - copyW) - (pad + S(14)) - S(10));
    MoveWindow(g_status, pad + S(14), y + S(24), row1W, S(20), FALSE);
    MoveWindow(g_infoLine, pad + S(14), y + S(50), row2W, S(18), FALSE);
    MoveWindow(g_subInfoLine, pad + S(14), y + S(72), cw - S(28), S(17), FALSE);
  }
  y += statusH + S(10);

  // 2. Runtime Log Group (fills remaining space)
  int logH = std::max(S(160), H - y - pad);
  MoveWindow(g_logGrp, pad, y, cw, logH, FALSE);
  {
    int clrW = S(76), cpW = S(76), btnH = S(23);
    MoveWindow(g_clearLogBtn, pad + cw - S(12) - clrW, y + S(18), clrW, btnH, FALSE);
    MoveWindow(g_copyLogBtn, pad + cw - S(12) - clrW - S(6) - cpW, y + S(18), cpW, btnH, FALSE);
    MoveWindow(g_logHint, pad + S(14), y + S(21), std::max(S(140), cw - S(28) - clrW - cpW - S(16)), S(18), FALSE);
    MoveWindow(g_log, pad + S(12), y + S(46), cw - S(24), std::max(S(80), logH - S(58)), FALSE);
  }

  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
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
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, S(360));
        SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);
      }

      // Section 1: Connection Status
      g_statusGrp = mkGroup(hwnd, u8"连接状态");
      g_status = mkLabel(hwnd, u8"● 未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）", g_boldFont);
      g_infoLine = mkLabel(hwnd, u8"本机局域网 IP：检测中...", g_uiFont);
      g_subInfoLine = mkLabel(hwnd, "", g_smallFont);
      g_startBtn = mkButton(hwnd, kIdStart, u8"启动共享", u8"启动或停止 OpenSynergy 键鼠共享服务");
      g_copyIpBtn = mkButton(hwnd, kIdCopyIp, u8"复制 IP", osyn::ui::kTooltipCopyIp);

      // Section 2: Runtime Logs
      g_logGrp = mkGroup(hwnd, u8"运行日志");
      g_logHint = mkLabel(hwnd, u8"记录连接握手、跨屏切换与异常排查信息（防防火墙拦截请放行主机 TCP 端口）", g_smallFont);
      g_copyLogBtn = mkButton(hwnd, kIdCopyLog, u8"复制日志", u8"复制全部运行日志到剪贴板");
      g_clearLogBtn = mkButton(hwnd, kIdClearLog, u8"清空日志", u8"清空当前显示的运行日志");
      g_log = mkEdit(hwnd, kIdLog, "", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      applyFont(g_log, g_monoFont ? g_monoFont : g_uiFont);
      SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);

      refreshLanIps(false);
      refreshAllViews();
      relayoutMain(hwnd);
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(640);
      mm->ptMinTrackSize.y = S(420);
      return 0;
    }
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) relayoutMain(hwnd);
      return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      if (ctrl == g_status) {
        SetTextColor(hdc, g_statusColor);
      } else if (ctrl == g_subInfoLine || ctrl == g_logHint) {
        SetTextColor(hdc, RGB(88, 96, 106));
      } else {
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      }
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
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
                refreshMachinesList();
                updateLayoutWindowState();
                break;
              }
            }
          }
        }
        updateStatusDisplay();
      } else {
        refreshServiceStatus(false);
      }
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wParam);
      switch (id) {
        case kIdStart:
          startStop();
          break;
        case kIdSvc:
          toggleLockScreenService(hwnd);
          break;
        case kIdSave:
          saveConfigWithLog();
          break;
        case kIdExit:
          DestroyWindow(hwnd);
          break;
        case kIdMenuServerCfg:
          showConfigWindow(true, osyn::Role::Server);
          break;
        case kIdMenuClientCfg:
          showConfigWindow(true, osyn::Role::Client);
          break;
        case kIdMenuClipSync:
          if (!g_engine) {
            g_cfg.clipboardSync = !g_cfg.clipboardSync;
            refreshAllViews();
          }
          break;
        case kIdCopyIp:
          if (!g_primaryLanIp.empty()) {
            copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp));
            appendLog(std::string(u8"已复制本机局域网 IP：") + g_primaryLanIp);
          }
          break;
        case kIdRefreshIp:
          refreshLanIps(true);
          break;
        case kIdMenuLayout:
          showLayoutWindow();
          break;
        case kIdMenuMachines:
          showMachinesWindow();
          break;
        case kIdHelp:
          showHelpWindow();
          break;
        case kIdAbout:
          MessageBoxW(
              hwnd,
              utf8ToWide(std::string(u8"OpenSynergy 0.1.0\n") + osyn::ui::kAppSubtitle +
                         u8"\n\n配置文件：" + g_configPathDisplay).c_str(),
              utf8ToWide(u8"关于 OpenSynergy").c_str(),
              MB_OK | MB_ICONINFORMATION);
          break;
        case kIdCopyLog: {
          int len = GetWindowTextLengthW(g_log);
          if (len > 0) {
            std::wstring buf(size_t(len) + 1, L'\0');
            GetWindowTextW(g_log, &buf[0], len + 1);
            buf.resize(size_t(len));
            copyTextToClipboard(hwnd, buf);
          }
          break;
        }
        case kIdClearLog:
          SetWindowTextW(g_log, L"");
          break;
        default: break;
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
      if (g_cfgWin && IsWindow(g_cfgWin)) DestroyWindow(g_cfgWin);
      if (g_layoutWin && IsWindow(g_layoutWin)) DestroyWindow(g_layoutWin);
      if (g_machinesWin && IsWindow(g_machinesWin)) DestroyWindow(g_machinesWin);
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
  {
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
      g_dpi = GetDeviceCaps(screenDc, LOGPIXELSX);
      if (g_dpi < 96) g_dpi = 96;
      ReleaseDC(nullptr, screenDc);
    }
  }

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
    if (smallLf.lfHeight < 0) smallLf.lfHeight = std::min<LONG>(-S(11), smallLf.lfHeight + 1);
    g_smallFont = CreateFontIndirectW(&smallLf);
  }
  if (!g_uiFont) g_uiFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  if (!g_boldFont) g_boldFont = g_uiFont;
  if (!g_smallFont) g_smallFont = g_uiFont;
  g_monoFont = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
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
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = mainProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"OpenSynergyMain";
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassExW(&wc)) return 1;

  g_menuBar = buildMainMenu();
  g_main = CreateWindowExW(
      0, L"OpenSynergyMain", utf8ToWide(u8"OpenSynergy — 跨系统键鼠共享").c_str(),
      WS_OVERLAPPEDWINDOW,
      CW_USEDEFAULT, CW_USEDEFAULT, S(800), S(540),
      nullptr, g_menuBar, GetModuleHandleW(nullptr), nullptr);
  if (!g_main) return 1;

  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  refreshServiceStatus(true);
  ShowWindow(g_main, nCmdShow);
  UpdateWindow(g_main);

  appendLog(std::string(u8"OpenSynergy 已就绪。配置文件：") + g_configPathDisplay);
  appendLog(std::string(u8"本机局域网 IP：") +
            (g_allLanIps.empty() ? std::string(u8"未检测到") : g_allLanIps) +
            u8"（请通过顶部菜单「连接配置」「主机管理」「帮助」进行设置与查看说明）");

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
