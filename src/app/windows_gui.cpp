// OpenSynergy Windows GUI (Win32/GDI Unicode, Windows 7 SP1 x86 & Win10/11 x64 compatible).
// Features:
// - ComCtl32 v6 manifest + embedded app icon + System Tray (Shell_NotifyIconW) + close-to-tray
// - Bilingual zh-CN / en-US UI via shared I18n & GuiModel
// - E2E Noise_XX encryption fingerprint & PIN pairing + one-click client approval banner
// - LAN Auto-Discovery browser in Config window
// - Per-client Ctrl<->Cmd swap, scroll inversion, cursor speed scale
// - Anti-accident dead corners / edge delay / require-mod / double-tap & hotkeys
// - Streaming clipboard progress/cancel, per-type filters, lazy pull, log export
// - Windows Lock-Screen service install / start / stop / uninstall controls
// - Multi-monitor visualization inside Layout Canvas
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include "Config.h"
#include "Discovery.h"
#include "Engine.h"
#include "GuiHelpText.h"
#include "GuiModel.h"
#include "I18n.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include "windows/WinService.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

using osyn::i18n::tr;

namespace {

int g_dpi = 96;
int S(int px) { return MulDiv(px, g_dpi, 96); }

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}
std::wstring utf8ToWide(const char* s) { return s ? utf8ToWide(std::string(s)) : L""; }
std::wstring wTr(const char* zh, const char* en) { return utf8ToWide(tr(zh, en)); }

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

void setTextW(HWND h, const std::wstring& s) { if (h) SetWindowTextW(h, s.c_str()); }
void setTextUtf8(HWND h, const std::string& s) { setTextW(h, utf8ToWide(s)); }

void copyTextToClipboard(HWND owner, const std::wstring& text) {
  if (!OpenClipboard(owner)) return;
  EmptyClipboard();
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (mem) {
    void* dst = GlobalLock(mem);
    if (dst) { std::memcpy(dst, text.c_str(), bytes); GlobalUnlock(mem); SetClipboardData(CF_UNICODETEXT, mem); }
    else GlobalFree(mem);
  }
  CloseClipboard();
}

// ---- Global handles & state ----
HICON g_appIcon = nullptr;
HICON g_appIconSmall = nullptr;
std::atomic<HWND> g_main{nullptr};
HMENU g_menuBar = nullptr;
HWND g_tooltip = nullptr;
HFONT g_uiFont = nullptr, g_boldFont = nullptr, g_smallFont = nullptr, g_monoFont = nullptr;
bool g_trayAdded = false;
bool g_quitting = false;
UINT g_msgTaskbarCreated = 0;

// Main window
HWND g_statusGrp = nullptr, g_status = nullptr, g_infoLine = nullptr, g_subInfoLine = nullptr;
HWND g_startBtn = nullptr, g_copyIpBtn = nullptr, g_mainLangCombo = nullptr;
HWND g_approveGrp = nullptr, g_approveLbl = nullptr, g_approveAllowBtn = nullptr, g_approveRejectBtn = nullptr;
HWND g_clipGrp = nullptr, g_clipLbl = nullptr, g_clipActBtn = nullptr;
HWND g_logGrp = nullptr, g_logHint = nullptr, g_logLevel = nullptr;
HWND g_exportLogBtn = nullptr, g_copyLogBtn = nullptr, g_clearLogBtn = nullptr, g_log = nullptr;
COLORREF g_statusColor = RGB(96, 96, 96);
std::string g_pendingApproveName;
std::string g_pendingApproveFp;
bool g_showApproveBanner = false;
bool g_showClipBanner = false;
bool g_startFailed = false;
std::atomic<bool> g_svcOpBusy{false};

// Config sub-window
HWND g_cfgWin = nullptr;
HWND g_cfgRoleGrp = nullptr, g_roleServer = nullptr, g_roleClient = nullptr, g_roleDesc = nullptr;
HWND g_nameLbl = nullptr, g_name = nullptr, g_portLbl = nullptr, g_port = nullptr;
HWND g_backendLbl = nullptr, g_backend = nullptr;
HWND g_cfgSrvGrp = nullptr, g_cfgIpInfo = nullptr, g_cfgCopyIpBtn = nullptr, g_cfgRefreshIpBtn = nullptr;
HWND g_cfgOpenLayoutBtn = nullptr, g_cfgOpenMachinesBtn = nullptr;
HWND g_cfgCliGrp = nullptr, g_serverLbl = nullptr, g_serverHost = nullptr, g_cliConn = nullptr;
HWND g_discLbl = nullptr, g_discCombo = nullptr, g_discScanBtn = nullptr, g_discUseBtn = nullptr;
COLORREF g_cliConnColor = RGB(96, 96, 96);

HWND g_cfgSecGrp = nullptr, g_chkEncrypt = nullptr, g_chkReqPair = nullptr, g_pinLbl = nullptr, g_pinEdit = nullptr;
HWND g_chkDiscovery = nullptr, g_fpLbl = nullptr;

HWND g_cfgBehavGrp = nullptr;
HWND g_clipSync = nullptr, g_clipMaxLbl = nullptr, g_clipMaxEdit = nullptr;
HWND g_chkClipText = nullptr, g_chkClipImg = nullptr, g_chkClipFile = nullptr, g_chkClipLazy = nullptr;
HWND g_dcLbl = nullptr, g_dcEdit = nullptr, g_delayLbl = nullptr, g_delayEdit = nullptr;
HWND g_chkReqMod = nullptr, g_chkDoubleTap = nullptr, g_chkHotkeys = nullptr, g_chkDragDrop = nullptr;
HWND g_chkWake = nullptr, g_chkCue = nullptr, g_chkAutoStart = nullptr, g_chkLaunchLogin = nullptr, g_chkCloseTray = nullptr;
HWND g_cfgLangLbl = nullptr, g_cfgLangCombo = nullptr, g_cfgLangHint = nullptr;

HWND g_cfgSvcGrp = nullptr, g_chkUseWinSvc = nullptr, g_cfgSvcStatus = nullptr, g_cfgSvcBtn = nullptr, g_cfgSvcUninstBtn = nullptr;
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
HWND g_machList = nullptr;
HWND g_machOptGrp = nullptr, g_optSwap = nullptr, g_optInvV = nullptr, g_optInvH = nullptr;
HWND g_optScaleLbl = nullptr, g_optScaleCombo = nullptr;
HWND g_removeBtn = nullptr, g_machLayoutBtn = nullptr, g_machSaveBtn = nullptr, g_machCloseBtn = nullptr;

// Help sub-window
HWND g_helpWin = nullptr, g_helpEdit = nullptr, g_helpCloseBtn = nullptr;

// App state
osyn::AppConfig g_cfg;
osyn::Engine* g_engine = nullptr;
osyn::LanDiscovery g_uiDiscovery;
std::vector<osyn::DiscoveredServer> g_cachedDiscovered;
std::set<std::string> g_connectedNames;
std::string g_activeScreen;
std::string g_configPathUtf8;
std::string g_primaryLanIp;
std::string g_allLanIps;
int g_localScreenW = 1920, g_localScreenH = 1080;
int g_selectedIndex = -1;
bool g_syncingUI = false;
osyn::ServiceState g_lastSvcState = osyn::ServiceState::NotInstalled;
osyn::ServiceRuntimeStatus g_svcStatus;
uint64_t g_svcLogOffset = 0;
bool g_svcLogInitialized = false;
DWORD g_lastSvcCheckTick = 0;

LONG WINAPI unhandledCrashFilter(EXCEPTION_POINTERS* ep) {
  wchar_t tmpDir[MAX_PATH] = {};
  DWORD n = GetTempPathW(MAX_PATH, tmpDir);
  if (n == 0 || n >= MAX_PATH - 32) return EXCEPTION_CONTINUE_SEARCH;
  std::wstring path = std::wstring(tmpDir, n) + L"OpenSynergy-crash.log";
  HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    char buf[256];
    int len = std::snprintf(buf, sizeof(buf),
                            "%04u-%02u-%02u %02u:%02u:%02u OpenSynergy.exe crash: code=0x%08lX addr=%p\r\n",
                            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                            static_cast<unsigned long>(code), addr);
    if (len > 0) {
      DWORD written = 0;
      WriteFile(f, buf, DWORD(len), &written, nullptr);
    }
    CloseHandle(f);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

const UINT_PTR kTimerStatus = 1;
const UINT kMsgLog = WM_USER + 100;
const UINT kMsgTray = WM_USER + 101;
const UINT kMsgSvcDone = WM_USER + 102;

struct SvcOpResult {
  bool ok = false;
  std::string message;
};

enum {
  kIdStart = 100, kIdReturnHost, kIdSvc, kIdSvcUninst, kIdSave, kIdExit, kIdShowMain,
  kIdMenuSettings, kIdMenuServerCfg, kIdMenuClientCfg, kIdMenuClipSync, kIdCopyIp, kIdRefreshIp,
  kIdLangAuto, kIdLangZh, kIdLangEn, kIdMainLang, kIdCfgLang,
  kIdMenuLayout, kIdMenuMachines, kIdHelp, kIdAbout,
  kIdApproveAllow, kIdApproveReject, kIdClipAct,
  kIdLog, kIdLogLevel, kIdExportLog, kIdCopyLog, kIdClearLog,
  kIdRoleServer, kIdRoleClient, kIdName, kIdPort, kIdServerHost, kIdBackend,
  kIdDiscCombo, kIdDiscScan, kIdDiscUse,
  kIdEncrypt, kIdReqPair, kIdPin, kIdDiscovery,
  kIdClipSync, kIdClipMax, kIdClipText, kIdClipImg, kIdClipFile, kIdClipLazy,
  kIdDeadCorner, kIdDelay, kIdReqMod, kIdDoubleTap, kIdHotkeys, kIdDragDrop,
  kIdWake, kIdCue, kIdAutoStart, kIdLaunchLogin, kIdCloseTray,
  kIdCfgCopyIp, kIdCfgRefreshIp, kIdCfgOpenLayout, kIdCfgOpenMachines,
  kIdUseWinSvc, kIdCfgSvc, kIdCfgSvcUninst, kIdCfgSave, kIdCfgClose,
  kIdPlaceLeft, kIdPlaceRight, kIdPlaceTop, kIdPlaceBottom, kIdLayoutOpenMachines, kIdLayoutSave,
  kIdNewName, kIdNewIp, kIdAdd, kIdMachList,
  kIdOptSwap, kIdOptInvV, kIdOptInvH, kIdOptScale,
  kIdRemove, kIdMachOpenLayout, kIdMachSave, kIdMachClose,
  kIdHelpClose
};

void showConfigWindow(bool switchRole, osyn::Role targetRole);
void showLayoutWindow();
void showMachinesWindow();
void showHelpWindow();
void saveConfigWithLog();
void startForegroundEngine();
void startStop();
void toggleLockScreenService(HWND hwnd);
void uninstallLockScreenService(HWND hwnd);
void refreshAllViews();
void syncMenuStates();
void updateMainSummary();
void updateConfigWindowFromModel();
void updateLayoutWindowState();
void refreshMachinesList();
void relayoutMain(HWND hwnd);
void relayoutConfigWin(HWND hwnd);
void relayoutLayoutWin(HWND hwnd);
void relayoutMachinesWin(HWND hwnd);
HMENU buildMainMenu();
void rebuildMainMenu(HWND hwnd);
void rebuildLangCombos();
void syncLangComboSelection();
void applyLocalizedTexts();
void setLanguagePreference(const std::string& pref);

void applyFont(HWND h, HFONT f) { if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE); }

void addTooltip(HWND owner, HWND target, const char* utf8Text) {
  if (!g_tooltip || !target || !utf8Text) return;
  std::wstring w = utf8ToWide(utf8Text);
  TOOLINFOW ti{};
  ti.cbSize = sizeof(ti);
  ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
  ti.hwnd = owner;
  ti.uId = reinterpret_cast<UINT_PTR>(target);
  ti.lpszText = const_cast<LPWSTR>(w.c_str());
  SendMessageW(g_tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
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
HWND mkCheck(HWND parent, int id, const char* title) {
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                           0, 0, 140, 20, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  return h;
}
HWND mkRadio(HWND parent, int id, const char* title, bool firstInGroup) {
  DWORD st = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | (firstInGroup ? WS_GROUP : 0);
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(), st,
                           0, 0, 180, 20, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  return h;
}
HWND mkEdit(HWND parent, int id, const char* text, DWORD extraStyle = 0) {
  HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                           0, 0, 100, 22, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  return h;
}
HWND mkLabel(HWND parent, const char* text, HFONT font = nullptr) {
  HWND h = CreateWindowExW(0, L"STATIC", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS,
                           0, 0, 100, 18, parent, nullptr, nullptr, nullptr);
  applyFont(h, font ? font : g_uiFont);
  return h;
}
void showGroup(HWND const* ctrls, size_t count, bool visible) {
  int cmd = visible ? SW_SHOW : SW_HIDE;
  for (size_t i = 0; i < count; ++i) if (ctrls[i]) ShowWindow(ctrls[i], cmd);
}

void appendLog(const std::string& line) {
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (!mainHwnd) return;
  std::wstring* copy = new std::wstring(utf8ToWide(line) + L"\r\n");
  if (!PostMessageW(mainHwnd, kMsgLog, reinterpret_cast<WPARAM>(copy), 0)) delete copy;
}

void setStatusText(const std::string& text, COLORREF col) {
  g_statusColor = col;
  setTextUtf8(g_status, text);
  if (g_status) InvalidateRect(g_status, nullptr, TRUE);
}

std::string selfExePathUtf8() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return (n > 0 && n < MAX_PATH) ? wideToUtf8(std::wstring(buf, n)) : "OpenSynergy.exe";
}

std::string cliExePathSiblingUtf8() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return "open-synergy-cli.exe";
  std::wstring p(buf, n);
  size_t pos = p.find_last_of(L"\\/");
  std::wstring cli = (pos == std::wstring::npos) ? L"open-synergy-cli.exe" : (p.substr(0, pos + 1) + L"open-synergy-cli.exe");
  return wideToUtf8(cli);
}

// ---- System Tray ----
void updateTrayIcon(HWND hwnd) {
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd;
  nid.uID = 1;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kMsgTray;
  nid.hIcon = g_appIconSmall ? g_appIconSmall : (g_appIcon ? g_appIcon : LoadIconW(nullptr, IDI_APPLICATION));
  std::string tip = "OpenSynergy";
  if (g_engine) {
    if (g_cfg.role == osyn::Role::Server) {
      tip += tr(" [主机运行中]", " [Host Running]");
    } else {
      tip += g_engine->connected() ? tr(" [已连接]", " [Connected]") : tr(" [连接中...]", " [Connecting...]");
    }
  } else if (g_lastSvcState == osyn::ServiceState::Running) {
    if (g_svcStatus.valid && g_svcStatus.role == "client") {
      tip += g_svcStatus.connected ? tr(" [锁屏服务·已连接]", " [Service·Connected]")
                                   : tr(" [锁屏服务·连接中...]", " [Service·Connecting...]");
    } else {
      tip += tr(" [锁屏服务运行中]", " [Lock-Screen Service]");
    }
  } else {
    tip += tr(" [未启动]", " [Stopped]");
  }
  std::wstring wtip = utf8ToWide(tip);
  wcsncpy(nid.szTip, wtip.c_str(), 127);
  nid.szTip[127] = L'\0';
  if (g_trayAdded) {
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) {
      g_trayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    }
  } else {
    g_trayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
  }
}

void removeTrayIcon(HWND hwnd) {
  if (!g_trayAdded) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = hwnd;
  nid.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &nid);
  g_trayAdded = false;
}

void showTrayMenu(HWND hwnd) {
  HMENU m = CreatePopupMenu();
  bool running = (g_engine != nullptr || g_lastSvcState == osyn::ServiceState::Running);
  AppendMenuW(m, MF_STRING, kIdShowMain, wTr("显示主窗口", "Show Main Window").c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdStart, running ? wTr("停止共享", "Stop Sharing").c_str() : wTr("启动共享", "Start Sharing").c_str());
  if (g_engine && g_cfg.role == osyn::Role::Server) {
    AppendMenuW(m, MF_STRING, kIdReturnHost, wTr("切回主机", "Return to Host").c_str());
  }
  AppendMenuW(m, MF_STRING | (g_cfg.clipboardSync ? MF_CHECKED : 0), kIdMenuClipSync, wTr("同步剪贴板", "Clipboard Sync").c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdMenuLayout, wTr("屏幕布局...", "Screen Layout...").c_str());
  AppendMenuW(m, MF_STRING, kIdMenuSettings, wTr("连接与高级配置...", "Settings...").c_str());
  HMENU mLang = CreatePopupMenu();
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "auto" ? MF_CHECKED : 0), kIdLangAuto, wTr("跟随系统 (Auto)", "System Auto").c_str());
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "zh" ? MF_CHECKED : 0), kIdLangZh, L"\u7B80\u4F53\u4E2D\u6587");
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "en" ? MF_CHECKED : 0), kIdLangEn, L"English");
  AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(mLang), wTr("语言 / Language", "Language / 语言").c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdExit, wTr("退出 OpenSynergy", "Exit OpenSynergy").c_str());

  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(hwnd);
  TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
  PostMessageW(hwnd, WM_NULL, 0, 0);
  DestroyMenu(m);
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
  if (g_cfgWin && IsWindow(g_cfgWin)) {
    if (g_cfgIpInfo) {
      setTextUtf8(g_cfgIpInfo, std::string(tr("本机局域网 IP：", "Local LAN IP: ")) +
                               (g_allLanIps.empty() ? tr("未检测到", "Not detected") : g_allLanIps));
    }
    if (g_cfgCopyIpBtn) EnableWindow(g_cfgCopyIpBtn, g_primaryLanIp.empty() ? FALSE : TRUE);
  }
  updateMainSummary();
  syncMenuStates();
  if (logResult) appendLog(std::string(tr("已刷新本机局域网 IP：", "Refreshed LAN IP: ")) + (g_allLanIps.empty() ? "None" : g_allLanIps));
}

void syncMenuStates() {
  if (!g_menuBar) return;
  bool svcRunning = (g_lastSvcState == osyn::ServiceState::Running);
  bool running = (g_engine != nullptr || svcRunning);
  bool busy = g_svcOpBusy.load(std::memory_order_acquire);
  ModifyMenuW(g_menuBar, kIdStart, MF_BYCOMMAND | MF_STRING, kIdStart,
              running ? wTr("停止共享(&R)", "Stop Sharing(&R)").c_str() : wTr("启动共享(&R)", "Start Sharing(&R)").c_str());
  EnableMenuItem(g_menuBar, kIdStart, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));

  std::wstring svcLabel = svcRunning
                              ? wTr("停止锁屏后台服务(&L)", "Stop Lock-Screen Service(&L)")
                              : ((g_lastSvcState == osyn::ServiceState::Stopped)
                                     ? wTr("启动锁屏后台服务(&L)", "Start Lock-Screen Service(&L)")
                                     : wTr("启用锁屏后台服务(&L)", "Enable Lock-Screen Service(&L)"));
  ModifyMenuW(g_menuBar, kIdSvc, MF_BYCOMMAND | MF_STRING, kIdSvc, svcLabel.c_str());
  EnableMenuItem(g_menuBar, kIdSvc, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
  EnableMenuItem(g_menuBar, kIdSvcUninst, MF_BYCOMMAND | ((!busy && g_lastSvcState != osyn::ServiceState::NotInstalled) ? MF_ENABLED : MF_GRAYED));

  CheckMenuItem(g_menuBar, kIdMenuClipSync, MF_BYCOMMAND | (g_cfg.clipboardSync ? MF_CHECKED : MF_UNCHECKED));
  EnableMenuItem(g_menuBar, kIdCopyIp, MF_BYCOMMAND | (g_primaryLanIp.empty() ? MF_GRAYED : MF_ENABLED));
  CheckMenuItem(g_menuBar, kIdLangAuto, MF_BYCOMMAND | (g_cfg.language == "auto" ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_menuBar, kIdLangZh, MF_BYCOMMAND | (g_cfg.language == "zh" ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_menuBar, kIdLangEn, MF_BYCOMMAND | (g_cfg.language == "en" ? MF_CHECKED : MF_UNCHECKED));
  DrawMenuBar(g_main);
  syncLangComboSelection();

  if (g_startBtn) {
    setTextUtf8(g_startBtn, running ? tr("停止共享", "Stop Sharing") : tr("启动共享", "Start Sharing"));
    EnableWindow(g_startBtn, busy ? FALSE : TRUE);
  }
  if (g_main) updateTrayIcon(g_main);
}

void updateMainSummary() {
  if (!g_infoLine) return;
  std::string ipDisp = g_allLanIps.empty() ? tr("未检测到", "None") : g_allLanIps;
  std::string line;
  if (g_cfg.role == osyn::Role::Server) {
    line = std::string(tr("模式：主机 (Server)  |  本机：", "Role: Host  |  Name: ")) + g_cfg.name +
           tr("  |  端口：", "  |  Port: ") + std::to_string(g_cfg.port) + "  |  IP: " + ipDisp;
  } else {
    std::string dispHost = g_cfg.serverHost;
    int dispPort = g_cfg.serverPort;
    if (g_engine) {
      auto ep = g_engine->connectedServerEndpoint();
      if (!ep.first.empty()) { dispHost = ep.first; dispPort = ep.second; }
    } else if (g_lastSvcState == osyn::ServiceState::Running && g_svcStatus.valid && !g_svcStatus.serverHost.empty()) {
      dispHost = g_svcStatus.serverHost;
      dispPort = g_svcStatus.serverPort;
    }
    line = std::string(tr("模式：被控机 (Client)  |  本机：", "Role: Client  |  Name: ")) + g_cfg.name +
           tr("  |  主机：", "  |  Host: ") + dispHost + ":" + std::to_string(dispPort) +
           "  |  IP: " + ipDisp;
  }
  setTextUtf8(g_infoLine, line);

  if (g_subInfoLine) {
    std::string svcStr = (g_lastSvcState == osyn::ServiceState::Running)
                             ? tr("锁屏服务：运行中", "LockSvc: Running")
                             : (g_lastSvcState == osyn::ServiceState::Stopped ? tr("锁屏服务：已停止", "LockSvc: Stopped")
                                                                              : tr("锁屏服务：未安装", "LockSvc: Off"));
    std::string clipStr = g_cfg.clipboardSync ? tr("剪贴板：开", "Clip: On") : tr("剪贴板：关", "Clip: Off");
    std::string secStr = g_cfg.encryptionEnabled ? tr("Noise_XX 加密", "Noise_XX E2E") : tr("明文", "Plaintext");
    if (g_engine && g_cfg.encryptionEnabled) {
      std::string fp = g_engine->localFingerprint();
      std::string pin = g_engine->activePairingPin();
      if (!fp.empty()) secStr = "E2E FP:" + fp;
      if (!pin.empty() && g_cfg.requirePairing && g_cfg.role == osyn::Role::Server) secStr += " · PIN:" + pin;
    } else if (g_lastSvcState == osyn::ServiceState::Running && g_svcStatus.valid && g_cfg.encryptionEnabled) {
      if (!g_svcStatus.fingerprint.empty()) secStr = "E2E FP:" + g_svcStatus.fingerprint;
      if (!g_svcStatus.pin.empty() && g_cfg.requirePairing && g_svcStatus.role == "server") {
        secStr += " · PIN:" + g_svcStatus.pin;
      }
    }
    setTextUtf8(g_subInfoLine, svcStr + "  |  " + clipStr + "  |  " + secStr);
  }
}

void refreshDiscoveredCombo() {
  if (!g_cfgWin || !IsWindow(g_cfgWin) || !g_discCombo || !IsWindow(g_discCombo)) return;
  if (SendMessageW(g_discCombo, CB_GETDROPPEDSTATE, 0, 0) != FALSE) return;
  auto list = g_engine ? g_engine->discoveredServers() : g_uiDiscovery.servers();
  bool same = (list.size() == g_cachedDiscovered.size());
  for (size_t i = 0; same && i < list.size(); ++i) {
    if (list[i].name != g_cachedDiscovered[i].name ||
        list[i].ip != g_cachedDiscovered[i].ip ||
        list[i].tcpPort != g_cachedDiscovered[i].tcpPort ||
        list[i].encrypted != g_cachedDiscovered[i].encrypted ||
        list[i].requirePairing != g_cachedDiscovered[i].requirePairing) {
      same = false;
    }
  }
  if (same && SendMessageW(g_discCombo, CB_GETCOUNT, 0, 0) > 0) {
    if (g_discUseBtn) EnableWindow(g_discUseBtn, (!list.empty() && g_engine == nullptr) ? TRUE : FALSE);
    return;
  }
  g_cachedDiscovered = list;
  int prev = int(SendMessageW(g_discCombo, CB_GETCURSEL, 0, 0));
  SendMessageW(g_discCombo, CB_RESETCONTENT, 0, 0);
  if (list.empty()) {
    std::wstring none = wTr("未发现局域网主机（点击扫描）", "No LAN hosts found (click Scan)");
    SendMessageW(g_discCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(none.c_str()));
    SendMessageW(g_discCombo, CB_SETCURSEL, 0, 0);
    if (g_discUseBtn) EnableWindow(g_discUseBtn, FALSE);
  } else {
    for (const auto& s : list) {
      std::string label = s.name + " (" + s.ip + ":" + std::to_string(s.tcpPort) + ")" +
                          (s.requirePairing ? " [PIN]" : (s.encrypted ? " [E2E]" : ""));
      std::wstring wl = utf8ToWide(label);
      SendMessageW(g_discCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wl.c_str()));
    }
    SendMessageW(g_discCombo, CB_SETCURSEL, (prev >= 0 && prev < int(list.size())) ? prev : 0, 0);
    if (g_discUseBtn) EnableWindow(g_discUseBtn, g_engine == nullptr ? TRUE : FALSE);
  }
}

void refreshServiceStatus(bool force = false) {
  DWORD now = GetTickCount();
  bool queryScm = force || (now - g_lastSvcCheckTick >= 1500);
  osyn::ServiceState st = g_lastSvcState;
  if (queryScm) {
    g_lastSvcCheckTick = now;
    st = osyn::queryWindowsServiceState();
  }
  bool changed = (st != g_lastSvcState);
  g_lastSvcState = st;

  bool busy = g_svcOpBusy.load(std::memory_order_acquire);
  if (g_cfgWin && IsWindow(g_cfgWin)) {
    if (g_cfgSvcBtn) {
      setTextUtf8(g_cfgSvcBtn, st == osyn::ServiceState::Running
                                   ? tr("停止锁屏服务", "Stop Service")
                                   : (st == osyn::ServiceState::Stopped ? tr("启动锁屏服务", "Start Service")
                                                                        : tr("启用锁屏服务", "Enable Service")));
      EnableWindow(g_cfgSvcBtn, busy ? FALSE : TRUE);
    }
    if (g_cfgSvcUninstBtn) {
      EnableWindow(g_cfgSvcUninstBtn, (!busy && st != osyn::ServiceState::NotInstalled) ? TRUE : FALSE);
    }
    if (g_cfgSvcStatus) {
      setTextUtf8(g_cfgSvcStatus, st == osyn::ServiceState::Running
                                      ? tr("状态：● 运行中（支持锁屏 / 登录界面 / UAC 控制）", "Status: Running (Lock Screen / UAC enabled)")
                                      : (st == osyn::ServiceState::Stopped ? tr("状态：○ 已安装但未运行", "Status: Installed (Stopped)")
                                                                           : tr("状态：未安装", "Status: Not installed")));
    }
  }

  if (!g_engine) {
    if (st == osyn::ServiceState::Running) {
      g_startFailed = false;
      osyn::ServiceRuntimeStatus live;
      bool hasLive = osyn::readServiceRuntimeStatus(live);
      bool statusChanged = (hasLive != g_svcStatus.valid) ||
                           (hasLive && (live.connected != g_svcStatus.connected ||
                                        live.encrypted != g_svcStatus.encrypted ||
                                        live.activeScreen != g_svcStatus.activeScreen ||
                                        live.clients != g_svcStatus.clients ||
                                        live.serverHost != g_svcStatus.serverHost ||
                                        live.serverPort != g_svcStatus.serverPort ||
                                        live.fingerprint != g_svcStatus.fingerprint ||
                                        live.desktop != g_svcStatus.desktop));
      g_svcStatus = hasLive ? live : osyn::ServiceRuntimeStatus{};

      std::vector<std::string> newLines;
      if (osyn::readNewServiceLogLines(g_svcLogOffset, newLines, !g_svcLogInitialized)) {
        for (const auto& ln : newLines) appendLog(ln);
      }
      g_svcLogInitialized = true;

      char buf[256];
      if (hasLive && live.role == "server") {
        std::set<std::string> connSet(live.clients.begin(), live.clients.end());
        bool listChanged = (connSet != g_connectedNames) || (live.activeScreen != g_activeScreen);
        g_connectedNames = std::move(connSet);
        g_activeScreen = live.activeScreen;
        std::snprintf(buf, sizeof(buf),
                      tr("● 主机运行中 · 端口 %d · 在线 %u 台 · 控制：%s（锁屏服务）",
                         "● Host Running · Port %d · %u online · Active: %s (Service)"),
                      live.boundPort, unsigned(live.clients.size()),
                      live.activeScreen.empty() ? tr("本机", "Host") : live.activeScreen.c_str());
        setStatusText(buf, RGB(22, 130, 62));
        if (listChanged) { refreshMachinesList(); updateLayoutWindowState(); }
      } else if (hasLive && live.role == "client") {
        if (live.connected) {
          std::string enc = live.encrypted ? " [E2E]" : "";
          std::snprintf(buf, sizeof(buf),
                        tr("● 已连接主机 %s:%d%s（锁屏服务）", "● Connected to %s:%d%s (Service)"),
                        live.serverHost.c_str(), live.serverPort, enc.c_str());
          setStatusText(buf, RGB(22, 130, 62));
          if (g_cfgWin && IsWindow(g_cfgWin) && g_cliConn) {
            g_cliConnColor = RGB(22, 130, 62);
            setTextUtf8(g_cliConn, buf);
          }
        } else {
          std::snprintf(buf, sizeof(buf),
                        tr("● 正在连接 %s:%d（锁屏服务·断线自动重连）...",
                           "● Connecting to %s:%d (Service)..."),
                        live.serverHost.c_str(), live.serverPort);
          setStatusText(buf, RGB(196, 108, 12));
          if (g_cfgWin && IsWindow(g_cfgWin) && g_cliConn) {
            g_cliConnColor = RGB(196, 108, 12);
            setTextUtf8(g_cliConn, buf);
          }
        }
      } else {
        setStatusText(tr("● 锁屏后台服务运行中（正在初始化工作进程...）",
                         "● Lock-Screen Service Running (starting worker...)"),
                      RGB(22, 130, 62));
      }
      if (hasLive && g_cfgWin && IsWindow(g_cfgWin) && g_fpLbl && !live.fingerprint.empty()) {
        setTextUtf8(g_fpLbl, std::string(tr("本机指纹：", "Local FP: ")) + live.fingerprint);
      }
      if (changed || force || statusChanged) { updateMainSummary(); syncMenuStates(); }
      return;
    }

    g_svcStatus = osyn::ServiceRuntimeStatus{};
    g_svcLogInitialized = false;
    g_svcLogOffset = 0;
    if (!g_startFailed) {
      setStatusText(tr("● 未启动（点击「启动共享」开始）", "● Stopped (click Start Sharing)"), RGB(96, 96, 96));
    }
    if (changed && g_cfgWin && IsWindow(g_cfgWin) && g_cliConn) {
      g_cliConnColor = RGB(96, 96, 96);
      setTextUtf8(g_cliConn, tr("连接状态：未启动", "Status: Stopped"));
    }
  }
  if (changed || force) { updateMainSummary(); syncMenuStates(); }
}

void updateStatusDisplay() {
  if (!g_engine) return;
  bool needRelayout = false;

  // Clipboard progress / lazy banner
  auto prog = g_engine->clipboardProgress();
  auto offer = g_engine->pendingClipboardOffer();
  bool showClip = prog.active || offer.available;
  if (showClip != g_showClipBanner) { g_showClipBanner = showClip; needRelayout = true; }
  if (prog.active) {
    int pct = prog.bytesTotal > 0 ? int((prog.bytesDone * 100) / prog.bytesTotal) : 0;
    std::string txt = std::string(prog.sending ? tr("发送剪贴板 → ", "Sending clipboard → ")
                                               : tr("接收剪贴板 ← ", "Receiving clipboard ← ")) +
                      prog.peer + " (" + prog.summary + "): " + std::to_string(pct) + "% (" +
                      osyn::formatBytes(prog.bytesDone) + " / " + osyn::formatBytes(prog.bytesTotal) + ")";
    setTextUtf8(g_clipLbl, txt);
    setTextUtf8(g_clipActBtn, tr("取消传输", "Cancel"));
  } else if (offer.available) {
    std::string txt = std::string(tr("按需剪贴板可用 ← ", "Lazy clipboard available ← ")) +
                      offer.from + ": " + offer.summary + " (" + osyn::formatBytes(offer.totalBytes) + ")";
    setTextUtf8(g_clipLbl, txt);
    setTextUtf8(g_clipActBtn, tr("立即拉取", "Pull Now"));
  }

  char buf[256];
  if (g_cfg.role == osyn::Role::Server) {
    auto clients = g_engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    std::string act = g_engine->activeScreen();
    bool changed = (connSet != g_connectedNames) || (act != g_activeScreen);
    g_connectedNames = std::move(connSet);
    g_activeScreen = act;

    auto reqs = g_engine->pendingClientRequests();
    bool showAppr = !reqs.empty();
    if (showAppr != g_showApproveBanner) { g_showApproveBanner = showAppr; needRelayout = true; }
    if (showAppr) {
      const auto& r = reqs.front();
      g_pendingApproveName = r.name;
      g_pendingApproveFp = r.fingerprint;
      std::string msg = std::string(tr("新设备请求加入：", "Incoming client: ")) + r.name +
                        " (" + r.ip + ", " + std::to_string(r.screenW) + "x" + std::to_string(r.screenH) +
                        ", FP:" + r.fingerprint + ")";
      setTextUtf8(g_approveLbl, msg);
    }

    if (!g_engine->captureActive() && g_cfg.backend == osyn::Backend::Real) {
      std::snprintf(buf, sizeof(buf), tr("● 主机异常（端口 %d）：键鼠钩子失败，请以管理员身份运行",
                                         "● Host error (port %d): hook failed, run as Administrator"),
                    g_engine->boundPort());
      setStatusText(buf, RGB(196, 36, 36));
    } else {
      std::snprintf(buf, sizeof(buf), tr("● 主机运行中 · 端口 %d · 在线 %u 台 · 控制：%s",
                                         "● Host Running · Port %d · %u online · Active: %s"),
                    g_engine->boundPort(), unsigned(clients.size()),
                    act.empty() ? tr("本机", "Host") : act.c_str());
      setStatusText(buf, RGB(22, 130, 62));
    }
    if (changed) refreshMachinesList();
    updateLayoutWindowState();
    syncMenuStates();
  } else {
    auto [srvHost, srvPort] = g_engine->connectedServerEndpoint();
    if (g_engine->connected()) {
      std::string enc = g_engine->connectionEncrypted() ? " [E2E]" : "";
      std::snprintf(buf, sizeof(buf), tr("● 已连接主机 %s:%d%s", "● Connected to %s:%d%s"),
                    srvHost.c_str(), srvPort, enc.c_str());
      setStatusText(buf, RGB(22, 130, 62));
      if (g_cfgWin && IsWindow(g_cfgWin) && g_cliConn) {
        g_cliConnColor = RGB(22, 130, 62);
        setTextUtf8(g_cliConn, buf);
      }
    } else {
      std::snprintf(buf, sizeof(buf), tr("● 正在连接 %s:%d（断线自动重连）...", "● Connecting to %s:%d..."),
                    srvHost.c_str(), srvPort);
      setStatusText(buf, RGB(196, 108, 12));
      if (g_cfgWin && IsWindow(g_cfgWin) && g_cliConn) {
        g_cliConnColor = RGB(196, 108, 12);
        setTextUtf8(g_cliConn, buf);
      }
    }
    updateMainSummary();
    syncMenuStates();
  }
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (needRelayout && mainHwnd) relayoutMain(mainHwnd);
}

void applyConfigWindowToModel() {
  if (!g_cfgWin || !IsWindow(g_cfgWin)) return;
  if (!g_engine) {
    g_cfg.role = (SendMessageW(g_roleClient, BM_GETCHECK, 0, 0) == BST_CHECKED) ? osyn::Role::Client : osyn::Role::Server;
    std::string nm = getTextUtf8(g_name);
    if (!nm.empty()) g_cfg.name = nm;
    int p = std::atoi(getTextUtf8(g_port).c_str());
    if (p > 0 && p <= 65535) { g_cfg.port = p; g_cfg.serverPort = p; }
    std::string host = getTextUtf8(g_serverHost);
    if (!host.empty()) g_cfg.serverHost = host;
    g_cfg.backend = (SendMessageW(g_backend, CB_GETCURSEL, 0, 0) == 1) ? osyn::Backend::Null : osyn::Backend::Real;
    g_cfg.encryptionEnabled = (SendMessageW(g_chkEncrypt, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_cfg.requirePairing = (SendMessageW(g_chkReqPair, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_cfg.pairingPin = getTextUtf8(g_pinEdit);
    g_cfg.discoveryEnabled = (SendMessageW(g_chkDiscovery, BM_GETCHECK, 0, 0) == BST_CHECKED);
  }
  g_cfg.clipboardSync = (SendMessageW(g_clipSync, BM_GETCHECK, 0, 0) == BST_CHECKED);
  int maxMB = std::atoi(getTextUtf8(g_clipMaxEdit).c_str());
  if (maxMB >= 1 && maxMB <= 1024) g_cfg.clipboardMaxMB = maxMB;
  g_cfg.clipSyncText = (SendMessageW(g_chkClipText, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.clipSyncImage = (SendMessageW(g_chkClipImg, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.clipSyncFiles = (SendMessageW(g_chkClipFile, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.clipLazy = (SendMessageW(g_chkClipLazy, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.deadCornerPx = std::clamp(std::atoi(getTextUtf8(g_dcEdit).c_str()), 0, 300);
  g_cfg.switchDelayMs = std::clamp(std::atoi(getTextUtf8(g_delayEdit).c_str()), 0, 2000);
  g_cfg.switchRequireMod = (SendMessageW(g_chkReqMod, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.doubleTapEdge = (SendMessageW(g_chkDoubleTap, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.hotkeysEnabled = (SendMessageW(g_chkHotkeys, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.dragDropEnabled = (SendMessageW(g_chkDragDrop, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.wakeOnEnter = (SendMessageW(g_chkWake, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.visualSwitchCue = (SendMessageW(g_chkCue, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.autoStartSharing = (SendMessageW(g_chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.launchAtLogin = (SendMessageW(g_chkLaunchLogin, BM_GETCHECK, 0, 0) == BST_CHECKED);
  g_cfg.closeToTray = (SendMessageW(g_chkCloseTray, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkUseWinSvc) {
    g_cfg.useWindowsService = (SendMessageW(g_chkUseWinSvc, BM_GETCHECK, 0, 0) == BST_CHECKED);
  }
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;

  if (g_engine) {
    g_engine->updateLiveOptions(osyn::liveOptionsFromConfig(g_cfg));
  }
}

void sanitizeConfigBeforeSaveOrStart() {
  osyn::ui::sanitizeAppConfig(g_cfg, "WinPC");
  if (g_cfg.identityKeyPath.empty()) g_cfg.identityKeyPath = osyn::ui::defaultIdentityKeyPath(g_configPathUtf8);
}

void runElevatedServiceAsync(HWND owner, const std::string& cliUtf8, const std::string& argsUtf8,
                             const std::string& okMsg, const std::string& failPrefix,
                             bool fallbackForegroundOnCancel = false) {
  if (g_svcOpBusy.exchange(true, std::memory_order_acq_rel)) {
    appendLog(tr("已有后台服务操作正在执行，请稍候...", "A service operation is already in progress..."));
    return;
  }
  refreshServiceStatus(true);

  // Launch ShellExecuteExW("runas") / CreateProcessW on the STA UI thread to avoid
  // Windows 7 shell32/COM crashes on non-STA worker threads, then wait on hProcess asynchronously.
  void* hProc = nullptr;
  std::string launchErr;
  bool cancelled = false;
  if (!osyn::launchElevatedCli(owner, cliUtf8, argsUtf8, hProc, launchErr, cancelled)) {
    g_svcOpBusy.store(false, std::memory_order_release);
    refreshServiceStatus(true);
    if (cancelled && fallbackForegroundOnCancel) {
      int ans = MessageBoxW(
          owner,
          wTr("已取消管理员授权，无法启动锁屏后台服务。\n是否改为普通前台模式启动？（注意：普通前台模式在 Windows 锁屏和 UAC 弹窗下无法控制）",
              "UAC elevation was cancelled.\nStart in standard foreground mode instead? (Note: foreground mode cannot control the Windows Lock Screen or UAC prompts.)").c_str(),
          L"OpenSynergy", MB_YESNO | MB_ICONQUESTION);
      if (ans == IDYES) {
        startForegroundEngine();
      } else {
        appendLog(tr("已取消启动锁屏后台服务。", "Cancelled starting lock-screen service."));
      }
    } else {
      appendLog(failPrefix + launchErr);
    }
    return;
  }

  std::thread([hProc, okMsg, failPrefix]() {
    std::string err;
    bool ok = osyn::waitElevatedCliProcess(hProc, err, 25000);
    auto* res = new SvcOpResult{ok, ok ? okMsg : (failPrefix + err)};
    HWND mainHwnd = g_main.load(std::memory_order_acquire);
    if (!mainHwnd || !PostMessageW(mainHwnd, kMsgSvcDone, reinterpret_cast<WPARAM>(res), 0)) {
      g_svcOpBusy.store(false, std::memory_order_release);
      delete res;
    }
  }).detach();
}

void saveConfigWithLog() {
  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string loginErr;
  if (!osyn::ui::applyLaunchAtLogin(g_cfg.launchAtLogin, selfExePathUtf8(), loginErr) && !loginErr.empty()) {
    appendLog(std::string(tr("开机自启设置失败：", "Launch at login failed: ")) + loginErr);
  }

  std::string err;
  if (osyn::saveConfig(g_configPathUtf8, g_cfg, err)) {
    appendLog(std::string(tr("配置已保存到：", "Config saved to: ")) + g_configPathUtf8);
    if (osyn::queryWindowsServiceState() == osyn::ServiceState::Running && !g_svcOpBusy.load(std::memory_order_acquire)) {
      HWND mainHwnd = g_main.load(std::memory_order_acquire);
      int ans = MessageBoxW(
          mainHwnd,
          wTr("配置已保存。检测到「锁屏后台服务」正在运行中，是否立即重启服务以应用新配置？",
              "Config saved. Lock-Screen Service is running — restart it now to apply changes?").c_str(),
          L"OpenSynergy", MB_YESNO | MB_ICONQUESTION);
      if (ans == IDYES) {
        std::string args = "--install-service --config " + osyn::quoteWindowsArgUtf8(g_configPathUtf8);
        appendLog(tr("正在应用新配置并重启锁屏后台服务...", "Applying new config & restarting lock-screen service..."));
        runElevatedServiceAsync(mainHwnd, cliExePathSiblingUtf8(), args,
                                tr("锁屏后台服务已重启并应用新配置！", "Lock-screen service restarted with new config!"),
                                tr("重启失败：", "Restart failed: "), false);
      } else {
        appendLog(tr("提示：锁屏后台服务正在运行中，如需应用新配置请重启锁屏服务。",
                     "Note: Lock-Screen service is running; restart it to apply changes."));
      }
    }
  } else {
    appendLog(std::string(tr("保存配置失败：", "Save config failed: ")) + err);
  }
  refreshAllViews();
}

void toggleLockScreenService(HWND hwnd) {
  if (g_svcOpBusy.load(std::memory_order_acquire)) return;
  HWND owner = (hwnd && IsWindow(hwnd)) ? hwnd : g_main.load(std::memory_order_acquire);
  osyn::ServiceState st = osyn::queryWindowsServiceState();
  std::string cliUtf8 = cliExePathSiblingUtf8();

  if (st == osyn::ServiceState::Running) {
    appendLog(tr("正在停止锁屏后台服务...", "Stopping lock-screen service..."));
    runElevatedServiceAsync(owner, cliUtf8, "--stop-service",
                            tr("锁屏后台服务已停止。", "Service stopped."),
                            tr("停止失败：", "Stop failed: "), false);
    return;
  }

  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string err;
  if (!osyn::saveConfig(g_configPathUtf8, g_cfg, err)) {
    appendLog(std::string(tr("保存配置失败：", "Save failed: ")) + err);
    return;
  }
  if (g_engine) startStop();

  std::string args = "--install-service --config " + osyn::quoteWindowsArgUtf8(g_configPathUtf8);
  appendLog(tr("正在安装并启动锁屏后台服务（请允许 UAC）...", "Installing & starting lock-screen service..."));
  runElevatedServiceAsync(owner, cliUtf8, args,
                          tr("锁屏后台服务已启用！Windows 锁屏后可继续控制。", "Lock-screen service enabled! Windows remains controllable when locked."),
                          tr("启用失败：", "Enable failed: "), false);
}

void uninstallLockScreenService(HWND hwnd) {
  if (g_svcOpBusy.load(std::memory_order_acquire)) return;
  HWND owner = (hwnd && IsWindow(hwnd)) ? hwnd : g_main.load(std::memory_order_acquire);
  appendLog(tr("正在卸载锁屏后台服务...", "Uninstalling lock-screen service..."));
  runElevatedServiceAsync(owner, cliExePathSiblingUtf8(), "--uninstall-service",
                          tr("锁屏后台服务已卸载。", "Lock-screen service uninstalled."),
                          tr("卸载失败：", "Uninstall failed: "), false);
}

void startForegroundEngine() {
  if (g_engine) return;
  g_startFailed = false;
  g_engine = new osyn::Engine(g_cfg);
  if (!g_engine->start()) {
    g_startFailed = true;
    setStatusText(tr("● 启动失败（请查看运行日志）", "● Start failed (see logs)"), RGB(196, 36, 36));
    delete g_engine;
    g_engine = nullptr;
    refreshAllViews();
    return;
  }
  g_cfg.screens = g_engine->screensSnapshot();
  setTextUtf8(g_startBtn, tr("停止共享", "Stop Sharing"));
  refreshAllViews();
  updateStatusDisplay();
}

void startStop() {
  if (g_svcOpBusy.load(std::memory_order_acquire)) return;
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (g_engine) {
    g_engine->stop();
    delete g_engine;
    g_engine = nullptr;
    g_startFailed = false;
    g_connectedNames.clear();
    g_activeScreen.clear();
    g_pendingApproveName.clear();
    g_pendingApproveFp.clear();
    g_showApproveBanner = false;
    g_showClipBanner = false;
    setTextUtf8(g_startBtn, tr("启动共享", "Start Sharing"));
    setStatusText(tr("● 未启动（点击「启动共享」开始）", "● Stopped (click Start Sharing)"), RGB(96, 96, 96));
    appendLog(tr("已停止键鼠共享服务。", "Sharing stopped."));
    refreshAllViews();
    if (mainHwnd) relayoutMain(mainHwnd);
    return;
  }

  if (osyn::queryWindowsServiceState() == osyn::ServiceState::Running) {
    appendLog(tr("正在停止锁屏后台服务...", "Stopping lock-screen service..."));
    runElevatedServiceAsync(mainHwnd, cliExePathSiblingUtf8(), "--stop-service",
                            tr("已停止键鼠共享（锁屏后台服务已停止）。", "Sharing stopped (lock-screen service stopped)."),
                            tr("停止失败：", "Stop failed: "), false);
    return;
  }

  applyConfigWindowToModel();
  std::string rawServerHost = (g_cfgWin && IsWindow(g_cfgWin) && g_serverHost)
                                  ? getTextUtf8(g_serverHost)
                                  : g_cfg.serverHost;
  if (g_cfg.role == osyn::Role::Client && (rawServerHost.empty() || rawServerHost == "0.0.0.0")) {
    appendLog(tr("启动失败：请先填写或扫描选择主机 IP。", "Start failed: set or scan Host IP first."));
    showConfigWindow(false, osyn::Role::Client);
    return;
  }
  sanitizeConfigBeforeSaveOrStart();
  g_uiDiscovery.stop();

  // Default Windows mode: launch via LocalSystem lock-screen background service so Win+L / UAC stay controllable.
  if (g_cfg.useWindowsService && g_cfg.backend == osyn::Backend::Real) {
    std::string saveErr;
    if (!osyn::saveConfig(g_configPathUtf8, g_cfg, saveErr)) {
      appendLog(std::string(tr("保存配置失败：", "Save failed: ")) + saveErr);
      return;
    }
    std::string args = "--install-service --config " + osyn::quoteWindowsArgUtf8(g_configPathUtf8);
    appendLog(tr("正在以锁屏后台服务模式启动共享（请允许 UAC）...",
                 "Starting sharing via Lock-Screen Service (accept UAC)..."));
    runElevatedServiceAsync(mainHwnd, cliExePathSiblingUtf8(), args,
                            tr("共享已启动（锁屏后台服务运行中，Win+L 锁屏后仍可控制）。",
                               "Sharing started via Lock-Screen Service (controllable on Win+L lock screen)."),
                            tr("启动锁屏后台服务失败：", "Failed to start lock-screen service: "), true);
    return;
  }

  startForegroundEngine();
}

void refreshAllViews() {
  updateMainSummary();
  syncMenuStates();
  updateConfigWindowFromModel();
  refreshMachinesList();
  updateLayoutWindowState();
}

// ============================================================================
//  1. Interactive Screen Layout Canvas
// ============================================================================
osyn::ui::LayoutDragSession g_dragSession;

int legendHeightPx() { return S(26); }

osyn::ui::CanvasTransform currentWinTransform(HWND hwnd) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  return osyn::ui::computeCanvasTransform(
      g_cfg.screens, double(rc.right - rc.left),
      std::max(20.0, double(rc.bottom - rc.top - legendHeightPx())), double(S(14)));
}

LRESULT CALLBACK layoutCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND: return 1;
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
      SelectObject(dc, oldGridPen); DeleteObject(gridPen);

      auto tf = (g_dragSession.active() && g_dragSession.tf.scale > 0) ? g_dragSession.tf : currentWinTransform(hwnd);
      double scale = tf.scale;
      int ox = tf.ox, oy = tf.oy;

      HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
      SetBkMode(dc, TRANSPARENT);

      auto drawScreenCard = [&](size_t i) {
        auto& s = g_cfg.screens[i];
        bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
        bool isActive = g_engine && g_cfg.role == osyn::Role::Server &&
                        ((s.isHost && g_activeScreen.empty()) || (!s.isHost && g_activeScreen == s.name));
        bool isSelected = (int(i) == g_selectedIndex);
        bool isDragging = (int(i) == g_dragSession.draggingIndex);

        int x = pad + int((s.x - ox) * scale);
        int y = pad + int((s.y - oy) * scale);
        int w = std::max(S(28), int(s.w * scale));
        int h = std::max(S(28), int(s.h * scale));
        COLORREF fillCol = s.isHost ? RGB(43, 108, 176) : (online ? RGB(46, 143, 89) : RGB(84, 99, 112));
        COLORREF borderCol = isActive ? RGB(250, 191, 61) : ((isDragging || isSelected) ? RGB(148, 214, 255) : RGB(215, 224, 232));
        int penW = isActive ? 3 : ((isDragging || isSelected) ? 2 : 1);

        HBRUSH br = CreateSolidBrush(fillCol);
        HBRUSH oldBr = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, penW, borderCol);
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        RoundRect(dc, x, y, x + w, y + h, S(6), S(6));
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, oldBr); DeleteObject(br);

        // Multi-monitor sub-screen dividers (P2)
        if (s.monitors.size() > 1) {
          int minMx = s.monitors[0].x, minMy = s.monitors[0].y;
          for (const auto& m : s.monitors) { minMx = std::min(minMx, m.x); minMy = std::min(minMy, m.y); }
          HPEN mPen = CreatePen(PS_DOT, 1, RGB(210, 225, 240));
          HBRUSH hollow = static_cast<HBRUSH>(GetStockObject(HOLLOW_BRUSH));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, mPen));
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, hollow));
          for (const auto& m : s.monitors) {
            int mx = x + int((m.x - minMx) * scale);
            int my = y + int((m.y - minMy) * scale);
            Rectangle(dc, mx + 1, my + 1, mx + int(m.w * scale) - 1, my + int(m.h * scale) - 1);
          }
          SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(mPen);
        }

        int saved = SaveDC(dc);
        IntersectClipRect(dc, x + 2, y + 2, x + w - 2, y + h - 2);
        SetTextColor(dc, RGB(255, 255, 255));
        if (g_boldFont) SelectObject(dc, g_boldFont);
        std::wstring title = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
        RECT trRect = {x + S(7), y + S(5), x + w - S(7), y + S(24)};
        DrawTextW(dc, title.c_str(), int(title.size()), &trRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (g_smallFont) SelectObject(dc, g_smallFont);
        if (h >= S(38)) {
          std::string st = s.isHost ? tr("主机", "Host") : (online ? tr("● 在线", "● Online") : tr("○ 离线", "○ Offline"));
          char subBuf[96];
          std::snprintf(subBuf, sizeof(subBuf), "%s  ·  %dx%d", st.c_str(), s.w, s.h);
          std::wstring sub = utf8ToWide(subBuf);
          SetTextColor(dc, RGB(232, 238, 244));
          RECT sr = {x + S(7), y + S(23), x + w - S(7), y + S(40)};
          DrawTextW(dc, sub.c_str(), int(sub.size()), &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (isActive && w >= S(66) && h >= S(36)) {
          RECT pr = {x + w - S(64), y + h - S(22), x + w - S(6), y + h - S(5)};
          HBRUSH pb = CreateSolidBrush(RGB(250, 198, 70));
          FillRect(dc, &pr, pb); DeleteObject(pb);
          SetTextColor(dc, RGB(30, 24, 6));
          std::wstring badge = wTr("▶ 控制中", "▶ Active");
          DrawTextW(dc, badge.c_str(), int(badge.size()), &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        RestoreDC(dc, saved);
      };

      for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
        if (int(i) == g_dragSession.draggingIndex) continue;
        drawScreenCard(i);
      }
      if (g_dragSession.active() && size_t(g_dragSession.draggingIndex) < g_cfg.screens.size()) {
        drawScreenCard(size_t(g_dragSession.draggingIndex));
      }

      auto edges = osyn::sharedEdges(g_cfg.screens);
      if (!edges.empty()) {
        HPEN edgePen = CreatePen(PS_SOLID, std::max(3, S(4)), RGB(71, 245, 122));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, edgePen));
        for (auto& e : edges) {
          int x1 = pad + int((e.x1 - ox) * scale), y1 = pad + int((e.y1 - oy) * scale);
          int x2 = pad + int((e.x2 - ox) * scale), y2 = pad + int((e.y2 - oy) * scale);
          MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2);
        }
        SelectObject(dc, oldPen); DeleteObject(edgePen);
      }

      RECT legRc = {0, canvasH, cw, ch};
      HBRUSH legBg = CreateSolidBrush(RGB(23, 26, 33));
      FillRect(dc, &legRc, legBg); DeleteObject(legBg);
      if (g_smallFont) SelectObject(dc, g_smallFont);
      int lx = S(10), ly = canvasH + S(5);
      auto drawSwatch = [&](COLORREF col, const char* txt, bool isLine) {
        HBRUSH sb = CreateSolidBrush(col);
        RECT sr = isLine ? RECT{lx, ly + S(5), lx + S(14), ly + S(8)} : RECT{lx, ly + S(2), lx + S(10), ly + S(12)};
        FillRect(dc, &sr, sb); DeleteObject(sb);
        lx += isLine ? S(18) : S(14);
        std::wstring wt = utf8ToWide(txt);
        SetTextColor(dc, RGB(212, 218, 226));
        SIZE sz{};
        GetTextExtentPoint32W(dc, wt.c_str(), int(wt.size()), &sz);
        TextOutW(dc, lx, ly, wt.c_str(), int(wt.size()));
        lx += sz.cx + S(14);
      };
      drawSwatch(RGB(43, 108, 176), tr("★ 主机", "★ Host"), false);
      drawSwatch(RGB(46, 143, 89), tr("● 在线", "● Online"), false);
      drawSwatch(RGB(84, 99, 112), tr("○ 离线", "○ Offline"), false);
      drawSwatch(RGB(71, 245, 122), tr("可穿越边", "Shared Edge"), true);
      drawSwatch(RGB(250, 191, 61), tr("▶ 控制中", "▶ Active"), false);

      if (oldFont) SelectObject(dc, oldFont);
      BitBlt(screenDc, 0, 0, cw, ch, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp); DeleteObject(bmp); DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_LBUTTONDOWN: {
      RECT rc{}; GetClientRect(hwnd, &rc);
      if (GET_Y_LPARAM(lParam) > (rc.bottom - rc.top - legendHeightPx())) return 0;
      auto tf = currentWinTransform(hwnd);
      int hit = g_dragSession.begin(g_cfg.screens, tf, double(S(14)),
                                    double(GET_X_LPARAM(lParam)), double(GET_Y_LPARAM(lParam)),
                                    double(S(28)));
      if (hit >= 0) {
        g_selectedIndex = hit;
        SetCapture(hwnd);
      }
      updateLayoutWindowState(); refreshMachinesList();
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (g_dragSession.active() && (wParam & MK_LBUTTON)) {
        if (g_dragSession.update(g_cfg.screens, double(GET_X_LPARAM(lParam)), double(GET_Y_LPARAM(lParam)))) {
          InvalidateRect(hwnd, nullptr, FALSE);
        }
      }
      return 0;
    }
    case WM_LBUTTONUP: {
      bool wasActive = g_dragSession.active();
      bool changed = g_dragSession.finish(g_cfg.screens);
      if (wasActive && GetCapture() == hwnd) ReleaseCapture();
      if (changed && g_engine && g_cfg.role == osyn::Role::Server) {
        g_engine->updateScreens(g_cfg.screens);
      }
      if (wasActive) {
        refreshMachinesList(); updateLayoutWindowState();
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      if (g_dragSession.active()) {
        g_dragSession.cancel(g_cfg.screens);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
//  2. Config Sub-window
// ============================================================================
void relayoutConfigWin(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  int W = std::max(S(710), int(rc.right - rc.left));
  int H = std::max(S(636), int(rc.bottom - rc.top));
  int pad = S(10), cw = W - pad * 2, y = pad;

  int roleH = S(98);
  MoveWindow(g_cfgRoleGrp, pad, y, cw, roleH, FALSE);
  {
    int half = (cw - S(36)) / 2;
    MoveWindow(g_roleServer, pad + S(12), y + S(20), half, S(18), FALSE);
    MoveWindow(g_roleClient, pad + S(20) + half, y + S(20), half, S(18), FALSE);
    MoveWindow(g_roleDesc, pad + S(12), y + S(42), cw - S(24), S(16), FALSE);
    int ry = y + S(64), x = pad + S(12);
    int nLblW = S(58), pLblW = S(36), pW = S(64), bLblW = S(54), bW = S(130);
    int nW = std::max(S(100), cw - S(24) - nLblW - pLblW - pW - bLblW - bW - S(28));
    MoveWindow(g_nameLbl, x, ry + S(3), nLblW, S(18), FALSE); x += nLblW + S(2);
    MoveWindow(g_name, x, ry, nW, S(22), FALSE); x += nW + S(8);
    MoveWindow(g_portLbl, x, ry + S(3), pLblW, S(18), FALSE); x += pLblW + S(2);
    MoveWindow(g_port, x, ry, pW, S(22), FALSE); x += pW + S(8);
    MoveWindow(g_backendLbl, x, ry + S(3), bLblW, S(18), FALSE); x += bLblW + S(2);
    MoveWindow(g_backend, x, ry - S(1), bW, S(100), FALSE);
  }
  y += roleH + S(8);

  int midH = S(92);
  MoveWindow(g_cfgSrvGrp, pad, y, cw, midH, FALSE);
  {
    int refW = S(62), cpW = S(76);
    MoveWindow(g_cfgIpInfo, pad + S(12), y + S(24), cw - S(24) - refW - cpW - S(16), S(18), FALSE);
    MoveWindow(g_cfgCopyIpBtn, pad + cw - S(12) - refW - S(6) - cpW, y + S(20), cpW, S(24), FALSE);
    MoveWindow(g_cfgRefreshIpBtn, pad + cw - S(12) - refW, y + S(20), refW, S(24), FALSE);
    MoveWindow(g_cfgOpenLayoutBtn, pad + S(12), y + S(54), S(156), S(26), FALSE);
    MoveWindow(g_cfgOpenMachinesBtn, pad + S(176), y + S(54), S(172), S(26), FALSE);
  }
  MoveWindow(g_cfgCliGrp, pad, y, cw, midH, FALSE);
  {
    MoveWindow(g_serverLbl, pad + S(12), y + S(24), S(56), S(18), FALSE);
    MoveWindow(g_serverHost, pad + S(70), y + S(21), S(170), S(22), FALSE);
    MoveWindow(g_cliConn, pad + S(250), y + S(24), cw - S(262), S(18), FALSE);
    MoveWindow(g_discLbl, pad + S(12), y + S(56), S(74), S(18), FALSE);
    int btnW = S(56);
    MoveWindow(g_discUseBtn, pad + cw - S(12) - btnW, y + S(52), btnW, S(24), FALSE);
    MoveWindow(g_discScanBtn, pad + cw - S(12) - btnW * 2 - S(6), y + S(52), btnW, S(24), FALSE);
    MoveWindow(g_discCombo, pad + S(88), y + S(52), std::max(S(140), cw - S(100) - btnW * 2 - S(14)), S(140), FALSE);
  }
  y += midH + S(8);

  int secH = S(76);
  MoveWindow(g_cfgSecGrp, pad, y, cw, secH, FALSE);
  {
    MoveWindow(g_chkEncrypt, pad + S(12), y + S(22), S(162), S(20), FALSE);
    MoveWindow(g_chkReqPair, pad + S(178), y + S(22), S(176), S(20), FALSE);
    MoveWindow(g_pinLbl, pad + S(360), y + S(24), S(56), S(18), FALSE);
    MoveWindow(g_pinEdit, pad + S(418), y + S(21), std::max(S(100), cw - S(430)), S(22), FALSE);
    MoveWindow(g_chkDiscovery, pad + S(12), y + S(48), S(186), S(20), FALSE);
    MoveWindow(g_fpLbl, pad + S(204), y + S(50), cw - S(216), S(18), FALSE);
  }
  y += secH + S(8);

  int behavH = S(206);
  MoveWindow(g_cfgBehavGrp, pad, y, cw, behavH, FALSE);
  {
    // Row 1: Clipboard
    MoveWindow(g_clipSync, pad + S(12), y + S(22), S(132), S(20), FALSE);
    MoveWindow(g_clipMaxLbl, pad + S(148), y + S(24), S(58), S(18), FALSE);
    MoveWindow(g_clipMaxEdit, pad + S(208), y + S(21), S(48), S(21), FALSE);
    MoveWindow(g_chkClipText, pad + S(264), y + S(22), S(56), S(20), FALSE);
    MoveWindow(g_chkClipImg, pad + S(324), y + S(22), S(62), S(20), FALSE);
    MoveWindow(g_chkClipFile, pad + S(390), y + S(22), S(58), S(20), FALSE);
    MoveWindow(g_chkClipLazy, pad + S(452), y + S(22), cw - S(464), S(20), FALSE);
    // Row 2: Edge anti-accident
    MoveWindow(g_dcLbl, pad + S(12), y + S(52), S(96), S(18), FALSE);
    MoveWindow(g_dcEdit, pad + S(110), y + S(49), S(46), S(21), FALSE);
    MoveWindow(g_delayLbl, pad + S(164), y + S(52), S(102), S(18), FALSE);
    MoveWindow(g_delayEdit, pad + S(268), y + S(49), S(48), S(21), FALSE);
    MoveWindow(g_chkReqMod, pad + S(324), y + S(50), S(144), S(20), FALSE);
    MoveWindow(g_chkDoubleTap, pad + S(472), y + S(50), cw - S(484), S(20), FALSE);
    // Row 3: Hotkeys + DragDrop
    MoveWindow(g_chkHotkeys, pad + S(12), y + S(80), S(324), S(20), FALSE);
    MoveWindow(g_chkDragDrop, pad + S(344), y + S(80), cw - S(356), S(20), FALSE);
    // Row 4: Wake + Cue
    MoveWindow(g_chkWake, pad + S(12), y + S(108), S(200), S(20), FALSE);
    MoveWindow(g_chkCue, pad + S(220), y + S(108), S(220), S(20), FALSE);
    // Row 5: Startup & Tray
    MoveWindow(g_chkAutoStart, pad + S(12), y + S(136), S(190), S(20), FALSE);
    MoveWindow(g_chkLaunchLogin, pad + S(208), y + S(136), S(160), S(20), FALSE);
    MoveWindow(g_chkCloseTray, pad + S(374), y + S(136), cw - S(386), S(20), FALSE);
    // Row 6: UI Language
    MoveWindow(g_cfgLangLbl, pad + S(12), y + S(171), S(138), S(18), FALSE);
    MoveWindow(g_cfgLangCombo, pad + S(154), y + S(167), S(178), S(120), FALSE);
    MoveWindow(g_cfgLangHint, pad + S(340), y + S(171), std::max(S(100), cw - S(352)), S(18), FALSE);
  }
  y += behavH + S(8);

  int svcH = S(80);
  MoveWindow(g_cfgSvcGrp, pad, y, cw, svcH, FALSE);
  {
    MoveWindow(g_chkUseWinSvc, pad + S(12), y + S(20), cw - S(24), S(20), FALSE);
    int unW = S(84), btnW = S(112);
    MoveWindow(g_cfgSvcUninstBtn, pad + cw - S(12) - unW, y + S(44), unW, S(25), FALSE);
    MoveWindow(g_cfgSvcBtn, pad + cw - S(12) - unW - S(6) - btnW, y + S(44), btnW, S(25), FALSE);
    MoveWindow(g_cfgSvcStatus, pad + S(12), y + S(47), std::max(S(140), cw - S(38) - unW - btnW), S(18), FALSE);
  }

  int btnH = S(26), closeW = S(82), saveW = S(104);
  int by = std::max(y + svcH + S(10), H - pad - btnH);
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
  setTextUtf8(g_port, std::to_string(isClient ? g_cfg.serverPort : g_cfg.port));
  setTextUtf8(g_serverHost, g_cfg.serverHost);
  SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);

  SendMessageW(g_chkEncrypt, BM_SETCHECK, g_cfg.encryptionEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkReqPair, BM_SETCHECK, g_cfg.requirePairing ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_pinEdit, (g_engine && !g_engine->activePairingPin().empty()) ? g_engine->activePairingPin() : g_cfg.pairingPin);
  SendMessageW(g_chkDiscovery, BM_SETCHECK, g_cfg.discoveryEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_fpLbl, (g_engine && !g_engine->localFingerprint().empty())
                           ? (std::string(tr("本机指纹：", "Local FP: ")) + g_engine->localFingerprint())
                           : tr("本机指纹：启动共享后显示", "Local FP: shown when running"));

  SendMessageW(g_clipSync, BM_SETCHECK, g_cfg.clipboardSync ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_clipMaxEdit, std::to_string(g_cfg.clipboardMaxMB));
  SendMessageW(g_chkClipText, BM_SETCHECK, g_cfg.clipSyncText ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkClipImg, BM_SETCHECK, g_cfg.clipSyncImage ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkClipFile, BM_SETCHECK, g_cfg.clipSyncFiles ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkClipLazy, BM_SETCHECK, g_cfg.clipLazy ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_dcEdit, std::to_string(g_cfg.deadCornerPx));
  setTextUtf8(g_delayEdit, std::to_string(g_cfg.switchDelayMs));
  SendMessageW(g_chkReqMod, BM_SETCHECK, g_cfg.switchRequireMod ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkDoubleTap, BM_SETCHECK, g_cfg.doubleTapEdge ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkHotkeys, BM_SETCHECK, g_cfg.hotkeysEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkDragDrop, BM_SETCHECK, g_cfg.dragDropEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkWake, BM_SETCHECK, g_cfg.wakeOnEnter ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkCue, BM_SETCHECK, g_cfg.visualSwitchCue ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkAutoStart, BM_SETCHECK, g_cfg.autoStartSharing ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkLaunchLogin, BM_SETCHECK, g_cfg.launchAtLogin ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkCloseTray, BM_SETCHECK, g_cfg.closeToTray ? BST_CHECKED : BST_UNCHECKED, 0);
  if (g_chkUseWinSvc) {
    SendMessageW(g_chkUseWinSvc, BM_SETCHECK, g_cfg.useWindowsService ? BST_CHECKED : BST_UNCHECKED, 0);
  }
  g_syncingUI = false;

  EnableWindow(g_roleServer, !running); EnableWindow(g_roleClient, !running);
  EnableWindow(g_name, !running); EnableWindow(g_port, !running); EnableWindow(g_backend, !running);
  EnableWindow(g_chkEncrypt, !running); EnableWindow(g_chkReqPair, !running);
  EnableWindow(g_pinEdit, !running); EnableWindow(g_chkDiscovery, !running);
  EnableWindow(g_serverHost, !running && isClient);

  setTextUtf8(g_roleDesc, running ? osyn::ui::roleRunningLockHint()
                                  : (isClient ? osyn::ui::roleClientDesc()
                                              : osyn::ui::roleServerDesc()));

  HWND srvCtrls[] = {g_cfgSrvGrp, g_cfgIpInfo, g_cfgCopyIpBtn, g_cfgRefreshIpBtn, g_cfgOpenLayoutBtn, g_cfgOpenMachinesBtn};
  HWND cliCtrls[] = {g_cfgCliGrp, g_serverLbl, g_serverHost, g_cliConn, g_discLbl, g_discCombo, g_discScanBtn, g_discUseBtn};
  showGroup(srvCtrls, 6, !isClient);
  showGroup(cliCtrls, 8, isClient);

  setTextUtf8(g_cfgIpInfo, std::string(tr("本机局域网 IP：", "Local LAN IP: ")) +
                           (g_allLanIps.empty() ? tr("未检测到", "Not detected") : g_allLanIps));
  EnableWindow(g_cfgCopyIpBtn, !g_primaryLanIp.empty());
  if (g_cliConn) {
    if (!g_engine || g_cfg.role != osyn::Role::Client) {
      g_cliConnColor = RGB(96, 96, 96);
      setTextUtf8(g_cliConn, tr("连接状态：未启动", "Status: Stopped"));
    } else {
      auto [srvHost, srvPort] = g_engine->connectedServerEndpoint();
      char cbuf[256];
      if (g_engine->connected()) {
        g_cliConnColor = RGB(22, 130, 62);
        std::snprintf(cbuf, sizeof(cbuf), tr("● 已连接主机 %s:%d", "● Connected to %s:%d"), srvHost.c_str(), srvPort);
      } else {
        g_cliConnColor = RGB(196, 108, 12);
        std::snprintf(cbuf, sizeof(cbuf), tr("● 正在连接 %s:%d...", "● Connecting to %s:%d..."), srvHost.c_str(), srvPort);
      }
      setTextUtf8(g_cliConn, cbuf);
    }
  }
  refreshDiscoveredCombo();
  refreshServiceStatus(true);
  RedrawWindow(g_cfgWin, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

LRESULT CALLBACK configWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_cfgWin = hwnd;
      g_cfgRoleGrp = mkGroup(hwnd, tr("角色与基础参数", "Role & Basic Network"));
      g_roleServer = mkRadio(hwnd, kIdRoleServer, tr("主机 (Server) · 接物理键鼠", "Host (Server)"), true);
      g_roleClient = mkRadio(hwnd, kIdRoleClient, tr("被控机 (Client) · 接收控制", "Client"), false);
      g_roleDesc = mkLabel(hwnd, "", g_smallFont);
      g_nameLbl = mkLabel(hwnd, tr("本机名称", "Name"));
      g_name = mkEdit(hwnd, kIdName, ""); setCueBanner(g_name, "WinPC");
      g_portLbl = mkLabel(hwnd, tr("端口", "Port"));
      g_port = mkEdit(hwnd, kIdPort, "24800");
      g_backendLbl = mkLabel(hwnd, tr("后端", "Backend"));
      g_backend = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                  0, 0, 120, 100, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdBackend)), nullptr, nullptr);
      applyFont(g_backend, g_uiFont);
      SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("真实键鼠", "Real").c_str()));
      SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("虚拟测试 (Null)", "Null Test").c_str()));

      g_cfgSrvGrp = mkGroup(hwnd, tr("服务端（主机）网络与管理", "Host Network & Management"));
      g_cfgIpInfo = mkLabel(hwnd, "");
      g_cfgCopyIpBtn = mkButton(hwnd, kIdCfgCopyIp, tr("复制 IP", "Copy IP"));
      g_cfgRefreshIpBtn = mkButton(hwnd, kIdCfgRefreshIp, tr("刷新", "Refresh"));
      g_cfgOpenLayoutBtn = mkButton(hwnd, kIdCfgOpenLayout, tr("屏幕布局...", "Screen Layout..."));
      g_cfgOpenMachinesBtn = mkButton(hwnd, kIdCfgOpenMachines, tr("控制机器列表...", "Machines..."));

      g_cfgCliGrp = mkGroup(hwnd, tr("客户端连接与局域网发现", "Client Target & LAN Discovery"));
      g_serverLbl = mkLabel(hwnd, tr("主机 IP", "Host IP"));
      g_serverHost = mkEdit(hwnd, kIdServerHost, "127.0.0.1"); setCueBanner(g_serverHost, "192.168.1.20");
      g_cliConn = mkLabel(hwnd, "", g_smallFont);
      g_discLbl = mkLabel(hwnd, tr("局域网主机", "LAN Hosts"));
      g_discCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                    0, 0, 200, 140, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdDiscCombo)), nullptr, nullptr);
      applyFont(g_discCombo, g_uiFont);
      g_discScanBtn = mkButton(hwnd, kIdDiscScan, tr("扫描", "Scan"));
      g_discUseBtn = mkButton(hwnd, kIdDiscUse, tr("使用", "Use"));

      g_cfgSecGrp = mkGroup(hwnd, tr("安全加密与配对 (Noise_XX)", "Security & Pairing (Noise_XX E2E)"));
      g_chkEncrypt = mkCheck(hwnd, kIdEncrypt, tr("启用端到端加密", "E2E Encryption"));
      g_chkReqPair = mkCheck(hwnd, kIdReqPair, tr("启用 PIN 配对/信任", "Require PIN / Trust"));
      g_pinLbl = mkLabel(hwnd, tr("配对 PIN", "PIN"));
      g_pinEdit = mkEdit(hwnd, kIdPin, ""); setCueBanner(g_pinEdit, tr("6位数字(留空自动)", "6 digits (auto)"));
      g_chkDiscovery = mkCheck(hwnd, kIdDiscovery, tr("启用局域网自动发现", "LAN Auto-Discovery"));
      g_fpLbl = mkLabel(hwnd, "", g_smallFont);

      g_cfgBehavGrp = mkGroup(hwnd, tr("剪贴板、防误触切屏与行为设置", "Clipboard, Edge Switching & Behavior"));
      g_clipSync = mkCheck(hwnd, kIdClipSync, tr("启用剪贴板同步", "Clipboard Sync"));
      g_clipMaxLbl = mkLabel(hwnd, tr("上限(MB)", "Max(MB)"), g_smallFont);
      g_clipMaxEdit = mkEdit(hwnd, kIdClipMax, "100");
      g_chkClipText = mkCheck(hwnd, kIdClipText, tr("文字", "Text"));
      g_chkClipImg = mkCheck(hwnd, kIdClipImg, tr("图片", "Image"));
      g_chkClipFile = mkCheck(hwnd, kIdClipFile, tr("文件", "Files"));
      g_chkClipLazy = mkCheck(hwnd, kIdClipLazy, tr("大文件按需拉取(Lazy)", "Lazy Transfer"));
      g_dcLbl = mkLabel(hwnd, tr("死角保护(px)", "Dead Corner"), g_smallFont);
      g_dcEdit = mkEdit(hwnd, kIdDeadCorner, "32");
      g_delayLbl = mkLabel(hwnd, tr("切屏延迟(ms)", "Switch Delay"), g_smallFont);
      g_delayEdit = mkEdit(hwnd, kIdDelay, "0");
      g_chkReqMod = mkCheck(hwnd, kIdReqMod, tr("需按 Alt/Ctrl 切屏", "Require Alt/Ctrl"));
      g_chkDoubleTap = mkCheck(hwnd, kIdDoubleTap, tr("双击边缘切屏", "Double-Tap Edge"));
      g_chkHotkeys = mkCheck(hwnd, kIdHotkeys, tr("全局快捷键 (Ctrl+Alt+Esc/数字/方向键)", "Hotkeys (Ctrl+Alt+Esc / 1..9 / Arrows)"));
      g_chkDragDrop = mkCheck(hwnd, kIdDragDrop, tr("跨机文件拖拽", "Cross-Machine Drag & Drop"));
      g_chkWake = mkCheck(hwnd, kIdWake, tr("切入自动唤醒屏幕", "Wake Display on Enter"));
      g_chkCue = mkCheck(hwnd, kIdCue, tr("切屏光环视觉提示", "Visual Switch Cue"));
      g_chkAutoStart = mkCheck(hwnd, kIdAutoStart, tr("打开软件自动共享", "Auto-Start Sharing"));
      g_chkLaunchLogin = mkCheck(hwnd, kIdLaunchLogin, tr("开机自启动", "Launch at Login"));
      g_chkCloseTray = mkCheck(hwnd, kIdCloseTray, tr("关闭最小化到托盘", "Close to Tray"));
      g_cfgLangLbl = mkLabel(hwnd, tr("界面语言 / Language", "Language / 界面语言"));
      g_cfgLangCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                       0, 0, 178, 120, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdCfgLang)), nullptr, nullptr);
      applyFont(g_cfgLangCombo, g_uiFont);
      SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("跟随系统 (Auto)", "System Auto").c_str()));
      SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587"));
      SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
      SendMessageW(g_cfgLangCombo, CB_SETCURSEL, osyn::i18n::langPrefToIndex(g_cfg.language), 0);
      addTooltip(hwnd, g_cfgLangCombo, osyn::ui::tooltipLanguage());
      g_cfgLangHint = mkLabel(hwnd, tr("切换后实时生效并自动保存", "Applies immediately & saves automatically"), g_smallFont);

      g_cfgSvcGrp = mkGroup(hwnd, tr("Windows 锁屏与 UAC 后台服务", "Windows Lock-Screen & UAC Service"));
      g_chkUseWinSvc = mkCheck(hwnd, kIdUseWinSvc, tr("启动共享时默认使用锁屏/UAC 后台服务（推荐，支持 Win+L 锁屏控制）",
                                                      "Use Lock-Screen & UAC Service on Start Sharing (recommended)"));
      g_cfgSvcStatus = mkLabel(hwnd, "", g_smallFont);
      g_cfgSvcBtn = mkButton(hwnd, kIdCfgSvc, tr("启用锁屏服务", "Enable Service"), osyn::ui::tooltipLockScreenService());
      g_cfgSvcUninstBtn = mkButton(hwnd, kIdCfgSvcUninst, tr("卸载服务", "Uninstall"));

      g_cfgSaveBtn = mkButton(hwnd, kIdCfgSave, tr("保存配置", "Save Config"), osyn::ui::tooltipSaveConfig());
      g_cfgCloseBtn = mkButton(hwnd, kIdCfgClose, tr("关闭", "Close"));

      updateConfigWindowFromModel();
      relayoutConfigWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(720); mm->ptMinTrackSize.y = S(676);
      return 0;
    }
    case WM_SIZE: if (wParam != SIZE_MINIMIZED) relayoutConfigWin(hwnd); return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE); SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      if (ctrl == g_cliConn) SetTextColor(hdc, g_cliConnColor);
      else if (ctrl == g_roleDesc || ctrl == g_fpLbl || ctrl == g_cfgSvcStatus || ctrl == g_cfgLangHint) SetTextColor(hdc, RGB(88, 96, 106));
      else SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam), code = HIWORD(wParam);
      if (g_syncingUI) return 0;
      if (code == BN_CLICKED && (id == kIdRoleServer || id == kIdRoleClient || id == kIdEncrypt || id == kIdReqPair ||
                                 id == kIdDiscovery || id == kIdClipSync || id == kIdClipText || id == kIdClipImg ||
                                 id == kIdClipFile || id == kIdClipLazy || id == kIdReqMod || id == kIdDoubleTap ||
                                 id == kIdHotkeys || id == kIdDragDrop || id == kIdWake || id == kIdCue ||
                                 id == kIdAutoStart || id == kIdLaunchLogin || id == kIdCloseTray || id == kIdUseWinSvc)) {
        applyConfigWindowToModel(); refreshAllViews();
      } else if (code == EN_CHANGE && (id == kIdName || id == kIdPort || id == kIdServerHost || id == kIdPin ||
                                       id == kIdClipMax || id == kIdDeadCorner || id == kIdDelay)) {
        applyConfigWindowToModel(); updateMainSummary();
      } else if (id == kIdBackend && code == CBN_SELCHANGE) {
        applyConfigWindowToModel(); updateMainSummary();
      } else if (id == kIdCfgLang && code == CBN_SELCHANGE) {
        int sel = int(SendMessageW(g_cfgLangCombo, CB_GETCURSEL, 0, 0));
        setLanguagePreference(osyn::i18n::langPrefFromIndex(sel));
      } else if (id == kIdCfgCopyIp && code == BN_CLICKED) {
        if (!g_primaryLanIp.empty()) copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp));
      } else if (id == kIdCfgRefreshIp && code == BN_CLICKED) {
        refreshLanIps(true);
      } else if (id == kIdDiscScan && code == BN_CLICKED) {
        if (g_engine) g_engine->refreshDiscovery();
        else { g_uiDiscovery.startClientBrowser(g_cfg.discoveryPort); g_uiDiscovery.sendProbeNow(); }
        refreshDiscoveredCombo();
      } else if (id == kIdDiscUse && code == BN_CLICKED && !g_engine) {
        int sel = int(SendMessageW(g_discCombo, CB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < int(g_cachedDiscovered.size())) {
          const auto& s = g_cachedDiscovered[size_t(sel)];
          g_cfg.serverHost = s.ip; g_cfg.serverPort = s.tcpPort; g_cfg.port = s.tcpPort;
          g_cfg.encryptionEnabled = s.encrypted;
          refreshAllViews();
        }
      } else if (id == kIdCfgOpenLayout && code == BN_CLICKED) showLayoutWindow();
      else if (id == kIdCfgOpenMachines && code == BN_CLICKED) showMachinesWindow();
      else if (id == kIdCfgSvc && code == BN_CLICKED) toggleLockScreenService(hwnd);
      else if (id == kIdCfgSvcUninst && code == BN_CLICKED) uninstallLockScreenService(hwnd);
      else if (id == kIdCfgSave && code == BN_CLICKED) saveConfigWithLog();
      else if (id == kIdCfgClose && code == BN_CLICKED) DestroyWindow(hwnd);
      return 0;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
      g_uiDiscovery.stop();
      g_cfgWin = g_cfgRoleGrp = g_roleServer = g_roleClient = g_roleDesc = nullptr;
      g_nameLbl = g_name = g_portLbl = g_port = g_backendLbl = g_backend = nullptr;
      g_cfgSrvGrp = g_cfgIpInfo = g_cfgCopyIpBtn = g_cfgRefreshIpBtn = nullptr;
      g_cfgOpenLayoutBtn = g_cfgOpenMachinesBtn = nullptr;
      g_cfgCliGrp = g_serverLbl = g_serverHost = g_cliConn = nullptr;
      g_discLbl = g_discCombo = g_discScanBtn = g_discUseBtn = nullptr;
      g_cfgSecGrp = g_chkEncrypt = g_chkReqPair = g_pinLbl = g_pinEdit = nullptr;
      g_chkDiscovery = g_fpLbl = nullptr;
      g_cfgBehavGrp = g_clipSync = g_clipMaxLbl = g_clipMaxEdit = nullptr;
      g_chkClipText = g_chkClipImg = g_chkClipFile = g_chkClipLazy = nullptr;
      g_dcLbl = g_dcEdit = g_delayLbl = g_delayEdit = nullptr;
      g_chkReqMod = g_chkDoubleTap = g_chkHotkeys = g_chkDragDrop = nullptr;
      g_chkWake = g_chkCue = g_chkAutoStart = g_chkLaunchLogin = g_chkCloseTray = nullptr;
      g_cfgLangLbl = g_cfgLangCombo = g_cfgLangHint = nullptr;
      g_cfgSvcGrp = g_chkUseWinSvc = g_cfgSvcStatus = g_cfgSvcBtn = g_cfgSvcUninstBtn = nullptr;
      g_cfgSaveBtn = g_cfgCloseBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showConfigWindow(bool switchRole, osyn::Role targetRole) {
  if (switchRole && !g_engine) { g_cfg.role = targetRole; refreshAllViews(); }
  if (!g_engine && g_cfg.discoveryEnabled) g_uiDiscovery.startClientBrowser(g_cfg.discoveryPort);
  if (g_cfgWin && IsWindow(g_cfgWin)) {
    updateConfigWindowFromModel();
    ShowWindow(g_cfgWin, SW_RESTORE); SetForegroundWindow(g_cfgWin);
    return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = configWinProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyCfgWin"; wc.hIcon = g_appIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc); reg = true;
  }
  g_cfgWin = CreateWindowExW(0, L"OpenSynergyCfgWin", wTr("连接与高级配置 — OpenSynergy", "Connection & Advanced Settings — OpenSynergy").c_str(),
                             WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, S(740), S(690),
                             g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  3. Screen Layout Sub-window
// ============================================================================
void relayoutLayoutWin(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  int W = std::max(S(640), int(rc.right - rc.left)), H = std::max(S(380), int(rc.bottom - rc.top));
  int pad = S(12), cw = W - pad * 2, y = pad;
  MoveWindow(g_layoutSummary, pad, y, cw, S(20), FALSE); y += S(22);
  MoveWindow(g_layoutHint, pad, y, cw, S(18), FALSE); y += S(24);
  int bottomH = S(30), canvasH = std::max(S(160), H - y - pad - bottomH - S(10));
  MoveWindow(g_layout, pad, y, cw, canvasH, FALSE); y += canvasH + S(10);
  int x = pad, qbW = S(82);
  MoveWindow(g_quickLbl, x, y + S(5), S(86), S(18), FALSE); x += S(90);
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
  std::string focus = tr("未启动", "Stopped");
  if (g_engine && g_cfg.role == osyn::Role::Server) focus = g_activeScreen.empty() ? g_cfg.name : g_activeScreen;
  char buf[256];
  std::snprintf(buf, sizeof(buf), tr("共 %u 台屏幕 · 在线 %u 台 · 焦点：%s", "%u screens · %u online · Active: %s"),
                unsigned(g_cfg.screens.size()), unsigned(g_connectedNames.size()), focus.c_str());
  setTextUtf8(g_layoutSummary, buf);
  bool validClient = g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) && !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_placeLeftBtn, validClient); EnableWindow(g_placeRightBtn, validClient);
  EnableWindow(g_placeTopBtn, validClient); EnableWindow(g_placeBottomBtn, validClient);
  if (g_layout) InvalidateRect(g_layout, nullptr, FALSE);
}

void placeSelected(osyn::Direction d) {
  if (osyn::ui::placeClientRelativeToHost(g_cfg.screens, g_selectedIndex, d)) {
    if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
    refreshMachinesList(); updateLayoutWindowState();
  }
}

LRESULT CALLBACK layoutWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_layoutWin = hwnd;
      g_layoutSummary = mkLabel(hwnd, "", g_boldFont);
      g_layoutHint = mkLabel(hwnd, osyn::ui::serverLayoutHint(), g_smallFont);
      static bool regC = false;
      if (!regC) {
        WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = layoutCanvasProc; wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"OpenSynergyLayout"; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc); regC = true;
      }
      g_layout = CreateWindowExW(WS_EX_CLIENTEDGE, L"OpenSynergyLayout", L"", WS_CHILD | WS_VISIBLE,
                                 0, 0, 400, 260, hwnd, nullptr, nullptr, nullptr);
      g_quickLbl = mkLabel(hwnd, tr("快捷定位：", "Quick Place:"), g_smallFont);
      g_placeLeftBtn = mkButton(hwnd, kIdPlaceLeft, tr("← 放左", "← Left"));
      g_placeRightBtn = mkButton(hwnd, kIdPlaceRight, tr("→ 放右", "→ Right"));
      g_placeTopBtn = mkButton(hwnd, kIdPlaceTop, tr("↑ 放上", "↑ Above"));
      g_placeBottomBtn = mkButton(hwnd, kIdPlaceBottom, tr("↓ 放下", "↓ Below"));
      g_layoutMachinesBtn = mkButton(hwnd, kIdLayoutOpenMachines, tr("控制机器列表...", "Machines..."));
      g_layoutSaveBtn = mkButton(hwnd, kIdLayoutSave, tr("保存配置", "Save"));
      updateLayoutWindowState(); relayoutLayoutWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(lParam); mm->ptMinTrackSize.x = S(720); mm->ptMinTrackSize.y = S(420); return 0; }
    case WM_SIZE: if (wParam != SIZE_MINIMIZED) relayoutLayoutWin(hwnd); return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkMode(hdc, OPAQUE); SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_COMMAND:
      if (HIWORD(wParam) == BN_CLICKED) {
        int id = LOWORD(wParam);
        if (id == kIdPlaceLeft) placeSelected(osyn::Direction::Left);
        else if (id == kIdPlaceRight) placeSelected(osyn::Direction::Right);
        else if (id == kIdPlaceTop) placeSelected(osyn::Direction::Up);
        else if (id == kIdPlaceBottom) placeSelected(osyn::Direction::Down);
        else if (id == kIdLayoutOpenMachines) showMachinesWindow();
        else if (id == kIdLayoutSave) saveConfigWithLog();
      }
      return 0;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
      g_dragSession.cancel(g_cfg.screens);
      g_layoutWin = g_layoutSummary = g_layoutHint = g_layout = nullptr;
      g_quickLbl = g_placeLeftBtn = g_placeRightBtn = g_placeTopBtn = g_placeBottomBtn = nullptr;
      g_layoutMachinesBtn = g_layoutSaveBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showLayoutWindow() {
  if (g_layoutWin && IsWindow(g_layoutWin)) {
    updateLayoutWindowState(); ShowWindow(g_layoutWin, SW_RESTORE); SetForegroundWindow(g_layoutWin); return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = layoutWinProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyLayoutWin"; wc.hIcon = g_appIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc); reg = true;
  }
  g_layoutWin = CreateWindowExW(0, L"OpenSynergyLayoutWin", wTr("屏幕布局 — 主机管理", "Screen Layout").c_str(),
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, S(840), S(540),
                                g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  4. Controlled Machines List Sub-window (with Per-Client Options)
// ============================================================================
void syncClientOptionsUI() {
  if (!g_machinesWin || !IsWindow(g_machinesWin)) return;
  bool valid = g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) && !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_removeBtn, valid);
  EnableWindow(g_optSwap, valid); EnableWindow(g_optInvV, valid);
  EnableWindow(g_optInvH, valid); EnableWindow(g_optScaleCombo, valid);
  if (valid) {
    const auto& s = g_cfg.screens[size_t(g_selectedIndex)];
    g_syncingUI = true;
    SendMessageW(g_optSwap, BM_SETCHECK, s.swapCmdCtrl ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_optInvV, BM_SETCHECK, s.invertScrollV ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_optInvH, BM_SETCHECK, s.invertScrollH ? BST_CHECKED : BST_UNCHECKED, 0);
    static const double kScales[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
    int best = 2;
    for (int i = 0; i < 6; ++i) if (std::abs(s.mouseScale - kScales[i]) < std::abs(s.mouseScale - kScales[best])) best = i;
    SendMessageW(g_optScaleCombo, CB_SETCURSEL, best, 0);
    g_syncingUI = false;
  }
}

void refreshMachinesList() {
  if (!g_machList || !IsWindow(g_machList)) return;
  SendMessageW(g_machList, WM_SETREDRAW, FALSE, 0);
  ListView_DeleteAllItems(g_machList);
  for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
    const auto& s = g_cfg.screens[i];
    bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
    bool isActive = g_engine && g_cfg.role == osyn::Role::Server &&
                    ((s.isHost && g_activeScreen.empty()) || (!s.isHost && g_activeScreen == s.name));
    std::wstring colName = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
    std::string st = s.isHost ? (isActive ? tr("主机 · ▶ 控制中", "Host · Active") : tr("主机", "Host"))
                              : (online ? (isActive ? tr("● 在线 · ▶ 控制中", "● Online · Active") : tr("● 在线", "● Online"))
                                        : tr("○ 离线", "○ Offline"));
    std::wstring colStatus = utf8ToWide(st);
    std::wstring colIp = utf8ToWide(s.ip.empty() ? (s.isHost ? g_primaryLanIp : "-") : s.ip);
    std::string opts = "-";
    if (!s.isHost) {
      opts.clear();
      if (s.swapCmdCtrl) opts += "Ctrl<>Cmd ";
      if (s.invertScrollV) opts += "InvV ";
      if (s.invertScrollH) opts += "InvH ";
      if (std::abs(s.mouseScale - 1.0) > 0.05) {
        char mb[16]; std::snprintf(mb, sizeof(mb), "%.2fx", s.mouseScale); opts += mb;
      }
      if (opts.empty()) opts = tr("默认", "Default");
    }
    char szBuf[48]; std::snprintf(szBuf, sizeof(szBuf), "%d x %d", s.w, s.h);
    std::wstring colOpts = utf8ToWide(opts), colSz = utf8ToWide(szBuf);

    LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = int(i);
    item.pszText = const_cast<LPWSTR>(colName.c_str());
    ListView_InsertItem(g_machList, &item);
    ListView_SetItemText(g_machList, int(i), 1, const_cast<LPWSTR>(colStatus.c_str()));
    ListView_SetItemText(g_machList, int(i), 2, const_cast<LPWSTR>(colIp.c_str()));
    ListView_SetItemText(g_machList, int(i), 3, const_cast<LPWSTR>(colOpts.c_str()));
    ListView_SetItemText(g_machList, int(i), 4, const_cast<LPWSTR>(colSz.c_str()));
  }
  if (g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size())) {
    ListView_SetItemState(g_machList, g_selectedIndex, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
  }
  SendMessageW(g_machList, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(g_machList, nullptr, TRUE);
  syncClientOptionsUI();
}

void relayoutMachinesWin(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  int W = std::max(S(640), int(rc.right - rc.left)), H = std::max(S(420), int(rc.bottom - rc.top));
  int pad = S(12), cw = W - pad * 2, y = pad;

  int addH = S(58);
  MoveWindow(g_machAddGrp, pad, y, cw, addH, FALSE);
  {
    int ry = y + S(22), nameLblW = S(78), ipLblW = S(86), addW = S(88);
    int fieldsW = std::max(S(140), cw - S(28) - nameLblW - ipLblW - addW - S(24));
    int nw = int(fieldsW * 0.54), iw = fieldsW - nw, ax = pad + S(12);
    MoveWindow(g_addLbl, ax, ry + S(3), nameLblW, S(18), FALSE); ax += nameLblW + S(2);
    MoveWindow(g_newName, ax, ry, nw, S(22), FALSE); ax += nw + S(8);
    MoveWindow(g_newIpLbl, ax, ry + S(3), ipLblW, S(18), FALSE); ax += ipLblW + S(2);
    MoveWindow(g_newIp, ax, ry, iw, S(22), FALSE);
    MoveWindow(g_addBtn, pad + cw - S(12) - addW, ry - S(1), addW, S(24), FALSE);
  }
  y += addH + S(8);

  int optH = S(58), bottomH = S(28);
  int listH = std::max(S(130), H - y - pad - optH - bottomH - S(18));
  MoveWindow(g_machList, pad, y, cw, listH, FALSE); y += listH + S(8);

  MoveWindow(g_machOptGrp, pad, y, cw, optH, FALSE);
  {
    int oy = y + S(24);
    MoveWindow(g_optSwap, pad + S(12), oy, S(185), S(20), FALSE);
    MoveWindow(g_optInvV, pad + S(202), oy, S(112), S(20), FALSE);
    MoveWindow(g_optInvH, pad + S(318), oy, S(112), S(20), FALSE);
    MoveWindow(g_optScaleLbl, pad + S(438), oy + S(2), S(54), S(18), FALSE);
    MoveWindow(g_optScaleCombo, pad + S(494), oy - S(2), S(78), S(120), FALSE);
  }
  y += optH + S(10);

  MoveWindow(g_removeBtn, pad, y, S(116), S(27), FALSE);
  MoveWindow(g_machLayoutBtn, pad + S(124), y, S(118), S(27), FALSE);
  MoveWindow(g_machCloseBtn, pad + cw - S(76), y, S(76), S(27), FALSE);
  MoveWindow(g_machSaveBtn, pad + cw - S(76) - S(8) - S(88), y, S(88), S(27), FALSE);
  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

LRESULT CALLBACK machinesWinProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_machinesWin = hwnd;
      g_machAddGrp = mkGroup(hwnd, tr("添加 / 更新被控机", "Add / Update Client"));
      g_addLbl = mkLabel(hwnd, tr("被控机名称：", "Name:"));
      g_newName = mkEdit(hwnd, kIdNewName, ""); setCueBanner(g_newName, "MacPC");
      g_newIpLbl = mkLabel(hwnd, tr("备注/IP(可选)：", "Note / IP:"));
      g_newIp = mkEdit(hwnd, kIdNewIp, "");
      g_addBtn = mkButton(hwnd, kIdAdd, tr("添加 / 更新", "Add / Update"));

      g_machList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                   0, 0, 500, 200, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdMachList)), nullptr, nullptr);
      applyFont(g_machList, g_uiFont);
      ListView_SetExtendedListViewStyle(g_machList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
      auto addCol = [&](int idx, const char* title, int w) {
        std::wstring wt = utf8ToWide(title);
        LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<LPWSTR>(wt.c_str()); col.cx = S(w); col.iSubItem = idx;
        ListView_InsertColumn(g_machList, idx, &col);
      };
      addCol(0, tr("屏幕名称", "Screen"), 145);
      addCol(1, tr("状态", "Status"), 145);
      addCol(2, tr("备注 / IP", "Note / IP"), 135);
      addCol(3, tr("映射选项", "Options"), 140);
      addCol(4, tr("分辨率", "Size"), 105);

      g_machOptGrp = mkGroup(hwnd, tr("选中被控机独立选项（实时生效）", "Per-Client Options (Live)"));
      g_optSwap = mkCheck(hwnd, kIdOptSwap, tr("互换 Ctrl ↔ Cmd (Mac↔Win)", "Swap Ctrl ↔ Cmd"));
      g_optInvV = mkCheck(hwnd, kIdOptInvV, tr("翻转垂直滚轮", "Invert V-Scroll"));
      g_optInvH = mkCheck(hwnd, kIdOptInvH, tr("翻转水平滚轮", "Invert H-Scroll"));
      g_optScaleLbl = mkLabel(hwnd, tr("指针倍率", "Speed"));
      g_optScaleCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                        0, 0, 80, 140, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdOptScale)), nullptr, nullptr);
      applyFont(g_optScaleCombo, g_uiFont);
      const wchar_t* scales[] = {L"0.50x", L"0.75x", L"1.00x", L"1.25x", L"1.50x", L"2.00x"};
      for (auto* sc : scales) SendMessageW(g_optScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(sc));

      g_removeBtn = mkButton(hwnd, kIdRemove, tr("删除选中被控机", "Remove Client"));
      g_machLayoutBtn = mkButton(hwnd, kIdMachOpenLayout, tr("屏幕布局...", "Screen Layout..."));
      g_machSaveBtn = mkButton(hwnd, kIdMachSave, tr("保存配置", "Save"));
      g_machCloseBtn = mkButton(hwnd, kIdMachClose, tr("关闭", "Close"));

      refreshMachinesList(); relayoutMachinesWin(hwnd);
      return 0;
    }
    case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(lParam); mm->ptMinTrackSize.x = S(640); mm->ptMinTrackSize.y = S(420); return 0; }
    case WM_SIZE: if (wParam != SIZE_MINIMIZED) relayoutMachinesWin(hwnd); return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkMode(hdc, OPAQUE); SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_NOTIFY: {
      auto* hdr = reinterpret_cast<NMHDR*>(lParam);
      if (hdr && hdr->idFrom == kIdMachList && hdr->code == LVN_ITEMCHANGED) {
        auto* lv = reinterpret_cast<NMLISTVIEW*>(lParam);
        if (lv->uChanged & LVIF_STATE) {
          if (lv->uNewState & LVIS_SELECTED) {
            g_selectedIndex = lv->iItem;
            syncClientOptionsUI(); updateLayoutWindowState();
          } else if ((lv->uOldState & LVIS_SELECTED) &&
                     ListView_GetNextItem(g_machList, -1, LVNI_SELECTED) < 0) {
            g_selectedIndex = -1;
            syncClientOptionsUI(); updateLayoutWindowState();
          }
        }
      }
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam), code = HIWORD(wParam);
      if (g_syncingUI) return 0;
      if (id == kIdAdd && code == BN_CLICKED) {
        sanitizeConfigBeforeSaveOrStart();
        bool updated = false; std::string err;
        int idx = osyn::ui::addOrUpdateClientScreen(g_cfg, getTextUtf8(g_newName), getTextUtf8(g_newIp), updated, err);
        if (idx < 0) { appendLog(err); return 0; }
        g_dragSession.reset();
        g_selectedIndex = idx;
        if (!updated) { setTextW(g_newName, L""); setTextW(g_newIp, L""); }
        if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
        refreshMachinesList(); updateLayoutWindowState();
      } else if (id == kIdRemove && code == BN_CLICKED) {
        int sel = ListView_GetNextItem(g_machList, -1, LVNI_SELECTED);
        if (sel < 0) sel = g_selectedIndex;
        std::string removed, err;
        if (!osyn::ui::removeClientScreen(g_cfg, sel, removed, err)) { appendLog(err); return 0; }
        g_dragSession.reset();
        g_selectedIndex = -1;
        if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
        refreshMachinesList(); updateLayoutWindowState();
      } else if ((id == kIdOptSwap || id == kIdOptInvV || id == kIdOptInvH) && code == BN_CLICKED) {
        if (g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) && !g_cfg.screens[size_t(g_selectedIndex)].isHost) {
          auto& s = g_cfg.screens[size_t(g_selectedIndex)];
          s.swapCmdCtrl = (SendMessageW(g_optSwap, BM_GETCHECK, 0, 0) == BST_CHECKED);
          s.invertScrollV = (SendMessageW(g_optInvV, BM_GETCHECK, 0, 0) == BST_CHECKED);
          s.invertScrollH = (SendMessageW(g_optInvH, BM_GETCHECK, 0, 0) == BST_CHECKED);
          if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
          refreshMachinesList(); updateLayoutWindowState();
        }
      } else if (id == kIdOptScale && code == CBN_SELCHANGE) {
        if (g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) && !g_cfg.screens[size_t(g_selectedIndex)].isHost) {
          static const double kScales[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
          int idx = int(SendMessageW(g_optScaleCombo, CB_GETCURSEL, 0, 0));
          if (idx >= 0 && idx < 6) g_cfg.screens[size_t(g_selectedIndex)].mouseScale = kScales[idx];
          if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
          refreshMachinesList(); updateLayoutWindowState();
        }
      } else if (id == kIdMachOpenLayout && code == BN_CLICKED) showLayoutWindow();
      else if (id == kIdMachSave && code == BN_CLICKED) saveConfigWithLog();
      else if (id == kIdMachClose && code == BN_CLICKED) DestroyWindow(hwnd);
      return 0;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
      g_machinesWin = g_machAddGrp = g_addLbl = g_newName = g_newIpLbl = g_newIp = g_addBtn = nullptr;
      g_machList = g_machOptGrp = g_optSwap = g_optInvV = g_optInvH = nullptr;
      g_optScaleLbl = g_optScaleCombo = nullptr;
      g_removeBtn = g_machLayoutBtn = g_machSaveBtn = g_machCloseBtn = nullptr;
      return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showMachinesWindow() {
  if (g_machinesWin && IsWindow(g_machinesWin)) {
    refreshMachinesList(); ShowWindow(g_machinesWin, SW_RESTORE); SetForegroundWindow(g_machinesWin); return;
  }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = machinesWinProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyMachinesWin"; wc.hIcon = g_appIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc); reg = true;
  }
  g_machinesWin = CreateWindowExW(0, L"OpenSynergyMachinesWin", wTr("控制机器列表与单机选项", "Controlled Machines").c_str(),
                                  WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, S(760), S(500),
                                  g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  5. Help Sub-window
// ============================================================================
LRESULT CALLBACK helpProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      std::wstring full = toCrLf(utf8ToWide(osyn::ui::localizedFullHelpBody())) +
                          L"\r\n\r\n" + wTr("配置文件：", "Config: ") + utf8ToWide(g_configPathUtf8);
      g_helpEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", full.c_str(),
                                   WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                                   0, 0, 620, 440, hwnd, nullptr, nullptr, nullptr);
      applyFont(g_helpEdit, g_uiFont);
      g_helpCloseBtn = mkButton(hwnd, kIdHelpClose, tr("我知道了", "Got It"));
      return 0;
    }
    case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(lParam); mm->ptMinTrackSize.x = S(500); mm->ptMinTrackSize.y = S(380); return 0; }
    case WM_SIZE: {
      int cw = LOWORD(lParam), ch = HIWORD(lParam), pad = S(12), btnW = S(92), btnH = S(28);
      if (g_helpEdit) MoveWindow(g_helpEdit, pad, pad, std::max(S(100), cw - pad * 2), std::max(S(80), ch - pad * 3 - btnH), FALSE);
      if (g_helpCloseBtn) MoveWindow(g_helpCloseBtn, std::max(pad, cw - pad - btnW), std::max(pad, ch - pad - btnH), btnW, btnH, FALSE);
      RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
      return 0;
    }
    case WM_COMMAND: if (LOWORD(wParam) == kIdHelpClose) { DestroyWindow(hwnd); return 0; } break;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY: g_helpWin = g_helpEdit = g_helpCloseBtn = nullptr; return 0;
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void showHelpWindow() {
  if (g_helpWin && IsWindow(g_helpWin)) { DestroyWindow(g_helpWin); }
  static bool reg = false;
  if (!reg) {
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = helpProc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenSynergyHelpWin"; wc.hIcon = g_appIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc); reg = true;
  }
  g_helpWin = CreateWindowExW(0, L"OpenSynergyHelpWin", utf8ToWide(osyn::ui::fullHelpTitle()).c_str(),
                              WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, S(680), S(560),
                              g_main, nullptr, GetModuleHandleW(nullptr), nullptr);
}

// ============================================================================
//  6. Main Window
// ============================================================================
HMENU buildMainMenu() {
  HMENU bar = CreateMenu();
  HMENU mService = CreatePopupMenu();
  AppendMenuW(mService, MF_STRING, kIdStart, wTr("启动共享(&R)", "Start Sharing(&R)").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdSvc, wTr("启用锁屏后台服务(&L)", "Enable Lock-Screen Service(&L)").c_str());
  AppendMenuW(mService, MF_STRING, kIdSvcUninst, wTr("卸载锁屏后台服务(&U)", "Uninstall Service(&U)").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdSave, wTr("保存配置(&S)", "Save Config(&S)").c_str());
  AppendMenuW(mService, MF_STRING, kIdExit, wTr("退出(&X)", "Exit(&X)").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mService), wTr("服务(&S)", "Service(&S)").c_str());

  HMENU mConfig = CreatePopupMenu();
  AppendMenuW(mConfig, MF_STRING, kIdMenuServerCfg, wTr("服务端配置 (主机模式)...", "Server Config (Host)...").c_str());
  AppendMenuW(mConfig, MF_STRING, kIdMenuClientCfg, wTr("客户端配置 (被控机模式)...", "Client Config...").c_str());
  AppendMenuW(mConfig, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mConfig, MF_STRING, kIdMenuClipSync, wTr("同步剪贴板 (实时生效)", "Clipboard Sync (Live)").c_str());
  AppendMenuW(mConfig, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mConfig, MF_STRING, kIdCopyIp, wTr("复制本机局域网 IP", "Copy Local LAN IP").c_str());
  AppendMenuW(mConfig, MF_STRING, kIdRefreshIp, wTr("刷新本机局域网 IP", "Refresh LAN IP").c_str());
  AppendMenuW(mConfig, MF_SEPARATOR, 0, nullptr);
  HMENU mLang = CreatePopupMenu();
  AppendMenuW(mLang, MF_STRING, kIdLangAuto, wTr("跟随系统 (Auto)", "System Auto").c_str());
  AppendMenuW(mLang, MF_STRING, kIdLangZh, L"\u7B80\u4F53\u4E2D\u6587");
  AppendMenuW(mLang, MF_STRING, kIdLangEn, L"English");
  AppendMenuW(mConfig, MF_POPUP, reinterpret_cast<UINT_PTR>(mLang), wTr("语言 / Language", "Language / 语言").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mConfig), wTr("连接配置(&C)", "Config(&C)").c_str());

  HMENU mHost = CreatePopupMenu();
  AppendMenuW(mHost, MF_STRING, kIdMenuLayout, wTr("屏幕布局...", "Screen Layout...").c_str());
  AppendMenuW(mHost, MF_STRING, kIdMenuMachines, wTr("控制机器列表...", "Controlled Machines...").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mHost), wTr("主机管理(&M)", "Host(&M)").c_str());

  HMENU mHelp = CreatePopupMenu();
  AppendMenuW(mHelp, MF_STRING, kIdHelp, wTr("使用说明与快速上手...", "User Guide...").c_str());
  AppendMenuW(mHelp, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mHelp, MF_STRING, kIdAbout, wTr("关于 OpenSynergy", "About OpenSynergy").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mHelp), wTr("帮助(&H)", "Help(&H)").c_str());
  return bar;
}

void rebuildMainMenu(HWND hwnd) {
  if (!hwnd || !IsWindow(hwnd)) return;
  HMENU oldMenu = g_menuBar;
  g_menuBar = buildMainMenu();
  SetMenu(hwnd, g_menuBar);
  if (oldMenu) DestroyMenu(oldMenu);
  syncMenuStates();
  DrawMenuBar(hwnd);
}

void rebuildLangCombos() {
  g_syncingUI = true;
  int idx = osyn::i18n::langPrefToIndex(g_cfg.language);
  if (g_mainLangCombo && IsWindow(g_mainLangCombo)) {
    SendMessageW(g_mainLangCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("跟随系统", "Auto").c_str()));
    SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587"));
    SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
    SendMessageW(g_mainLangCombo, CB_SETCURSEL, idx, 0);
  }
  if (g_cfgLangCombo && IsWindow(g_cfgLangCombo)) {
    SendMessageW(g_cfgLangCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("跟随系统 (Auto)", "System Auto").c_str()));
    SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587"));
    SendMessageW(g_cfgLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
    SendMessageW(g_cfgLangCombo, CB_SETCURSEL, idx, 0);
  }
  g_syncingUI = false;
}

void syncLangComboSelection() {
  g_syncingUI = true;
  int idx = osyn::i18n::langPrefToIndex(g_cfg.language);
  if (g_mainLangCombo && IsWindow(g_mainLangCombo)) {
    if (SendMessageW(g_mainLangCombo, CB_GETCURSEL, 0, 0) != idx) {
      SendMessageW(g_mainLangCombo, CB_SETCURSEL, idx, 0);
    }
  }
  if (g_cfgLangCombo && IsWindow(g_cfgLangCombo)) {
    if (SendMessageW(g_cfgLangCombo, CB_GETCURSEL, 0, 0) != idx) {
      SendMessageW(g_cfgLangCombo, CB_SETCURSEL, idx, 0);
    }
  }
  g_syncingUI = false;
}

void applyLocalizedTexts() {
  if (g_main && IsWindow(g_main)) {
    rebuildMainMenu(g_main);
    SetWindowTextW(g_main, wTr("OpenSynergy — 跨系统键鼠共享", "OpenSynergy — Cross-Platform Software KVM").c_str());
    setTextUtf8(g_statusGrp, tr("连接状态", "Connection Status"));
    setTextUtf8(g_startBtn, (g_engine || g_lastSvcState == osyn::ServiceState::Running) ? tr("停止共享", "Stop Sharing") : tr("启动共享", "Start Sharing"));
    setTextUtf8(g_copyIpBtn, tr("复制 IP", "Copy IP"));
    addTooltip(g_main, g_copyIpBtn, osyn::ui::tooltipCopyIp());
    addTooltip(g_main, g_mainLangCombo, osyn::ui::tooltipLanguage());
    setTextUtf8(g_approveGrp, tr("新设备接入请求", "Incoming Client Request"));
    setTextUtf8(g_approveAllowBtn, tr("允许并加入", "Approve & Add"));
    setTextUtf8(g_approveRejectBtn, tr("拒绝", "Reject"));
    setTextUtf8(g_clipGrp, tr("剪贴板传输", "Clipboard Transfer"));
    if (!g_engine) setTextUtf8(g_clipActBtn, tr("取消", "Cancel"));
    setTextUtf8(g_logGrp, tr("运行日志", "Runtime Logs"));
    setTextUtf8(g_logHint, tr("连接握手、加密指纹、跨屏切换与剪贴板日志", "Connection, encryption, switching & clipboard logs"));
    setTextUtf8(g_exportLogBtn, tr("导出日志", "Export"));
    setTextUtf8(g_copyLogBtn, tr("复制", "Copy"));
    setTextUtf8(g_clearLogBtn, tr("清空", "Clear"));
  }

  rebuildLangCombos();

  if (g_cfgWin && IsWindow(g_cfgWin)) {
    SetWindowTextW(g_cfgWin, wTr("连接与高级配置 — OpenSynergy", "Connection & Advanced Settings — OpenSynergy").c_str());
    setTextUtf8(g_cfgRoleGrp, tr("角色与基础参数", "Role & Basic Network"));
    setTextUtf8(g_roleServer, tr("主机 (Server) · 接物理键鼠", "Host (Server)"));
    setTextUtf8(g_roleClient, tr("被控机 (Client) · 接收控制", "Client"));
    setTextUtf8(g_nameLbl, tr("本机名称", "Name"));
    setTextUtf8(g_portLbl, tr("端口", "Port"));
    setTextUtf8(g_backendLbl, tr("后端", "Backend"));
    g_syncingUI = true;
    SendMessageW(g_backend, CB_RESETCONTENT, 0, 0);
    SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("真实键鼠", "Real").c_str()));
    SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("虚拟测试 (Null)", "Null Test").c_str()));
    SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
    g_syncingUI = false;

    setTextUtf8(g_cfgSrvGrp, tr("服务端（主机）网络与管理", "Host Network & Management"));
    setTextUtf8(g_cfgCopyIpBtn, tr("复制 IP", "Copy IP"));
    addTooltip(g_cfgWin, g_cfgCopyIpBtn, osyn::ui::tooltipCopyIp());
    setTextUtf8(g_cfgRefreshIpBtn, tr("刷新", "Refresh"));
    setTextUtf8(g_cfgOpenLayoutBtn, tr("屏幕布局...", "Screen Layout..."));
    setTextUtf8(g_cfgOpenMachinesBtn, tr("控制机器列表...", "Controlled Machines..."));

    setTextUtf8(g_cfgCliGrp, tr("客户端连接与局域网发现", "Client Target & LAN Discovery"));
    setTextUtf8(g_serverLbl, tr("主机 IP", "Host IP"));
    setTextUtf8(g_discLbl, tr("局域网主机", "LAN Hosts"));
    setTextUtf8(g_discScanBtn, tr("扫描", "Scan"));
    setTextUtf8(g_discUseBtn, tr("使用", "Use"));

    setTextUtf8(g_cfgSecGrp, tr("安全加密与配对 (Noise_XX)", "Security & Pairing (Noise_XX E2E)"));
    setTextUtf8(g_chkEncrypt, tr("启用端到端加密", "E2E Encryption"));
    setTextUtf8(g_chkReqPair, tr("启用 PIN 配对/信任", "Require PIN / Trust"));
    setTextUtf8(g_pinLbl, tr("配对 PIN", "PIN"));
    setCueBanner(g_pinEdit, tr("6位数字(留空自动)", "6 digits (auto)"));
    setTextUtf8(g_chkDiscovery, tr("启用局域网自动发现", "LAN Auto-Discovery"));

    setTextUtf8(g_cfgBehavGrp, tr("剪贴板、防误触切屏与行为设置", "Clipboard, Edge Switching & Behavior"));
    setTextUtf8(g_clipSync, tr("启用剪贴板同步", "Clipboard Sync"));
    setTextUtf8(g_clipMaxLbl, tr("上限(MB)", "Max(MB)"));
    setTextUtf8(g_chkClipText, tr("文字", "Text"));
    setTextUtf8(g_chkClipImg, tr("图片", "Image"));
    setTextUtf8(g_chkClipFile, tr("文件", "Files"));
    setTextUtf8(g_chkClipLazy, tr("大文件按需拉取(Lazy)", "Lazy Transfer"));
    setTextUtf8(g_dcLbl, tr("死角保护(px)", "Dead Corner(px)"));
    setTextUtf8(g_delayLbl, tr("切屏延迟(ms)", "Switch Delay(ms)"));
    setTextUtf8(g_chkReqMod, tr("需按 Alt/Ctrl 切屏", "Require Alt/Ctrl"));
    setTextUtf8(g_chkDoubleTap, tr("双击边缘切屏", "Double-Tap Edge"));
    setTextUtf8(g_chkHotkeys, tr("全局快捷键 (Ctrl+Alt+Esc/数字/方向键)", "Hotkeys (Ctrl+Alt+Esc / 1..9 / Arrows)"));
    setTextUtf8(g_chkDragDrop, tr("跨机文件拖拽", "Cross-Machine Drag & Drop"));
    setTextUtf8(g_chkWake, tr("切入自动唤醒屏幕", "Wake Display on Enter"));
    setTextUtf8(g_chkCue, tr("切屏光环视觉提示", "Visual Switch Cue"));
    setTextUtf8(g_chkAutoStart, tr("打开软件自动共享", "Auto-Start Sharing"));
    setTextUtf8(g_chkLaunchLogin, tr("开机自启动", "Launch at Login"));
    setTextUtf8(g_chkCloseTray, tr("关闭最小化到托盘", "Close to Tray"));
    setTextUtf8(g_cfgLangLbl, tr("界面语言 / Language", "Language / 界面语言"));
    addTooltip(g_cfgWin, g_cfgLangCombo, osyn::ui::tooltipLanguage());
    setTextUtf8(g_cfgLangHint, tr("切换后实时生效并自动保存", "Applies immediately & saves automatically"));

    setTextUtf8(g_cfgSvcGrp, tr("Windows 锁屏与 UAC 后台服务", "Windows Lock-Screen & UAC Service"));
    if (g_chkUseWinSvc) {
      setTextUtf8(g_chkUseWinSvc, tr("启动共享时默认使用锁屏/UAC 后台服务（推荐，支持 Win+L 锁屏控制）",
                                     "Use Lock-Screen & UAC Service on Start Sharing (recommended)"));
    }
    addTooltip(g_cfgWin, g_cfgSvcBtn, osyn::ui::tooltipLockScreenService());
    setTextUtf8(g_cfgSvcUninstBtn, tr("卸载服务", "Uninstall"));
    setTextUtf8(g_cfgSaveBtn, tr("保存配置", "Save Config"));
    addTooltip(g_cfgWin, g_cfgSaveBtn, osyn::ui::tooltipSaveConfig());
    setTextUtf8(g_cfgCloseBtn, tr("关闭", "Close"));
  }

  if (g_layoutWin && IsWindow(g_layoutWin)) {
    SetWindowTextW(g_layoutWin, wTr("屏幕布局 — 主机管理", "Screen Layout — Host").c_str());
    setTextUtf8(g_layoutHint, osyn::ui::serverLayoutHint());
    setTextUtf8(g_quickLbl, tr("快捷定位：", "Quick Place:"));
    setTextUtf8(g_placeLeftBtn, tr("← 放左", "← Left"));
    setTextUtf8(g_placeRightBtn, tr("→ 放右", "→ Right"));
    setTextUtf8(g_placeTopBtn, tr("↑ 放上", "↑ Above"));
    setTextUtf8(g_placeBottomBtn, tr("↓ 放下", "↓ Below"));
    setTextUtf8(g_layoutMachinesBtn, tr("控制机器列表...", "Machines..."));
    setTextUtf8(g_layoutSaveBtn, tr("保存配置", "Save"));
  }

  if (g_machinesWin && IsWindow(g_machinesWin)) {
    SetWindowTextW(g_machinesWin, wTr("控制机器列表与单机选项", "Controlled Machines & Per-Client Options").c_str());
    setTextUtf8(g_machAddGrp, tr("添加 / 更新被控机", "Add / Update Client"));
    setTextUtf8(g_addLbl, tr("被控机名称：", "Name:"));
    setTextUtf8(g_newIpLbl, tr("备注/IP(可选)：", "Note / IP:"));
    setTextUtf8(g_addBtn, tr("添加 / 更新", "Add / Update"));
    auto setColTitle = [&](int idx, const char* title) {
      std::wstring wt = utf8ToWide(title);
      LVCOLUMNW col{}; col.mask = LVCF_TEXT; col.pszText = const_cast<LPWSTR>(wt.c_str());
      ListView_SetColumn(g_machList, idx, &col);
    };
    setColTitle(0, tr("屏幕名称", "Screen"));
    setColTitle(1, tr("状态", "Status"));
    setColTitle(2, tr("备注 / IP", "Note / IP"));
    setColTitle(3, tr("映射选项", "Options"));
    setColTitle(4, tr("分辨率", "Size"));
    setTextUtf8(g_machOptGrp, tr("选中被控机独立选项（实时生效）", "Per-Client Options (Live)"));
    setTextUtf8(g_optSwap, tr("互换 Ctrl ↔ Cmd (Mac↔Win)", "Swap Ctrl ↔ Cmd"));
    setTextUtf8(g_optInvV, tr("翻转垂直滚轮", "Invert V-Scroll"));
    setTextUtf8(g_optInvH, tr("翻转水平滚轮", "Invert H-Scroll"));
    setTextUtf8(g_optScaleLbl, tr("指针倍率", "Speed"));
    setTextUtf8(g_removeBtn, tr("删除选中被控机", "Remove Client"));
    setTextUtf8(g_machLayoutBtn, tr("屏幕布局...", "Screen Layout..."));
    setTextUtf8(g_machSaveBtn, tr("保存配置", "Save"));
    setTextUtf8(g_machCloseBtn, tr("关闭", "Close"));
  }

  if (g_helpWin && IsWindow(g_helpWin)) {
    SetWindowTextW(g_helpWin, utf8ToWide(osyn::ui::fullHelpTitle()).c_str());
    if (g_helpEdit) {
      std::wstring full = toCrLf(utf8ToWide(osyn::ui::localizedFullHelpBody())) +
                          L"\r\n\r\n" + wTr("配置文件：", "Config: ") + utf8ToWide(g_configPathUtf8);
      SetWindowTextW(g_helpEdit, full.c_str());
    }
    if (g_helpCloseBtn) setTextUtf8(g_helpCloseBtn, tr("我知道了", "Got It"));
  }

  refreshAllViews();
  if (g_engine) updateStatusDisplay();
  else refreshServiceStatus(true);
  if (g_main && IsWindow(g_main)) relayoutMain(g_main);
  if (g_cfgWin && IsWindow(g_cfgWin)) relayoutConfigWin(g_cfgWin);
  if (g_layoutWin && IsWindow(g_layoutWin)) relayoutLayoutWin(g_layoutWin);
  if (g_machinesWin && IsWindow(g_machinesWin)) relayoutMachinesWin(g_machinesWin);
}

void setLanguagePreference(const std::string& pref) {
  std::string norm = osyn::i18n::normalizeLangPref(pref);
  g_cfg.language = norm;
  osyn::i18n::setLangFromConfig(norm);
  applyLocalizedTexts();

  applyConfigWindowToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string err;
  osyn::saveConfig(g_configPathUtf8, g_cfg, err);

  appendLog(std::string(tr("界面语言已切换为：", "UI language switched to: ")) +
            osyn::i18n::langPrefDisplayName(norm));
}

void relayoutMain(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  int W = std::max(S(640), int(rc.right - rc.left)), H = std::max(S(420), int(rc.bottom - rc.top));
  int pad = S(12), cw = W - pad * 2, y = pad;

  int statusH = S(106);
  MoveWindow(g_statusGrp, pad, y, cw, statusH, FALSE);
  {
    int startW = S(104), rightColW = S(104);
    int rightBtnX = pad + cw - S(14) - startW;
    MoveWindow(g_startBtn, rightBtnX, y + S(18), startW, S(26), FALSE);
    MoveWindow(g_copyIpBtn, pad + cw - S(14) - rightColW, y + S(48), rightColW, S(22), FALSE);
    MoveWindow(g_mainLangCombo, pad + cw - S(14) - rightColW, y + S(74), rightColW, S(110), FALSE);
    MoveWindow(g_status, pad + S(14), y + S(22), std::max(S(160), rightBtnX - (pad + S(22))), S(20), FALSE);
    MoveWindow(g_infoLine, pad + S(14), y + S(50), std::max(S(180), cw - S(36) - rightColW), S(18), FALSE);
    MoveWindow(g_subInfoLine, pad + S(14), y + S(76), std::max(S(180), cw - S(36) - rightColW), S(18), FALSE);
  }
  y += statusH + S(8);

  HWND apprCtrls[] = {g_approveGrp, g_approveLbl, g_approveAllowBtn, g_approveRejectBtn};
  showGroup(apprCtrls, 4, g_showApproveBanner);
  if (g_showApproveBanner) {
    int bh = S(50);
    MoveWindow(g_approveGrp, pad, y, cw, bh, FALSE);
    int rejW = S(64), allowW = S(104);
    MoveWindow(g_approveRejectBtn, pad + cw - S(12) - rejW, y + S(18), rejW, S(24), FALSE);
    MoveWindow(g_approveAllowBtn, pad + cw - S(12) - rejW - S(6) - allowW, y + S(18), allowW, S(24), FALSE);
    MoveWindow(g_approveLbl, pad + S(12), y + S(21), std::max(S(120), cw - S(36) - rejW - allowW), S(18), FALSE);
    y += bh + S(8);
  }

  HWND clipCtrls[] = {g_clipGrp, g_clipLbl, g_clipActBtn};
  showGroup(clipCtrls, 3, g_showClipBanner);
  if (g_showClipBanner) {
    int bh = S(48);
    MoveWindow(g_clipGrp, pad, y, cw, bh, FALSE);
    int actW = S(86);
    MoveWindow(g_clipActBtn, pad + cw - S(12) - actW, y + S(17), actW, S(24), FALSE);
    MoveWindow(g_clipLbl, pad + S(12), y + S(20), std::max(S(120), cw - S(30) - actW), S(18), FALSE);
    y += bh + S(8);
  }

  int logH = std::max(S(140), H - y - pad);
  MoveWindow(g_logGrp, pad, y, cw, logH, FALSE);
  {
    int clrW = S(64), cpW = S(64), expW = S(70), lvlW = S(72), btnH = S(23);
    int rx = pad + cw - S(12);
    rx -= clrW; MoveWindow(g_clearLogBtn, rx, y + S(18), clrW, btnH, FALSE);
    rx -= (S(6) + cpW); MoveWindow(g_copyLogBtn, rx, y + S(18), cpW, btnH, FALSE);
    rx -= (S(6) + expW); MoveWindow(g_exportLogBtn, rx, y + S(18), expW, btnH, FALSE);
    rx -= (S(6) + lvlW); MoveWindow(g_logLevel, rx, y + S(17), lvlW, S(90), FALSE);
    MoveWindow(g_logHint, pad + S(14), y + S(21), std::max(S(80), rx - (pad + S(22))), S(18), FALSE);
    MoveWindow(g_log, pad + S(12), y + S(46), cw - S(24), std::max(S(60), logH - S(58)), FALSE);
  }
  RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void exportLogsDialog(HWND hwnd) {
  wchar_t fileBuf[MAX_PATH] = L"open-synergy-logs.txt";
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter = L"Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = fileBuf;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrDefExt = L"txt";
  if (GetSaveFileNameW(&ofn)) {
    std::string err;
    std::string pathUtf8 = wideToUtf8(fileBuf);
    if (osyn::Logger::instance().exportToFile(pathUtf8, err)) {
      appendLog(std::string(tr("日志已导出：", "Logs exported: ")) + pathUtf8);
    } else {
      appendLog(err);
    }
  }
}

LRESULT CALLBACK mainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_main.store(hwnd, std::memory_order_release);
      g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
      g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
      if (g_tooltip) {
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, S(360));
        SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);
      }

      g_statusGrp = mkGroup(hwnd, tr("连接状态", "Connection Status"));
      g_status = mkLabel(hwnd, tr("● 未启动（点击「启动共享」开始）", "● Stopped (click Start Sharing)"), g_boldFont);
      g_infoLine = mkLabel(hwnd, "");
      g_subInfoLine = mkLabel(hwnd, "", g_smallFont);
      g_startBtn = mkButton(hwnd, kIdStart, tr("启动共享", "Start Sharing"));
      g_copyIpBtn = mkButton(hwnd, kIdCopyIp, tr("复制 IP", "Copy IP"), osyn::ui::tooltipCopyIp());
      g_mainLangCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                        0, 0, 104, 110, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdMainLang)), nullptr, nullptr);
      applyFont(g_mainLangCombo, g_smallFont);
      SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("跟随系统", "Auto").c_str()));
      SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587"));
      SendMessageW(g_mainLangCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
      SendMessageW(g_mainLangCombo, CB_SETCURSEL, osyn::i18n::langPrefToIndex(g_cfg.language), 0);
      addTooltip(hwnd, g_mainLangCombo, osyn::ui::tooltipLanguage());

      g_approveGrp = mkGroup(hwnd, tr("新设备接入请求", "Incoming Client Request"));
      g_approveLbl = mkLabel(hwnd, "", g_boldFont);
      g_approveAllowBtn = mkButton(hwnd, kIdApproveAllow, tr("允许并加入", "Approve & Add"));
      g_approveRejectBtn = mkButton(hwnd, kIdApproveReject, tr("拒绝", "Reject"));

      g_clipGrp = mkGroup(hwnd, tr("剪贴板传输", "Clipboard Transfer"));
      g_clipLbl = mkLabel(hwnd, "", g_smallFont);
      g_clipActBtn = mkButton(hwnd, kIdClipAct, tr("取消", "Cancel"));

      g_logGrp = mkGroup(hwnd, tr("运行日志", "Runtime Logs"));
      g_logHint = mkLabel(hwnd, tr("连接握手、加密指纹、跨屏切换与剪贴板日志", "Connection, encryption, switching & clipboard logs"), g_smallFont);
      g_logLevel = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                                   0, 0, 72, 90, hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdLogLevel)), nullptr, nullptr);
      applyFont(g_logLevel, g_smallFont);
      SendMessageW(g_logLevel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Debug"));
      SendMessageW(g_logLevel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Info"));
      SendMessageW(g_logLevel, CB_SETCURSEL, 1, 0);
      g_exportLogBtn = mkButton(hwnd, kIdExportLog, tr("导出日志", "Export"));
      g_copyLogBtn = mkButton(hwnd, kIdCopyLog, tr("复制", "Copy"));
      g_clearLogBtn = mkButton(hwnd, kIdClearLog, tr("清空", "Clear"));
      g_log = mkEdit(hwnd, kIdLog, "", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      applyFont(g_log, g_monoFont ? g_monoFont : g_uiFont);
      SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);

      updateTrayIcon(hwnd);
      refreshLanIps(false);
      refreshAllViews();
      relayoutMain(hwnd);
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(lParam); mm->ptMinTrackSize.x = S(680); mm->ptMinTrackSize.y = S(440); return 0; }
    case WM_SIZE: if (wParam != SIZE_MINIMIZED) relayoutMain(hwnd); return 0;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE); SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
      if (ctrl == g_status) SetTextColor(hdc, g_statusColor);
      else if (ctrl == g_subInfoLine || ctrl == g_logHint) SetTextColor(hdc, RGB(88, 96, 106));
      else if (ctrl == g_approveLbl) SetTextColor(hdc, RGB(22, 96, 178));
      else SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case kMsgTray: {
      if (lParam == WM_LBUTTONDBLCLK) {
        ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); SetForegroundWindow(hwnd);
      } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        showTrayMenu(hwnd);
      }
      return 0;
    }
    case WM_TIMER:
      if (g_cfgWin && IsWindow(g_cfgWin) && IsWindowVisible(g_cfgWin)) refreshDiscoveredCombo();
      if (g_engine) {
        if (g_cfg.role == osyn::Role::Server && !g_dragSession.active()) {
          auto snap = g_engine->screensSnapshot();
          if (snap.size() == g_cfg.screens.size()) {
            for (size_t i = 0; i < snap.size(); ++i) {
              if (snap[i].w != g_cfg.screens[i].w || snap[i].h != g_cfg.screens[i].h ||
                  snap[i].x != g_cfg.screens[i].x || snap[i].y != g_cfg.screens[i].y ||
                  snap[i].monitors.size() != g_cfg.screens[i].monitors.size()) {
                g_cfg.screens = snap;
                refreshMachinesList(); updateLayoutWindowState();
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
      int id = LOWORD(wParam), code = HIWORD(wParam);
      switch (id) {
        case kIdShowMain: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); SetForegroundWindow(hwnd); break;
        case kIdStart: startStop(); break;
        case kIdReturnHost: if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->returnToHost(); break;
        case kIdSvc: toggleLockScreenService(hwnd); break;
        case kIdSvcUninst: uninstallLockScreenService(hwnd); break;
        case kIdSave: saveConfigWithLog(); break;
        case kIdExit: g_quitting = true; DestroyWindow(hwnd); break;
        case kIdMenuSettings: showConfigWindow(false, g_cfg.role); break;
        case kIdMenuServerCfg: showConfigWindow(true, osyn::Role::Server); break;
        case kIdMenuClientCfg: showConfigWindow(true, osyn::Role::Client); break;
        case kIdMenuClipSync:
          g_cfg.clipboardSync = !g_cfg.clipboardSync;
          if (g_engine) g_engine->setClipboardSyncLive(g_cfg.clipboardSync);
          refreshAllViews();
          break;
        case kIdCopyIp: if (!g_primaryLanIp.empty()) { copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp)); appendLog(std::string(tr("已复制 IP：", "Copied IP: ")) + g_primaryLanIp); } break;
        case kIdRefreshIp: refreshLanIps(true); break;
        case kIdLangAuto: setLanguagePreference("auto"); break;
        case kIdLangZh: setLanguagePreference("zh"); break;
        case kIdLangEn: setLanguagePreference("en"); break;
        case kIdMainLang:
          if (!g_syncingUI && code == CBN_SELCHANGE) {
            int sel = int(SendMessageW(g_mainLangCombo, CB_GETCURSEL, 0, 0));
            setLanguagePreference(osyn::i18n::langPrefFromIndex(sel));
          }
          break;
        case kIdMenuLayout: showLayoutWindow(); break;
        case kIdMenuMachines: showMachinesWindow(); break;
        case kIdHelp: showHelpWindow(); break;
        case kIdAbout:
          MessageBoxW(hwnd, utf8ToWide(std::string("OpenSynergy 0.0.4\n") + osyn::ui::appSubtitle() +
                                       "\n\n" + tr("配置文件：", "Config: ") + g_configPathUtf8).c_str(),
                      L"OpenSynergy", MB_OK | MB_ICONINFORMATION);
          break;
        case kIdApproveAllow:
          if (g_engine && !g_pendingApproveName.empty()) {
            if (g_engine->approvePendingClient(g_pendingApproveName, true, g_pendingApproveFp)) {
              g_cfg.screens = g_engine->screensSnapshot();
              g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
              appendLog(std::string(tr("已批准并添加被控机：", "Approved client: ")) + g_pendingApproveName);
              g_pendingApproveName.clear(); g_pendingApproveFp.clear(); g_showApproveBanner = false;
              saveConfigWithLog(); relayoutMain(hwnd);
            }
          }
          break;
        case kIdApproveReject:
          if (g_engine && !g_pendingApproveName.empty()) {
            g_engine->rejectPendingClient(g_pendingApproveName);
            g_pendingApproveName.clear(); g_pendingApproveFp.clear(); g_showApproveBanner = false;
            relayoutMain(hwnd);
          }
          break;
        case kIdClipAct:
          if (g_engine) {
            if (g_engine->clipboardProgress().active) g_engine->cancelClipboardTransfer();
            else g_engine->pullPendingClipboard();
          }
          break;
        case kIdLogLevel:
          if (code == CBN_SELCHANGE) {
            int sel = int(SendMessageW(g_logLevel, CB_GETCURSEL, 0, 0));
            osyn::Logger::instance().setMinLevel(sel == 0 ? osyn::LogLevel::Debug : osyn::LogLevel::Info);
          }
          break;
        case kIdExportLog: exportLogsDialog(hwnd); break;
        case kIdCopyLog: {
          int len = GetWindowTextLengthW(g_log);
          if (len > 0) {
            std::wstring buf(size_t(len) + 1, L'\0');
            GetWindowTextW(g_log, &buf[0], len + 1); buf.resize(size_t(len));
            copyTextToClipboard(hwnd, buf);
          }
          break;
        }
        case kIdClearLog: SetWindowTextW(g_log, L""); break;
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
    case kMsgSvcDone: {
      SvcOpResult* res = reinterpret_cast<SvcOpResult*>(wParam);
      g_svcOpBusy.store(false, std::memory_order_release);
      if (res) {
        if (!res->message.empty()) appendLog(res->message);
        delete res;
      }
      g_startFailed = false;
      refreshServiceStatus(true);
      return 0;
    }
    case WM_CLOSE:
      if (g_cfg.closeToTray && !g_quitting) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
      }
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kTimerStatus);
      removeTrayIcon(hwnd);
      g_uiDiscovery.stop();
      osyn::Logger::instance().setSink(nullptr);
      if (g_engine) { g_engine->stop(); delete g_engine; g_engine = nullptr; }
      if (g_cfgWin && IsWindow(g_cfgWin)) DestroyWindow(g_cfgWin);
      if (g_layoutWin && IsWindow(g_layoutWin)) DestroyWindow(g_layoutWin);
      if (g_machinesWin && IsWindow(g_machinesWin)) DestroyWindow(g_machinesWin);
      if (g_helpWin && IsWindow(g_helpWin)) DestroyWindow(g_helpWin);
      g_log = nullptr; g_main.store(nullptr, std::memory_order_release);
      PostQuitMessage(0);
      return 0;
    default:
      if (g_msgTaskbarCreated != 0 && msg == g_msgTaskbarCreated) {
        g_trayAdded = false;
        updateTrayIcon(hwnd);
        return 0;
      }
      break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
  SetUnhandledExceptionFilter(unhandledCrashFilter);
  HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  bool comInitialized = (comHr == S_OK || comHr == S_FALSE);
  SetProcessDPIAware();
  {
    HDC screenDc = GetDC(nullptr);
    if (screenDc) { g_dpi = std::max(96, GetDeviceCaps(screenDc, LOGPIXELSX)); ReleaseDC(nullptr, screenDc); }
  }

  INITCOMMONCONTROLSEX icc{};
  icc.dwSize = sizeof(icc);
  icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
  InitCommonControlsEx(&icc);

  g_appIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
  if (!g_appIcon) g_appIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
  g_appIconSmall = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
  if (!g_appIconSmall) g_appIconSmall = g_appIcon;

  NONCLIENTMETRICSW ncm{}; ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
    g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW boldLf = ncm.lfMessageFont; boldLf.lfWeight = FW_SEMIBOLD;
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

  wchar_t homeW[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"USERPROFILE", homeW, MAX_PATH) == 0) GetEnvironmentVariableW(L"HOME", homeW, MAX_PATH);
  std::string homeUtf8 = wideToUtf8(homeW);
  g_configPathUtf8 = homeUtf8.empty() ? ".open-synergy.conf" : (homeUtf8 + "\\.open-synergy.conf");

  g_cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig(g_configPathUtf8, loaded, err)) g_cfg = loaded;
  }
  sanitizeConfigBeforeSaveOrStart();
  osyn::i18n::setLangFromConfig(g_cfg.language);

  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    auto vb = sc->virtualBounds();
    g_localScreenW = vb.w; g_localScreenH = vb.h;
    if (osyn::ScreenRect* h = g_cfg.hostScreen()) {
      h->monitors = sc->monitors();
      osyn::updateScreenSizePreserveAdjacency(g_cfg.screens, h->name, g_localScreenW, g_localScreenH);
    }
  }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = mainProc; wc.hInstance = hInstance;
  wc.lpszClassName = L"OpenSynergyMain";
  wc.hIcon = g_appIcon; wc.hIconSm = g_appIconSmall ? g_appIconSmall : g_appIcon;
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassExW(&wc)) return 1;

  g_menuBar = buildMainMenu();
  HWND mainHwnd = CreateWindowExW(0, L"OpenSynergyMain", wTr("OpenSynergy — 跨系统键鼠共享", "OpenSynergy — Cross-Platform Software KVM").c_str(),
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, S(820), S(560),
                                  nullptr, g_menuBar, hInstance, nullptr);
  g_main.store(mainHwnd, std::memory_order_release);
  if (!mainHwnd) return 1;

  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  refreshServiceStatus(true);
  ShowWindow(mainHwnd, nCmdShow);
  UpdateWindow(mainHwnd);

  appendLog(std::string(tr("OpenSynergy 0.0.4 已就绪。配置文件：", "OpenSynergy 0.0.4 ready. Config: ")) + g_configPathUtf8);
  if (g_cfg.autoStartSharing && osyn::queryWindowsServiceState() != osyn::ServiceState::Running) {
    startStop();
  }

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
  if (comInitialized) CoUninitialize();
  return 0;
}
