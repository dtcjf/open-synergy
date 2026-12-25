// OpenSynergy Windows GUI (Win32/GDI Unicode, Windows 7 SP1 x86 & Win10/11 x64 compatible).
// Unified cross-platform desktop utility architecture (matching macOS AppKit UI):
// - Single master window with Left Navigation Sidebar + Persistent Action Header + Contextual Banners
// - 5 unified pages: Overview, Screens & Devices (Canvas + Table + Per-Client Options),
//   Settings (General & System / Input & Clipboard / Security & Advanced), Logs, Help & Guide
// - Unified Menu Bar (Service / View / Tools / Help), Accelerators, and System Tray
// - Modern flat white cards on light neutral canvas, custom double-buffered Sidebar / Segmented Tabs / Primary CTA
// - Full Windows LocalSystem Lock-Screen & UAC Background Service integration with live status & log tailing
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
using osyn::ui::NavPage;
using osyn::ui::SettingsTab;

namespace {

int g_dpi = 96;
int S(int px) { return MulDiv(px, g_dpi, 96); }

// ---- Modern Neutral & Semantic Palette ----
constexpr COLORREF kColSidebarBg     = RGB(238, 242, 247);
constexpr COLORREF kColSurfaceBg     = RGB(246, 248, 251);
constexpr COLORREF kColCardBg        = RGB(255, 255, 255);
constexpr COLORREF kColCardBorder    = RGB(218, 224, 232);
constexpr COLORREF kColDivider       = RGB(226, 231, 238);
constexpr COLORREF kColAccent        = RGB(24, 104, 219);
constexpr COLORREF kColAccentHover   = RGB(17, 86, 188);
constexpr COLORREF kColAccentPress   = RGB(13, 72, 160);
constexpr COLORREF kColAccentSoft    = RGB(222, 236, 253);
constexpr COLORREF kColHoverSoft     = RGB(228, 233, 240);
constexpr COLORREF kColDanger        = RGB(212, 46, 48);
constexpr COLORREF kColDangerHover   = RGB(184, 34, 36);
constexpr COLORREF kColDangerPress   = RGB(156, 26, 28);
constexpr COLORREF kColSuccess       = RGB(22, 130, 62);
constexpr COLORREF kColWarn          = RGB(194, 104, 12);
constexpr COLORREF kColError         = RGB(196, 36, 36);
constexpr COLORREF kColTextPrimary   = RGB(26, 34, 46);
constexpr COLORREF kColTextSecondary = RGB(92, 104, 122);
constexpr COLORREF kColMutedDot      = RGB(148, 160, 176);

constexpr COLORREF kColBannerBlueBg  = RGB(236, 244, 254);
constexpr COLORREF kColBannerBlueBd  = RGB(82, 148, 236);
constexpr COLORREF kColBannerGrnBg   = RGB(234, 248, 239);
constexpr COLORREF kColBannerGrnBd   = RGB(46, 168, 96);

HBRUSH g_surfaceBrush = nullptr;
HBRUSH g_cardBrush = nullptr;
HBRUSH g_bannerBlueBrush = nullptr;
HBRUSH g_bannerGrnBrush = nullptr;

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

// ---- Global Handles & App State ----
HICON g_appIcon = nullptr;
HICON g_appIconSmall = nullptr;
std::atomic<HWND> g_main{nullptr};
HMENU g_menuBar = nullptr;
HWND g_tooltip = nullptr;
HFONT g_titleFont = nullptr, g_headingFont = nullptr, g_uiFont = nullptr;
HFONT g_boldFont = nullptr, g_smallFont = nullptr, g_monoFont = nullptr;
bool g_trayAdded = false;
bool g_quitting = false;
UINT g_msgTaskbarCreated = 0;

NavPage g_activePage = NavPage::Overview;
SettingsTab g_activeSettingsTab = SettingsTab::General;
bool g_configDirty = false;
bool g_syncingUI = false;

// Shell chrome
HWND g_sidebar = nullptr;
HWND g_pageTitle = nullptr, g_pageSubtitle = nullptr, g_dirtyLbl = nullptr;
HWND g_saveBtn = nullptr, g_startBtn = nullptr;

// Contextual banners (child of main window)
HWND g_approveBanner = nullptr, g_approveLbl = nullptr, g_approveAllowBtn = nullptr, g_approveRejectBtn = nullptr;
HWND g_clipBanner = nullptr, g_clipLbl = nullptr, g_clipActBtn = nullptr;
bool g_showApproveBanner = false;
bool g_showClipBanner = false;
std::string g_pendingApproveName;
std::string g_pendingApproveFp;

// Page containers
HWND g_pageOverview = nullptr, g_pageScreens = nullptr, g_pageSettings = nullptr;
HWND g_pageLogs = nullptr, g_pageHelp = nullptr;
HWND g_setTabGeneral = nullptr, g_setTabInput = nullptr, g_setTabSecurity = nullptr;

// Page 0: Overview controls
HWND g_ovStatusLbl = nullptr, g_ovReturnHostBtn = nullptr;
HWND g_ovRoleCaption = nullptr, g_roleSegment = nullptr, g_roleDesc = nullptr;
HWND g_ovNetTitle = nullptr, g_nameLbl = nullptr, g_name = nullptr;
HWND g_portLbl = nullptr, g_port = nullptr, g_ovBindSummary = nullptr;
HWND g_ipLbl = nullptr, g_ipCombo = nullptr;
HWND g_copyIpBtn = nullptr, g_refreshIpBtn = nullptr;
// Host section
HWND g_ovHostStats = nullptr, g_ovHostSec = nullptr, g_ovGoScreensBtn = nullptr, g_ovGoSecBtn = nullptr;
// Client section
HWND g_serverLbl = nullptr, g_serverHost = nullptr, g_cliConn = nullptr;
HWND g_discLbl = nullptr, g_discCombo = nullptr, g_discScanBtn = nullptr, g_discUseBtn = nullptr;
HWND g_ovClientSec = nullptr;
// Quick controls card
HWND g_ovQuickTitle = nullptr, g_ovClipCheck = nullptr, g_ovClipSummary = nullptr, g_ovClipMoreBtn = nullptr;
HWND g_ovLangLbl = nullptr, g_ovLangCombo = nullptr;
HWND g_ovSvcCaption = nullptr, g_ovSvcStatus = nullptr, g_ovSvcBtn = nullptr;

// Page 1: Screens & Devices controls
HWND g_clientNoticeLbl = nullptr, g_switchHostQuickBtn = nullptr;
HWND g_layoutSummary = nullptr, g_quickLbl = nullptr;
HWND g_placeLeftBtn = nullptr, g_placeRightBtn = nullptr, g_placeTopBtn = nullptr, g_placeBottomBtn = nullptr;
HWND g_layoutCanvas = nullptr, g_layoutHint = nullptr;
HWND g_devicesTitle = nullptr, g_newName = nullptr, g_newIp = nullptr, g_addBtn = nullptr, g_removeBtn = nullptr;
HWND g_machList = nullptr, g_machOptTitle = nullptr;
HWND g_optSwap = nullptr, g_optInvV = nullptr, g_optInvH = nullptr;
HWND g_optScaleLbl = nullptr, g_optScaleCombo = nullptr;

// Page 2: Settings controls
HWND g_settingsTabSeg = nullptr;
// Tab 0: General & System
HWND g_setStartupTitle = nullptr, g_chkAutoStart = nullptr, g_chkLaunchLogin = nullptr, g_chkCloseTray = nullptr;
HWND g_setLangTitle = nullptr, g_cfgLangLbl = nullptr, g_cfgLangCombo = nullptr, g_cfgLangHint = nullptr;
HWND g_setSvcTitle = nullptr, g_chkUseWinSvc = nullptr, g_cfgSvcStatus = nullptr;
HWND g_cfgSvcBtn = nullptr, g_cfgSvcUninstBtn = nullptr;
// Tab 1: Input & Clipboard
HWND g_setClipTitle = nullptr, g_clipSync = nullptr, g_clipMaxLbl = nullptr, g_clipMaxEdit = nullptr;
HWND g_clipTypesLbl = nullptr, g_chkClipText = nullptr, g_chkClipImg = nullptr, g_chkClipFile = nullptr, g_chkClipLazy = nullptr;
HWND g_chkDragDrop = nullptr;
HWND g_setEdgeTitle = nullptr, g_dcLbl = nullptr, g_dcEdit = nullptr, g_delayLbl = nullptr, g_delayEdit = nullptr;
HWND g_chkReqMod = nullptr, g_chkDoubleTap = nullptr;
HWND g_setErgoTitle = nullptr, g_chkHotkeys = nullptr, g_chkWake = nullptr, g_chkCue = nullptr;
// Tab 2: Security & Advanced
HWND g_setSecTitle = nullptr, g_setSecLockHint = nullptr;
HWND g_chkEncrypt = nullptr, g_chkReqPair = nullptr, g_pinLbl = nullptr, g_pinEdit = nullptr;
HWND g_fpCaption = nullptr, g_fpValue = nullptr;
HWND g_setAdvTitle = nullptr, g_chkDiscovery = nullptr;
HWND g_netIfaceLbl = nullptr, g_netIfaceCombo = nullptr;
HWND g_backendLbl = nullptr, g_backend = nullptr;
HWND g_cfgPathCaption = nullptr, g_cfgPathValue = nullptr;

// Page 3: Logs controls
HWND g_logLevelLbl = nullptr, g_logLevel = nullptr;
HWND g_exportLogBtn = nullptr, g_copyLogBtn = nullptr, g_clearLogBtn = nullptr, g_log = nullptr;

// Page 4: Help controls
HWND g_helpVerLbl = nullptr, g_helpSubLbl = nullptr, g_helpShortTitle = nullptr, g_helpShortLbl = nullptr;
HWND g_helpEdit = nullptr;

// Live visual state
COLORREF g_statusDotColor = kColMutedDot;
std::string g_sidebarStatusTitle;
std::string g_sidebarStatusSub;
COLORREF g_cliConnColor = kColTextSecondary;
COLORREF g_ovSvcColor = kColTextSecondary;
COLORREF g_bindSummaryColor = kColTextSecondary;
bool g_startFailed = false;
std::atomic<bool> g_svcOpBusy{false};

// Core app state
osyn::AppConfig g_cfg;
osyn::Engine* g_engine = nullptr;
osyn::LanDiscovery g_uiDiscovery;
std::vector<osyn::DiscoveredServer> g_cachedDiscovered;
std::set<std::string> g_connectedNames;
std::string g_activeScreen;
std::string g_configPathUtf8;
std::string g_primaryLanIp;
std::string g_allLanIps;
std::vector<osyn::NetworkInterface> g_cachedNics;
std::string g_lastNicsSig;
std::string g_selectedLocalNicId;
int g_nicPollCounter = 0;
int g_localScreenW = 1920, g_localScreenH = 1080;
int g_selectedIndex = -1;
osyn::ServiceState g_lastSvcState = osyn::ServiceState::NotInstalled;
osyn::ServiceRuntimeStatus g_svcStatus;
uint64_t g_svcLogOffset = 0;
bool g_svcLogInitialized = false;
DWORD g_lastSvcCheckTick = 0;

// ---- Page Card Painting Metadata ----
struct CardRectSpec {
  RECT rc{};
  COLORREF fill = kColCardBg;
  COLORREF border = kColCardBorder;
  bool visible = true;
};
struct LineSpec {
  int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  COLORREF color = kColDivider;
  bool visible = true;
};
struct PageVisualSpec {
  std::vector<CardRectSpec> cards;
  std::vector<LineSpec> lines;
  bool hasStatusDot = false;
  RECT statusDotRect{};
};

PageVisualSpec g_visOverview, g_visScreens, g_visSetGen, g_visSetInp, g_visSetSec, g_visLogs, g_visHelp;

// ---- Segmented Control Data ----
struct SegmentData {
  std::vector<std::wstring> labels;
  int selected = 0;
  int hovered = -1;
  bool enabled = true;
  bool tracking = false;
};

// ---- Accent CTA Button State ----
struct AccentBtnState {
  bool hovered = false;
  bool pressed = false;
  bool tracking = false;
  bool dangerStyle = false;
  bool enabled = true;
};
AccentBtnState g_ctaState;

// ---- Sidebar Interaction State ----
struct SidebarState {
  int hoveredIdx = -1;
  bool tracking = false;
  RECT itemRects[osyn::ui::kNavPageCount]{};
  RECT statusCardRect{};
  int dividerY = 0;
};
SidebarState g_sideState;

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
    HMODULE mod = nullptr;
    char modUtf8[MAX_PATH] = "?";
    uintptr_t rva = 0;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
      wchar_t modPath[MAX_PATH] = {};
      DWORD mn = GetModuleFileNameW(mod, modPath, MAX_PATH);
      if (mn > 0 && mn < MAX_PATH) {
        const wchar_t* leaf = modPath;
        for (DWORD i = 0; i < mn; ++i) {
          if (modPath[i] == L'\\' || modPath[i] == L'/') leaf = modPath + i + 1;
        }
        WideCharToMultiByte(CP_UTF8, 0, leaf, -1, modUtf8, sizeof(modUtf8), nullptr, nullptr);
      }
      rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    }
    char extra[96] = "";
    if (ep && ep->ExceptionRecord && code == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
      std::snprintf(extra, sizeof(extra), " av(op=%lu,target=%p)",
                    static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[0]),
                    reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
    }
    char buf[512];
    int len = std::snprintf(buf, sizeof(buf),
                            "%04u-%02u-%02u %02u:%02u:%02u OpenSynergy.exe crash: code=0x%08lX addr=%p mod=%s+0x%lX%s\r\n",
                            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                            static_cast<unsigned long>(code), addr, modUtf8,
                            static_cast<unsigned long>(rva), extra);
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
const UINT kMsgDeferredSvc = WM_USER + 103;

struct SvcOpResult {
  bool ok = false;
  std::string message;
};

enum {
  kIdStart = 100, kIdReturnHost, kIdSvc, kIdSvcUninst, kIdSave, kIdExportLog, kIdExit, kIdShowMain,
  kIdNavOverview, kIdNavScreens, kIdNavSettings, kIdNavLogs, kIdNavHelp,
  kIdRoleHost, kIdRoleClient, kIdRoleSegment, kIdSettingsTabSeg,
  kIdMenuClipSync, kIdCopyIp, kIdRefreshIp, kIdMenuScanLan,
  kIdLangAuto, kIdLangZh, kIdLangEn, kIdOvLang, kIdCfgLang,
  kIdHelp, kIdAbout,
  kIdApproveAllow, kIdApproveReject, kIdClipAct,
  kIdName, kIdPort, kIdIpCombo, kIdServerHost, kIdNetIfaceCombo, kIdBackend,
  kIdDiscCombo, kIdDiscScan, kIdDiscUse,
  kIdOvGoScreens, kIdOvGoSec, kIdOvClipCheck, kIdOvClipMore, kIdOvSvcBtn,
  kIdSwitchHostQuick,
  kIdPlaceLeft, kIdPlaceRight, kIdPlaceTop, kIdPlaceBottom,
  kIdNewName, kIdNewIp, kIdAdd, kIdRemove, kIdMachList,
  kIdOptSwap, kIdOptInvV, kIdOptInvH, kIdOptScale,
  kIdEncrypt, kIdReqPair, kIdPin, kIdDiscovery,
  kIdClipSync, kIdClipMax, kIdClipText, kIdClipImg, kIdClipFile, kIdClipLazy,
  kIdDeadCorner, kIdDelay, kIdReqMod, kIdDoubleTap, kIdHotkeys, kIdDragDrop,
  kIdWake, kIdCue, kIdAutoStart, kIdLaunchLogin, kIdCloseTray,
  kIdUseWinSvc, kIdCfgSvc, kIdCfgSvcUninst,
  kIdLogLevel, kIdCopyLog, kIdClearLog, kIdLog
};

// Forward declarations
void selectPage(NavPage page);
void selectSettingsTab(SettingsTab tab);
void saveConfigWithLog();
void startForegroundEngine();
void startStop();
void toggleLockScreenService(HWND hwnd);
void uninstallLockScreenService(HWND hwnd);
void refreshAllViews();
void syncMenuStates();
void updateControlsFromModel();
void updateScreensAndDevicesState();
void relayoutMain(HWND hwnd);
HMENU buildMainMenu();
void rebuildMainMenu(HWND hwnd);
void rebuildLangCombos();
void syncLangComboSelection();
void applyLocalizedTexts();
void setLanguagePreference(const std::string& pref);

// ---- Helpers ----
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

HWND mkButton(HWND parent, int id, const char* title, const char* tip = nullptr) {
  HWND h = CreateWindowExW(0, L"BUTTON", utf8ToWide(title).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                           0, 0, 80, 26, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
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
HWND mkEdit(HWND parent, int id, const char* text, DWORD extraStyle = 0) {
  HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                           0, 0, 100, 24, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, g_uiFont);
  return h;
}
HWND mkLabel(HWND parent, const char* text, HFONT font = nullptr, DWORD extraStyle = 0) {
  HWND h = CreateWindowExW(0, L"STATIC", utf8ToWide(text).c_str(),
                           WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS | extraStyle,
                           0, 0, 100, 18, parent, nullptr, nullptr, nullptr);
  applyFont(h, font ? font : g_uiFont);
  return h;
}
HWND mkCombo(HWND parent, int id, HFONT font = nullptr) {
  HWND h = CreateWindowExW(0, L"COMBOBOX", L"",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                           0, 0, 140, 140, parent, reinterpret_cast<HMENU>(INT_PTR(id)), nullptr, nullptr);
  applyFont(h, font ? font : g_uiFont);
  return h;
}
void showCtrls(HWND const* ctrls, size_t count, bool visible) {
  int cmd = visible ? SW_SHOW : SW_HIDE;
  for (size_t i = 0; i < count; ++i) if (ctrls[i]) ShowWindow(ctrls[i], cmd);
}

void markConfigDirty(bool dirty) {
  bool changed = (g_configDirty != dirty);
  g_configDirty = dirty;
  if (g_dirtyLbl) {
    setTextUtf8(g_dirtyLbl, dirty ? tr("● 未保存", "● Unsaved") : "");
    ShowWindow(g_dirtyLbl, dirty ? SW_SHOW : SW_HIDE);
    InvalidateRect(g_dirtyLbl, nullptr, TRUE);
  }
  if (changed) {
    HWND mainHwnd = g_main.load(std::memory_order_acquire);
    if (mainHwnd) relayoutMain(mainHwnd);
  }
}

void appendLog(const std::string& line) {
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (!mainHwnd) return;
  std::wstring* copy = new std::wstring(utf8ToWide(line) + L"\r\n");
  if (!PostMessageW(mainHwnd, kMsgLog, reinterpret_cast<WPARAM>(copy), 0)) delete copy;
}

void setLiveStatus(COLORREF dotCol, const std::string& primaryText,
                   const std::string& shortTitle, const std::string& shortSub) {
  g_statusDotColor = dotCol;
  g_sidebarStatusTitle = shortTitle;
  g_sidebarStatusSub = shortSub;
  setTextUtf8(g_ovStatusLbl, primaryText);
  if (g_ovStatusLbl) InvalidateRect(g_ovStatusLbl, nullptr, TRUE);
  if (g_pageOverview && IsWindowVisible(g_pageOverview) && g_visOverview.hasStatusDot) {
    InvalidateRect(g_pageOverview, &g_visOverview.statusDotRect, FALSE);
  }
  if (g_sidebar) InvalidateRect(g_sidebar, &g_sideState.statusCardRect, FALSE);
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

bool isSharingActive() {
  return g_engine != nullptr || g_lastSvcState == osyn::ServiceState::Running;
}

// ---- Custom Modern Segmented Control ----
void segSetLabels(HWND h, const std::vector<std::wstring>& labels) {
  auto* d = reinterpret_cast<SegmentData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!d) return;
  d->labels = labels;
  InvalidateRect(h, nullptr, FALSE);
}
void segSetSelected(HWND h, int idx) {
  auto* d = reinterpret_cast<SegmentData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!d || d->labels.empty()) return;
  d->selected = std::clamp(idx, 0, int(d->labels.size()) - 1);
  InvalidateRect(h, nullptr, FALSE);
}
int segGetSelected(HWND h) {
  auto* d = reinterpret_cast<SegmentData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  return d ? d->selected : 0;
}
void segSetEnabled(HWND h, bool en) {
  auto* d = reinterpret_cast<SegmentData*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!d) return;
  if (d->enabled != en) {
    d->enabled = en;
    InvalidateRect(h, nullptr, FALSE);
  }
}

LRESULT CALLBACK segmentProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* d = reinterpret_cast<SegmentData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_CREATE: {
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new SegmentData()));
      return 0;
    }
    case WM_DESTROY: {
      delete d;
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      int w = std::max(1, int(rc.right - rc.left)), h = std::max(1, int(rc.bottom - rc.top));
      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, w, h);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      // Blend corners cleanly with parent card/surface bg
      HWND par = GetParent(hwnd);
      HBRUSH bgBr = (par == g_pageSettings) ? g_surfaceBrush : g_cardBrush;
      FillRect(dc, &rc, bgBr ? bgBr : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

      // Outer rounded pill track
      HBRUSH trackBr = CreateSolidBrush(RGB(234, 238, 244));
      HPEN trackPen = CreatePen(PS_SOLID, 1, RGB(214, 221, 230));
      HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, trackBr));
      HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, trackPen));
      RoundRect(dc, 0, 0, w, h, S(8), S(8));
      SelectObject(dc, op); DeleteObject(trackPen);
      SelectObject(dc, ob); DeleteObject(trackBr);

      if (d && !d->labels.empty()) {
        int n = int(d->labels.size());
        int inset = S(3);
        int innerW = std::max(1, w - inset * 2);
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < n; ++i) {
          int x1 = inset + (innerW * i) / n;
          int x2 = inset + (innerW * (i + 1)) / n;
          RECT sr = {x1, inset, x2, h - inset};
          bool sel = (i == d->selected);
          bool hov = (d->enabled && !sel && i == d->hovered);
          if (sel) {
            HBRUSH sb = CreateSolidBrush(d->enabled ? kColCardBg : RGB(244, 246, 249));
            HPEN sp = CreatePen(PS_SOLID, 1, d->enabled ? RGB(204, 212, 224) : RGB(216, 221, 228));
            HBRUSH o1 = reinterpret_cast<HBRUSH>(SelectObject(dc, sb));
            HPEN o2 = reinterpret_cast<HPEN>(SelectObject(dc, sp));
            RoundRect(dc, sr.left, sr.top, sr.right, sr.bottom, S(6), S(6));
            SelectObject(dc, o2); DeleteObject(sp);
            SelectObject(dc, o1); DeleteObject(sb);
          } else if (hov) {
            HBRUSH hb = CreateSolidBrush(RGB(224, 230, 238));
            HPEN hp = static_cast<HPEN>(GetStockObject(NULL_PEN));
            HBRUSH o1 = reinterpret_cast<HBRUSH>(SelectObject(dc, hb));
            HPEN o2 = reinterpret_cast<HPEN>(SelectObject(dc, hp));
            RoundRect(dc, sr.left, sr.top, sr.right, sr.bottom, S(6), S(6));
            SelectObject(dc, o2); SelectObject(dc, o1); DeleteObject(hb);
          }
          HFONT oldF = reinterpret_cast<HFONT>(SelectObject(dc, sel ? g_boldFont : g_uiFont));
          SetTextColor(dc, !d->enabled ? RGB(140, 148, 160) : (sel ? kColAccent : kColTextPrimary));
          DrawTextW(dc, d->labels[size_t(i)].c_str(), int(d->labels[size_t(i)].size()), &sr,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
          if (oldF) SelectObject(dc, oldF);
        }
      }

      BitBlt(screenDc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp); DeleteObject(bmp); DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (d && d->enabled && !d->labels.empty()) {
        if (!d->tracking) {
          TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
          TrackMouseEvent(&tme);
          d->tracking = true;
        }
        RECT rc{}; GetClientRect(hwnd, &rc);
        int w = std::max(1, int(rc.right - rc.left));
        int idx = std::clamp((GET_X_LPARAM(lParam) * int(d->labels.size())) / w, 0, int(d->labels.size()) - 1);
        if (idx != d->hovered) { d->hovered = idx; InvalidateRect(hwnd, nullptr, FALSE); }
      }
      return 0;
    }
    case WM_MOUSELEAVE: {
      if (d) { d->tracking = false; if (d->hovered != -1) { d->hovered = -1; InvalidateRect(hwnd, nullptr, FALSE); } }
      return 0;
    }
    case WM_LBUTTONDOWN: {
      if (d && d->enabled && !d->labels.empty()) {
        RECT rc{}; GetClientRect(hwnd, &rc);
        int w = std::max(1, int(rc.right - rc.left));
        int idx = std::clamp((GET_X_LPARAM(lParam) * int(d->labels.size())) / w, 0, int(d->labels.size()) - 1);
        if (idx != d->selected) {
          d->selected = idx;
          InvalidateRect(hwnd, nullptr, FALSE);
          int id = GetDlgCtrlID(hwnd);
          SendMessageW(g_main.load(std::memory_order_acquire), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(hwnd));
        }
      }
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---- Custom Modern Primary CTA Button ----
LRESULT CALLBACK accentBtnProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      int w = std::max(1, int(rc.right - rc.left)), h = std::max(1, int(rc.bottom - rc.top));
      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, w, h);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      FillRect(dc, &rc, g_cardBrush ? g_cardBrush : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

      COLORREF fill = kColAccent;
      if (!g_ctaState.enabled) fill = RGB(178, 186, 198);
      else if (g_ctaState.dangerStyle) fill = g_ctaState.pressed ? kColDangerPress : (g_ctaState.hovered ? kColDangerHover : kColDanger);
      else fill = g_ctaState.pressed ? kColAccentPress : (g_ctaState.hovered ? kColAccentHover : kColAccent);

      HBRUSH br = CreateSolidBrush(fill);
      HPEN pen = CreatePen(PS_SOLID, 1, fill);
      HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
      HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, pen));
      RoundRect(dc, 0, 0, w, h, S(8), S(8));
      SelectObject(dc, op); DeleteObject(pen);
      SelectObject(dc, ob); DeleteObject(br);

      wchar_t buf[128] = {};
      int len = GetWindowTextW(hwnd, buf, 128);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(255, 255, 255));
      HFONT of = reinterpret_cast<HFONT>(SelectObject(dc, g_boldFont));
      DrawTextW(dc, buf, len, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      if (of) SelectObject(dc, of);

      BitBlt(screenDc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp); DeleteObject(bmp); DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (g_ctaState.enabled) {
        if (!g_ctaState.tracking) {
          TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
          TrackMouseEvent(&tme);
          g_ctaState.tracking = true;
        }
        if (!g_ctaState.hovered) { g_ctaState.hovered = true; InvalidateRect(hwnd, nullptr, FALSE); }
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      g_ctaState.tracking = false;
      g_ctaState.hovered = false;
      g_ctaState.pressed = false;
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_LBUTTONDOWN:
      if (g_ctaState.enabled) {
        g_ctaState.pressed = true;
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONUP: {
      bool wasPressed = g_ctaState.pressed;
      g_ctaState.pressed = false;
      if (GetCapture() == hwnd) ReleaseCapture();
      InvalidateRect(hwnd, nullptr, FALSE);
      if (wasPressed && g_ctaState.enabled) {
        RECT rc{}; GetClientRect(hwnd, &rc);
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PtInRect(&rc, pt)) {
          SendMessageW(g_main.load(std::memory_order_acquire), WM_COMMAND, MAKEWPARAM(kIdStart, BN_CLICKED), reinterpret_cast<LPARAM>(hwnd));
        }
      }
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---- Custom Left Navigation Sidebar ----
void drawNavIcon(HDC dc, int pageIdx, int cx, int cy, COLORREF col) {
  HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), col);
  HPEN oldP = reinterpret_cast<HPEN>(SelectObject(dc, pen));
  HBRUSH oldB = reinterpret_cast<HBRUSH>(SelectObject(dc, GetStockObject(HOLLOW_BRUSH)));
  int r = S(6);
  switch (pageIdx) {
    case 0: {  // Overview (house)
      POINT roof[3] = {{cx - r, cy - S(1)}, {cx, cy - r}, {cx + r, cy - S(1)}};
      Polyline(dc, roof, 3);
      Rectangle(dc, cx - r + S(2), cy - S(1), cx + r - S(1), cy + r);
      break;
    }
    case 1: {  // Screens & Devices (dual displays)
      Rectangle(dc, cx - r, cy - S(4), cx + S(1), cy + S(3));
      Rectangle(dc, cx, cy - S(2), cx + r + S(1), cy + S(5));
      break;
    }
    case 2: {  // Settings (sliders/gear)
      Ellipse(dc, cx - r + S(1), cy - r + S(1), cx + r, cy + r);
      Ellipse(dc, cx - S(2), cy - S(2), cx + S(3), cy + S(3));
      break;
    }
    case 3: {  // Logs (terminal box + prompt)
      Rectangle(dc, cx - r, cy - S(5), cx + r + S(1), cy + S(5));
      MoveToEx(dc, cx - S(3), cy - S(2), nullptr); LineTo(dc, cx - S(1), cy); LineTo(dc, cx - S(3), cy + S(2));
      MoveToEx(dc, cx + S(1), cy + S(2), nullptr); LineTo(dc, cx + S(4), cy + S(2));
      break;
    }
    case 4: {  // Help (circle + ?)
      Ellipse(dc, cx - r, cy - r, cx + r + S(1), cy + r + S(1));
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, col);
      RECT qr = {cx - r, cy - r, cx + r + S(1), cy + r + S(1)};
      HFONT of = reinterpret_cast<HFONT>(SelectObject(dc, g_smallFont));
      DrawTextW(dc, L"?", 1, &qr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      if (of) SelectObject(dc, of);
      break;
    }
    default: break;
  }
  SelectObject(dc, oldB);
  SelectObject(dc, oldP);
  DeleteObject(pen);
}

LRESULT CALLBACK sidebarProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      int w = std::max(1, int(rc.right - rc.left)), h = std::max(1, int(rc.bottom - rc.top));
      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, w, h);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      HBRUSH bg = CreateSolidBrush(kColSidebarBg);
      FillRect(dc, &rc, bg); DeleteObject(bg);

      // Right 1px divider
      RECT divRc = {w - 1, 0, w, h};
      HBRUSH divBr = CreateSolidBrush(kColCardBorder);
      FillRect(dc, &divRc, divBr); DeleteObject(divBr);

      SetBkMode(dc, TRANSPARENT);

      // Brand header
      if (g_appIcon) {
        DrawIconEx(dc, S(16), S(16), g_appIcon, S(30), S(30), 0, nullptr, DI_NORMAL);
      }
      HFONT oldF = reinterpret_cast<HFONT>(SelectObject(dc, g_headingFont));
      SetTextColor(dc, kColTextPrimary);
      RECT titleR = {S(54), S(14), w - S(10), S(34)};
      DrawTextW(dc, L"OpenSynergy", -1, &titleR, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

      SelectObject(dc, g_smallFont);
      SetTextColor(dc, kColTextSecondary);
      std::wstring brandSub = L"v0.0.6 · " + wTr(g_cfg.role == osyn::Role::Client ? "被控机" : "主机",
                                                  g_cfg.role == osyn::Role::Client ? "Client" : "Host");
      RECT subR = {S(54), S(33), w - S(10), S(48)};
      DrawTextW(dc, brandSub.c_str(), int(brandSub.size()), &subR, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

      // Layout nav items & footer dynamically
      int statusH = S(62);
      int statusY = h - S(14) - statusH;
      g_sideState.statusCardRect = {S(12), statusY, w - S(12), statusY + statusH};

      int itemH = S(34), itemGap = S(4);
      int ny = S(64);
      for (int i = 0; i < 4; ++i) {
        g_sideState.itemRects[i] = {S(10), ny, w - S(10), ny + itemH};
        ny += itemH + itemGap;
      }
      int helpY = statusY - S(12) - itemH;
      g_sideState.itemRects[4] = {S(10), helpY, w - S(10), helpY + itemH};
      g_sideState.dividerY = helpY - S(9);

      // Divider above Help
      RECT navDiv = {S(14), g_sideState.dividerY, w - S(14), g_sideState.dividerY + 1};
      HBRUSH ndBr = CreateSolidBrush(kColCardBorder);
      FillRect(dc, &navDiv, ndBr); DeleteObject(ndBr);

      // Draw each nav item
      for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
        const RECT& ir = g_sideState.itemRects[i];
        bool sel = (int(g_activePage) == i);
        bool hov = (!sel && g_sideState.hoveredIdx == i);
        if (sel || hov) {
          HBRUSH pb = CreateSolidBrush(sel ? kColAccentSoft : kColHoverSoft);
          HPEN pp = static_cast<HPEN>(GetStockObject(NULL_PEN));
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, pb));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, pp));
          RoundRect(dc, ir.left, ir.top, ir.right, ir.bottom, S(8), S(8));
          SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pb);
          if (sel) {
            HBRUSH ab = CreateSolidBrush(kColAccent);
            RECT bar = {ir.left + S(1), ir.top + S(7), ir.left + S(4), ir.bottom - S(7)};
            FillRect(dc, &bar, ab); DeleteObject(ab);
          }
        }
        COLORREF fg = sel ? kColAccent : kColTextPrimary;
        drawNavIcon(dc, i, ir.left + S(18), (ir.top + ir.bottom) / 2, fg);

        // Optional badge for Screens (client count)
        int rightEdge = ir.right - S(8);
        if (i == int(NavPage::Screens)) {
          size_t count = (isSharingActive() && g_cfg.role == osyn::Role::Server && !g_connectedNames.empty())
                             ? g_connectedNames.size()
                             : (g_cfg.screens.size() > 1 ? g_cfg.screens.size() - 1 : 0);
          if (count > 0) {
            std::wstring btxt = std::to_wstring(count);
            SelectObject(dc, g_smallFont);
            SIZE bsz{}; GetTextExtentPoint32W(dc, btxt.c_str(), int(btxt.size()), &bsz);
            int bw = std::max(S(18), int(bsz.cx) + S(10)), bh = S(17);
            RECT br = {rightEdge - bw, (ir.top + ir.bottom - bh) / 2, rightEdge, (ir.top + ir.bottom + bh) / 2};
            HBRUSH bb = CreateSolidBrush(sel ? RGB(196, 220, 250) : RGB(222, 228, 236));
            HPEN bp = static_cast<HPEN>(GetStockObject(NULL_PEN));
            HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, bb));
            HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, bp));
            RoundRect(dc, br.left, br.top, br.right, br.bottom, S(8), S(8));
            SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(bb);
            SetTextColor(dc, sel ? kColAccent : kColTextSecondary);
            DrawTextW(dc, btxt.c_str(), int(btxt.size()), &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            rightEdge = br.left - S(6);
          }
        }

        SelectObject(dc, sel ? g_boldFont : g_uiFont);
        SetTextColor(dc, fg);
        std::wstring lbl = utf8ToWide(osyn::ui::navPageLabel(NavPage(i)));
        RECT tr = {ir.left + S(34), ir.top, rightEdge, ir.bottom};
        DrawTextW(dc, lbl.c_str(), int(lbl.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      }

      // Bottom Live Status Card
      {
        const RECT& sc = g_sideState.statusCardRect;
        HBRUSH cb = CreateSolidBrush(kColCardBg);
        HPEN cp = CreatePen(PS_SOLID, 1, kColCardBorder);
        HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, cb));
        HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, cp));
        RoundRect(dc, sc.left, sc.top, sc.right, sc.bottom, S(8), S(8));
        SelectObject(dc, op); DeleteObject(cp);
        SelectObject(dc, ob); DeleteObject(cb);

        // Status dot
        int dr = S(4);
        int dx = sc.left + S(14), dy = sc.top + S(19);
        HBRUSH db = CreateSolidBrush(g_statusDotColor);
        HPEN dp = CreatePen(PS_SOLID, 1, g_statusDotColor);
        HBRUSH o1 = reinterpret_cast<HBRUSH>(SelectObject(dc, db));
        HPEN o2 = reinterpret_cast<HPEN>(SelectObject(dc, dp));
        Ellipse(dc, dx - dr, dy - dr, dx + dr, dy + dr);
        SelectObject(dc, o2); DeleteObject(dp);
        SelectObject(dc, o1); DeleteObject(db);

        SelectObject(dc, g_boldFont);
        SetTextColor(dc, kColTextPrimary);
        std::wstring stT = utf8ToWide(g_sidebarStatusTitle);
        RECT tr1 = {sc.left + S(25), sc.top + S(10), sc.right - S(8), sc.top + S(28)};
        DrawTextW(dc, stT.c_str(), int(stT.size()), &tr1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        SelectObject(dc, g_smallFont);
        SetTextColor(dc, kColTextSecondary);
        std::wstring stS = utf8ToWide(g_sidebarStatusSub);
        RECT tr2 = {sc.left + S(10), sc.top + S(33), sc.right - S(8), sc.bottom - S(8)};
        DrawTextW(dc, stS.c_str(), int(stS.size()), &tr2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
      }

      if (oldF) SelectObject(dc, oldF);
      BitBlt(screenDc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
      SelectObject(dc, oldBmp); DeleteObject(bmp); DeleteDC(dc);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (!g_sideState.tracking) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        g_sideState.tracking = true;
      }
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      int hit = -1;
      for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
        if (PtInRect(&g_sideState.itemRects[i], pt)) { hit = i; break; }
      }
      if (hit != g_sideState.hoveredIdx) {
        g_sideState.hoveredIdx = hit;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      g_sideState.tracking = false;
      if (g_sideState.hoveredIdx != -1) {
        g_sideState.hoveredIdx = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDOWN: {
      POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
        if (PtInRect(&g_sideState.itemRects[i], pt)) {
          selectPage(NavPage(i));
          break;
        }
      }
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---- Page Container Proc (paints clean white cards on #F6F8FB surface & forwards commands) ----
LRESULT CALLBACK pageContainerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* spec = reinterpret_cast<PageVisualSpec*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      FillRect(dc, &rc, g_surfaceBrush);
      if (spec) {
        for (const auto& c : spec->cards) {
          if (!c.visible) continue;
          HBRUSH cb = CreateSolidBrush(c.fill);
          HPEN cp = CreatePen(PS_SOLID, 1, c.border);
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, cb));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, cp));
          RoundRect(dc, c.rc.left, c.rc.top, c.rc.right, c.rc.bottom, S(10), S(10));
          SelectObject(dc, op); DeleteObject(cp);
          SelectObject(dc, ob); DeleteObject(cb);
        }
        for (const auto& ln : spec->lines) {
          if (!ln.visible) continue;
          HPEN lp = CreatePen(PS_SOLID, 1, ln.color);
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, lp));
          MoveToEx(dc, ln.x1, ln.y1, nullptr);
          LineTo(dc, ln.x2, ln.y2);
          SelectObject(dc, op); DeleteObject(lp);
        }
        if (spec->hasStatusDot) {
          HBRUSH db = CreateSolidBrush(g_statusDotColor);
          HPEN dp = CreatePen(PS_SOLID, 1, g_statusDotColor);
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, db));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, dp));
          Ellipse(dc, spec->statusDotRect.left, spec->statusDotRect.top,
                  spec->statusDotRect.right, spec->statusDotRect.bottom);
          SelectObject(dc, op); DeleteObject(dp);
          SelectObject(dc, ob); DeleteObject(db);
        }
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE);
      if (ctrl == g_clientNoticeLbl) {
        SetBkColor(hdc, kColBannerBlueBg);
        SetTextColor(hdc, kColTextPrimary);
        return reinterpret_cast<LRESULT>(g_bannerBlueBrush);
      }
      SetBkColor(hdc, kColCardBg);
      if (ctrl == g_cliConn) SetTextColor(hdc, g_cliConnColor);
      else if (ctrl == g_ovSvcStatus) SetTextColor(hdc, g_ovSvcColor);
      else if (ctrl == g_ovBindSummary) SetTextColor(hdc, g_bindSummaryColor);
      else if (ctrl == g_helpShortTitle) SetTextColor(hdc, kColAccent);
      else if (ctrl == g_roleDesc || ctrl == g_ovHostSec || ctrl == g_ovClientSec ||
               ctrl == g_ovClipSummary || ctrl == g_layoutHint || ctrl == g_machOptTitle ||
               ctrl == g_cfgLangHint || ctrl == g_cfgSvcStatus || ctrl == g_setSecLockHint ||
               ctrl == g_cfgPathValue || ctrl == g_helpSubLbl || ctrl == g_quickLbl ||
               ctrl == g_ovRoleCaption || ctrl == g_nameLbl || ctrl == g_portLbl || ctrl == g_ipLbl ||
               ctrl == g_serverLbl || ctrl == g_discLbl || ctrl == g_ovSvcCaption ||
               ctrl == g_clipMaxLbl || ctrl == g_clipTypesLbl || ctrl == g_dcLbl || ctrl == g_delayLbl ||
               ctrl == g_pinLbl || ctrl == g_fpCaption || ctrl == g_netIfaceLbl ||
               ctrl == g_backendLbl || ctrl == g_cfgPathCaption ||
               ctrl == g_logLevelLbl) {
        SetTextColor(hdc, kColTextSecondary);
      } else {
        SetTextColor(hdc, kColTextPrimary);
      }
      return reinterpret_cast<LRESULT>(g_cardBrush);
    }
    case WM_COMMAND:
    case WM_NOTIFY:
      return SendMessageW(g_main.load(std::memory_order_acquire), msg, wParam, lParam);
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---- Contextual Banner Container Proc ----
LRESULT CALLBACK bannerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  bool isBlue = (hwnd == g_approveBanner);
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      FillRect(dc, &rc, g_surfaceBrush);
      HBRUSH cb = CreateSolidBrush(isBlue ? kColBannerBlueBg : kColBannerGrnBg);
      HPEN cp = CreatePen(PS_SOLID, 1, isBlue ? kColBannerBlueBd : kColBannerGrnBd);
      HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, cb));
      HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, cp));
      RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, S(8), S(8));
      SelectObject(dc, op); DeleteObject(cp);
      SelectObject(dc, ob); DeleteObject(cb);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, isBlue ? kColBannerBlueBg : kColBannerGrnBg);
      SetTextColor(hdc, isBlue ? RGB(18, 72, 148) : RGB(18, 102, 52));
      return reinterpret_cast<LRESULT>(isBlue ? g_bannerBlueBrush : g_bannerGrnBrush);
    }
    case WM_COMMAND:
      return SendMessageW(g_main.load(std::memory_order_acquire), msg, wParam, lParam);
    default: break;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
//  Interactive Precision Blueprint Screen Layout Canvas
// ============================================================================
osyn::ui::LayoutDragSession g_dragSession;

int legendHeightPx() { return S(26); }

osyn::ui::CanvasTransform currentWinTransform(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  return osyn::ui::computeCanvasTransform(
      g_cfg.screens, double(rc.right - rc.left),
      std::max(20.0, double(rc.bottom - rc.top - legendHeightPx())), double(S(16)));
}

LRESULT CALLBACK layoutCanvasProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC screenDc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      int cw = std::max(1, int(rc.right - rc.left));
      int ch = std::max(1, int(rc.bottom - rc.top));
      int legH = legendHeightPx();
      int canvasH = std::max(1, ch - legH);
      int pad = S(16);

      HDC dc = CreateCompatibleDC(screenDc);
      HBITMAP bmp = CreateCompatibleBitmap(screenDc, cw, ch);
      HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(dc, bmp));

      HBRUSH bg = CreateSolidBrush(RGB(27, 32, 40));
      FillRect(dc, &rc, bg); DeleteObject(bg);

      // Architectural dot grid
      int gridStep = S(20);
      HBRUSH dotBr = CreateSolidBrush(RGB(48, 56, 68));
      for (int gx = gridStep; gx < cw; gx += gridStep) {
        for (int gy = gridStep; gy < canvasH; gy += gridStep) {
          RECT dr = {gx, gy, gx + 2, gy + 2};
          FillRect(dc, &dr, dotBr);
        }
      }
      DeleteObject(dotBr);

      auto tf = (g_dragSession.active() && g_dragSession.tf.scale > 0) ? g_dragSession.tf : currentWinTransform(hwnd);
      double scale = tf.scale;
      int ox = tf.ox, oy = tf.oy;

      HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
      SetBkMode(dc, TRANSPARENT);

      // Ghost drop prompt when only Host exists
      if (g_cfg.screens.size() == 1) {
        const auto& h = g_cfg.screens[0];
        int gx = pad + int((h.x + h.w + 40 - ox) * scale);
        int gy = pad + int((h.y - oy) * scale);
        int gw = std::max(S(96), int(h.w * scale));
        int gh = std::max(S(56), int(h.h * scale));
        HPEN gp = CreatePen(PS_DASH, 1, RGB(120, 134, 152));
        HBRUSH gb = CreateSolidBrush(RGB(34, 40, 50));
        HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, gp));
        HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, gb));
        RoundRect(dc, gx, gy, gx + gw, gy + gh, S(6), S(6));
        SelectObject(dc, ob); DeleteObject(gb);
        SelectObject(dc, op); DeleteObject(gp);
        SetTextColor(dc, RGB(180, 192, 208));
        if (g_smallFont) SelectObject(dc, g_smallFont);
        std::wstring tip = wTr("在下方添加被控机\n然后拖动至此排列边缘", "Add a client below\nand drag to arrange");
        RECT tr = {gx + S(6), gy + S(12), gx + gw - S(6), gy + gh - S(6)};
        DrawTextW(dc, tip.c_str(), int(tip.size()), &tr, DT_CENTER | DT_WORDBREAK);
      }

      bool runningHost = isSharingActive() && g_cfg.role == osyn::Role::Server;
      auto drawScreenCard = [&](size_t i) {
        auto& s = g_cfg.screens[i];
        bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
        bool isActive = runningHost && ((s.isHost && g_activeScreen.empty()) || (!s.isHost && g_activeScreen == s.name));
        bool isSelected = (int(i) == g_selectedIndex);
        bool isDragging = (int(i) == g_dragSession.draggingIndex);

        int x = pad + int((s.x - ox) * scale);
        int y = pad + int((s.y - oy) * scale);
        int w = std::max(S(30), int(s.w * scale));
        int h = std::max(S(30), int(s.h * scale));
        COLORREF fillCol = s.isHost ? RGB(38, 107, 194) : (online ? RGB(38, 140, 92) : RGB(72, 84, 102));
        COLORREF borderCol = isActive ? RGB(250, 191, 61) : ((isDragging || isSelected) ? RGB(144, 214, 255) : RGB(185, 198, 214));
        int penW = isActive ? 3 : ((isDragging || isSelected) ? 2 : 1);

        HBRUSH br = CreateSolidBrush(fillCol);
        HBRUSH oldBr = reinterpret_cast<HBRUSH>(SelectObject(dc, br));
        HPEN pen = CreatePen(PS_SOLID, penW, borderCol);
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
        RoundRect(dc, x, y, x + w, y + h, S(6), S(6));
        SelectObject(dc, oldPen); DeleteObject(pen);
        SelectObject(dc, oldBr); DeleteObject(br);

        // Multi-monitor sub-screen dividers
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
        RECT trRect = {x + S(8), y + S(6), x + w - S(8), y + S(24)};
        DrawTextW(dc, title.c_str(), int(title.size()), &trRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        if (g_smallFont) SelectObject(dc, g_smallFont);
        if (h >= S(40)) {
          std::string st = s.isHost ? tr("主机", "Host") : (online ? tr("● 在线", "● Online") : tr("○ 离线", "○ Offline"));
          char subBuf[96];
          std::snprintf(subBuf, sizeof(subBuf), "%s · %dx%d", st.c_str(), s.w, s.h);
          std::wstring sub = utf8ToWide(subBuf);
          SetTextColor(dc, RGB(232, 238, 246));
          RECT sr = {x + S(8), y + S(24), x + w - S(8), y + S(40)};
          DrawTextW(dc, sub.c_str(), int(sub.size()), &sr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (h >= S(58) && !s.isHost) {
          std::string opts = osyn::ui::formatClientOptionsSummary(s);
          std::string line3;
          if (opts != "-" && opts != tr("默认", "Default")) line3 = opts;
          if (!s.ip.empty()) {
            if (!line3.empty()) line3 += " · ";
            line3 += s.ip;
          }
          if (!line3.empty()) {
            std::wstring w3 = utf8ToWide(line3);
            RECT r3 = {x + S(8), y + S(41), x + w - S(8), y + S(56)};
            DrawTextW(dc, w3.c_str(), int(w3.size()), &r3, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
          }
        }
        if (isActive && w >= S(68) && h >= S(36)) {
          RECT pr = {x + w - S(66), y + h - S(22), x + w - S(6), y + h - S(5)};
          HBRUSH pb = CreateSolidBrush(RGB(250, 198, 70));
          HPEN pp = static_cast<HPEN>(GetStockObject(NULL_PEN));
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, pb));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, pp));
          RoundRect(dc, pr.left, pr.top, pr.right, pr.bottom, S(4), S(4));
          SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pb);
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
        HPEN edgePen = CreatePen(PS_SOLID, std::max(3, S(3)), RGB(71, 245, 128));
        HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, edgePen));
        for (auto& e : edges) {
          int x1 = pad + int((e.x1 - ox) * scale), y1 = pad + int((e.y1 - oy) * scale);
          int x2 = pad + int((e.x2 - ox) * scale), y2 = pad + int((e.y2 - oy) * scale);
          MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2);
          int mx = (x1 + x2) / 2, my = (y1 + y2) / 2;
          RECT br = {mx - S(9), my - S(7), mx + S(9), my + S(7)};
          HBRUSH pb = CreateSolidBrush(RGB(82, 248, 134));
          HPEN pp = static_cast<HPEN>(GetStockObject(NULL_PEN));
          HBRUSH ob = reinterpret_cast<HBRUSH>(SelectObject(dc, pb));
          HPEN op = reinterpret_cast<HPEN>(SelectObject(dc, pp));
          RoundRect(dc, br.left, br.top, br.right, br.bottom, S(4), S(4));
          SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pb);
          SetTextColor(dc, RGB(12, 46, 22));
          if (g_smallFont) SelectObject(dc, g_smallFont);
          const wchar_t* sym = (std::abs(x1 - x2) < 2) ? L"\u21C4" : L"\u21C5";
          DrawTextW(dc, sym, 1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(dc, oldPen); DeleteObject(edgePen);
      }

      // Legend Footer
      RECT legRc = {0, canvasH, cw, ch};
      HBRUSH legBg = CreateSolidBrush(RGB(19, 23, 30));
      FillRect(dc, &legRc, legBg); DeleteObject(legBg);
      if (g_smallFont) SelectObject(dc, g_smallFont);
      int lx = S(12), ly = canvasH + S(5);
      auto drawSwatch = [&](COLORREF col, const char* txt, bool isLine) {
        HBRUSH sb = CreateSolidBrush(col);
        RECT sr = isLine ? RECT{lx, ly + S(5), lx + S(14), ly + S(8)} : RECT{lx, ly + S(2), lx + S(10), ly + S(12)};
        FillRect(dc, &sr, sb); DeleteObject(sb);
        lx += isLine ? S(18) : S(14);
        std::wstring wt = utf8ToWide(txt);
        SetTextColor(dc, RGB(212, 220, 230));
        SIZE sz{};
        GetTextExtentPoint32W(dc, wt.c_str(), int(wt.size()), &sz);
        TextOutW(dc, lx, ly, wt.c_str(), int(wt.size()));
        lx += sz.cx + S(16);
      };
      drawSwatch(RGB(38, 107, 194), tr("★ 主机", "★ Host"), false);
      drawSwatch(RGB(38, 140, 92), tr("● 在线", "● Online"), false);
      drawSwatch(RGB(72, 84, 102), tr("○ 离线", "○ Offline"), false);
      drawSwatch(RGB(71, 245, 128), tr("可穿越边", "Shared Edge"), true);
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
      int hit = g_dragSession.begin(g_cfg.screens, tf, double(S(16)),
                                    double(GET_X_LPARAM(lParam)), double(GET_Y_LPARAM(lParam)),
                                    double(S(30)));
      if (hit >= 0) {
        g_selectedIndex = hit;
        SetCapture(hwnd);
      }
      updateScreensAndDevicesState();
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
      if (changed) {
        if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
        markConfigDirty(true);
      }
      if (wasActive) updateScreensAndDevicesState();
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
    if (g_cfg.role == osyn::Role::Server) tip += tr(" [主机运行中]", " [Host Running]");
    else tip += g_engine->connected() ? tr(" [已连接]", " [Connected]") : tr(" [连接中...]", " [Connecting...]");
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
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) g_trayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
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
  bool running = isSharingActive();
  std::wstring stHeader = wTr("状态：未启动", "Status: Stopped");
  if (!g_sidebarStatusTitle.empty()) {
    stHeader = utf8ToWide(g_sidebarStatusTitle + (g_sidebarStatusSub.empty() ? "" : (" · " + g_sidebarStatusSub)));
  }
  AppendMenuW(m, MF_STRING | MF_GRAYED, 0, stHeader.c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdShowMain, wTr("显示主窗口", "Show Main Window").c_str());
  AppendMenuW(m, MF_STRING, kIdStart, running ? wTr("停止共享", "Stop Sharing").c_str() : wTr("启动共享", "Start Sharing").c_str());
  if (g_engine && g_cfg.role == osyn::Role::Server) {
    AppendMenuW(m, MF_STRING, kIdReturnHost, wTr("切回主机", "Return to Host").c_str());
  }
  AppendMenuW(m, MF_STRING | (g_cfg.clipboardSync ? MF_CHECKED : 0), kIdMenuClipSync, wTr("同步剪贴板", "Clipboard Sync").c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdNavScreens, wTr("屏幕与设备", "Screens & Devices").c_str());
  AppendMenuW(m, MF_STRING, kIdNavSettings, wTr("偏好设置", "Settings").c_str());
  AppendMenuW(m, MF_STRING, kIdNavLogs, wTr("运行日志", "Logs").c_str());
  HMENU mLang = CreatePopupMenu();
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "auto" ? MF_CHECKED : 0), kIdLangAuto, wTr("跟随系统 (Auto)", "System Auto").c_str());
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "zh" ? MF_CHECKED : 0), kIdLangZh, L"\u7B80\u4F53\u4E2D\u6587");
  AppendMenuW(mLang, MF_STRING | (g_cfg.language == "en" ? MF_CHECKED : 0), kIdLangEn, L"English");
  AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(mLang), wTr("界面语言 / Language", "Language / 语言").c_str());
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING, kIdExit, wTr("退出 OpenSynergy", "Exit OpenSynergy").c_str());

  POINT pt{}; GetCursorPos(&pt);
  SetForegroundWindow(hwnd);
  TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
  PostMessageW(hwnd, WM_NULL, 0, 0);
  DestroyMenu(m);
}

// ---- Discovery, Network & Config Sync ----
void syncDiscoveryBrowserState() {
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  bool wantBrowser = (!g_engine && g_cfg.discoveryEnabled && g_cfg.role == osyn::Role::Client &&
                      g_activePage == NavPage::Overview && mainHwnd && IsWindowVisible(mainHwnd));
  if (wantBrowser) g_uiDiscovery.startClientBrowser(g_cfg.discoveryPort, g_cfg.networkInterface);
  else if (!g_engine) g_uiDiscovery.stop();
}

void refreshDiscoveredCombo() {
  if (!g_discCombo || !IsWindow(g_discCombo)) return;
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
    if (g_discUseBtn) EnableWindow(g_discUseBtn, (!list.empty() && !isSharingActive()) ? TRUE : FALSE);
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
      std::wstring wl = utf8ToWide(osyn::ui::formatDiscoveredServerLabel(s));
      SendMessageW(g_discCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wl.c_str()));
    }
    SendMessageW(g_discCombo, CB_SETCURSEL, (prev >= 0 && prev < int(list.size())) ? prev : 0, 0);
    if (g_discUseBtn) EnableWindow(g_discUseBtn, !isSharingActive() ? TRUE : FALSE);
  }
}

void rebuildNicCombos() {
  bool prevSync = g_syncingUI;
  g_syncingUI = true;
  int boundIdx = osyn::ui::findInterfaceIndexBySelector(g_cachedNics, g_cfg.networkInterface);

  if (g_ipCombo && IsWindow(g_ipCombo) && SendMessageW(g_ipCombo, CB_GETDROPPEDSTATE, 0, 0) == FALSE) {
    SendMessageW(g_ipCombo, CB_RESETCONTENT, 0, 0);
    if (g_cachedNics.empty()) {
      std::wstring none = wTr("未检测到可用网卡", "No active adapter detected");
      SendMessageW(g_ipCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(none.c_str()));
      SendMessageW(g_ipCombo, CB_SETCURSEL, 0, 0);
      g_primaryLanIp.clear();
    } else {
      for (size_t i = 0; i < g_cachedNics.size(); ++i) {
        bool isBound = (int(i) == boundIdx);
        std::wstring lbl = utf8ToWide(osyn::ui::formatNetworkInterfaceLabel(g_cachedNics[i], isBound));
        SendMessageW(g_ipCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str()));
      }
      int sel = -1;
      if (!g_selectedLocalNicId.empty()) {
        sel = osyn::ui::findInterfaceIndexBySelector(g_cachedNics, g_selectedLocalNicId);
      }
      if (sel < 0 && boundIdx >= 0) sel = boundIdx;
      if (sel < 0) sel = 0;
      SendMessageW(g_ipCombo, CB_SETCURSEL, sel, 0);
      g_selectedLocalNicId = g_cachedNics[size_t(sel)].id;
      g_primaryLanIp = g_cachedNics[size_t(sel)].ip;
    }
  }

  if (g_netIfaceCombo && IsWindow(g_netIfaceCombo) &&
      SendMessageW(g_netIfaceCombo, CB_GETDROPPEDSTATE, 0, 0) == FALSE) {
    SendMessageW(g_netIfaceCombo, CB_RESETCONTENT, 0, 0);
    std::wstring autoLbl = utf8ToWide(osyn::ui::formatAutoInterfaceLabel(g_cachedNics));
    SendMessageW(g_netIfaceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(autoLbl.c_str()));
    for (const auto& ni : g_cachedNics) {
      std::wstring lbl = utf8ToWide(osyn::ui::formatNetworkInterfaceLabel(ni, false));
      SendMessageW(g_netIfaceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str()));
    }
    if (osyn::isWildcardInterfaceSelector(g_cfg.networkInterface)) {
      SendMessageW(g_netIfaceCombo, CB_SETCURSEL, 0, 0);
    } else if (boundIdx >= 0) {
      SendMessageW(g_netIfaceCombo, CB_SETCURSEL, boundIdx + 1, 0);
    } else {
      std::wstring off = wTr("⚠ 已绑定（当前离线）：", "⚠ Bound (offline): ") + utf8ToWide(g_cfg.networkInterface);
      SendMessageW(g_netIfaceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(off.c_str()));
      SendMessageW(g_netIfaceCombo, CB_SETCURSEL, int(g_cachedNics.size()) + 1, 0);
    }
  }
  g_syncingUI = prevSync;
}

void refreshLanIps(bool logResult) {
  auto rawNics = osyn::listNetworkInterfaces(true);
  g_cachedNics.clear();
  for (auto& ni : rawNics) {
    if (!ni.isFakeIpTun) g_cachedNics.push_back(std::move(ni));
  }
  g_lastNicsSig = osyn::ui::computeInterfacesSignature(g_cachedNics);
  g_allLanIps.clear();
  for (size_t i = 0; i < g_cachedNics.size(); ++i) {
    if (i) g_allLanIps += " / ";
    g_allLanIps += g_cachedNics[i].displayName + " " + g_cachedNics[i].ip;
  }
  rebuildNicCombos();
  refreshAllViews();
  if (logResult) {
    appendLog(std::string(tr("已刷新网卡与 IP：", "Refreshed NICs & IPs: ")) +
              (g_allLanIps.empty() ? "None" : g_allLanIps));
  }
}

void applyFormToModel() {
  if (g_syncingUI) return;
  if (!isSharingActive()) {
    if (g_roleSegment) g_cfg.role = (segGetSelected(g_roleSegment) == 1) ? osyn::Role::Client : osyn::Role::Server;
    if (g_name) { std::string nm = getTextUtf8(g_name); if (!nm.empty()) g_cfg.name = nm; }
    if (g_port) { int p = std::atoi(getTextUtf8(g_port).c_str()); if (p > 0 && p <= 65535) { g_cfg.port = p; g_cfg.serverPort = p; } }
    if (g_serverHost) { std::string host = getTextUtf8(g_serverHost); if (!host.empty()) g_cfg.serverHost = host; }
    if (g_backend) g_cfg.backend = (SendMessageW(g_backend, CB_GETCURSEL, 0, 0) == 1) ? osyn::Backend::Null : osyn::Backend::Real;
    if (g_chkEncrypt) g_cfg.encryptionEnabled = (SendMessageW(g_chkEncrypt, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (g_chkReqPair) g_cfg.requirePairing = (SendMessageW(g_chkReqPair, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (g_pinEdit) g_cfg.pairingPin = getTextUtf8(g_pinEdit);
    if (g_chkDiscovery) g_cfg.discoveryEnabled = (SendMessageW(g_chkDiscovery, BM_GETCHECK, 0, 0) == BST_CHECKED);
  }
  if (g_clipSync) g_cfg.clipboardSync = (SendMessageW(g_clipSync, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_clipMaxEdit) { int maxMB = std::atoi(getTextUtf8(g_clipMaxEdit).c_str()); if (maxMB >= 1 && maxMB <= 1024) g_cfg.clipboardMaxMB = maxMB; }
  if (g_chkClipText) g_cfg.clipSyncText = (SendMessageW(g_chkClipText, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkClipImg) g_cfg.clipSyncImage = (SendMessageW(g_chkClipImg, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkClipFile) g_cfg.clipSyncFiles = (SendMessageW(g_chkClipFile, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkClipLazy) g_cfg.clipLazy = (SendMessageW(g_chkClipLazy, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_dcEdit) g_cfg.deadCornerPx = std::clamp(std::atoi(getTextUtf8(g_dcEdit).c_str()), 0, 300);
  if (g_delayEdit) g_cfg.switchDelayMs = std::clamp(std::atoi(getTextUtf8(g_delayEdit).c_str()), 0, 2000);
  if (g_chkReqMod) g_cfg.switchRequireMod = (SendMessageW(g_chkReqMod, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkDoubleTap) g_cfg.doubleTapEdge = (SendMessageW(g_chkDoubleTap, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkHotkeys) g_cfg.hotkeysEnabled = (SendMessageW(g_chkHotkeys, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkDragDrop) g_cfg.dragDropEnabled = (SendMessageW(g_chkDragDrop, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkWake) g_cfg.wakeOnEnter = (SendMessageW(g_chkWake, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkCue) g_cfg.visualSwitchCue = (SendMessageW(g_chkCue, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkAutoStart) g_cfg.autoStartSharing = (SendMessageW(g_chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkLaunchLogin) g_cfg.launchAtLogin = (SendMessageW(g_chkLaunchLogin, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkCloseTray) g_cfg.closeToTray = (SendMessageW(g_chkCloseTray, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (g_chkUseWinSvc) g_cfg.useWindowsService = (SendMessageW(g_chkUseWinSvc, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (osyn::ScreenRect* h = g_cfg.hostScreen()) h->name = g_cfg.name;

  if (g_engine) g_engine->updateLiveOptions(osyn::liveOptionsFromConfig(g_cfg));
}

void sanitizeConfigBeforeSaveOrStart() {
  osyn::ui::sanitizeAppConfig(g_cfg, "WinPC");
  if (g_cfg.identityKeyPath.empty()) g_cfg.identityKeyPath = osyn::ui::defaultIdentityKeyPath(g_configPathUtf8);
}

// ---- Windows Lock-Screen Service Async Ops & Live Status Polling ----
void refreshServiceStatus(bool force = false);

void runElevatedServiceAsync(HWND owner, const std::string& cliUtf8, const std::string& argsUtf8,
                             const std::string& okMsg, const std::string& failPrefix,
                             bool fallbackForegroundOnCancel = false) {
  if (g_svcOpBusy.exchange(true, std::memory_order_acq_rel)) {
    appendLog(tr("已有后台服务操作正在执行，请稍候...", "A service operation is already in progress..."));
    return;
  }
  refreshServiceStatus(true);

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
      if (ans == IDYES) startForegroundEngine();
      else appendLog(tr("已取消启动锁屏后台服务。", "Cancelled starting lock-screen service."));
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

void refreshServiceStatus(bool force) {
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

  std::string btnTxt = (st == osyn::ServiceState::Running)
                           ? tr("停止服务", "Stop Service")
                           : (st == osyn::ServiceState::Stopped ? tr("启动服务", "Start Service")
                                                                : tr("启用服务", "Enable Service"));
  if (g_cfgSvcBtn) { setTextUtf8(g_cfgSvcBtn, btnTxt); EnableWindow(g_cfgSvcBtn, busy ? FALSE : TRUE); }
  if (g_ovSvcBtn) { setTextUtf8(g_ovSvcBtn, btnTxt); EnableWindow(g_ovSvcBtn, busy ? FALSE : TRUE); }
  if (g_cfgSvcUninstBtn) EnableWindow(g_cfgSvcUninstBtn, (!busy && st != osyn::ServiceState::NotInstalled) ? TRUE : FALSE);

  if (g_cfgSvcStatus) {
    setTextUtf8(g_cfgSvcStatus, st == osyn::ServiceState::Running
                                    ? tr("状态：● 运行中（支持 Win+L 锁屏 / 登录界面 / UAC 控制）",
                                         "Status: ● Running (Lock Screen / Sign-In / UAC active)")
                                    : (st == osyn::ServiceState::Stopped ? tr("状态：○ 已安装但未运行", "Status: ○ Installed (Stopped)")
                                                                         : tr("状态：未安装", "Status: Not installed")));
  }
  if (g_ovSvcStatus) {
    g_ovSvcColor = (st == osyn::ServiceState::Running) ? kColSuccess : kColTextSecondary;
    setTextUtf8(g_ovSvcStatus, st == osyn::ServiceState::Running
                                   ? tr("● 运行中", "● Running")
                                   : (st == osyn::ServiceState::Stopped ? tr("○ 已停止", "○ Stopped")
                                                                        : tr("未安装", "Off")));
    InvalidateRect(g_ovSvcStatus, nullptr, TRUE);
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
        std::string act = live.activeScreen.empty() ? tr("本机", "Host") : live.activeScreen;
        std::snprintf(buf, sizeof(buf),
                      tr("主机运行中 · 端口 %d · %u 台在线 · 控制：%s（锁屏服务）",
                         "Host Running · Port %d · %u online · Active: %s (Service)"),
                      live.boundPort, unsigned(live.clients.size()), act.c_str());
        setLiveStatus(kColSuccess, buf, tr("锁屏服务·主机", "Service · Host"),
                      std::to_string(live.clients.size()) + tr(" 在线 · ", " online · ") + act);
        if (listChanged) updateScreensAndDevicesState();
      } else if (hasLive && live.role == "client") {
        if (live.connected) {
          std::string enc = live.encrypted ? " [E2E]" : "";
          std::snprintf(buf, sizeof(buf),
                        tr("已连接主机 %s:%d%s（锁屏服务）", "Connected to %s:%d%s (Service)"),
                        live.serverHost.c_str(), live.serverPort, enc.c_str());
          setLiveStatus(kColSuccess, buf, tr("锁屏服务·已连接", "Service · Connected"),
                        live.serverHost + ":" + std::to_string(live.serverPort));
          g_cliConnColor = kColSuccess;
          setTextUtf8(g_cliConn, std::string(tr("● 已连接 ", "● Connected ")) + live.serverHost + ":" + std::to_string(live.serverPort) + enc);
        } else {
          std::snprintf(buf, sizeof(buf),
                        tr("正在连接 %s:%d（锁屏服务·断线自动重连）...", "Connecting to %s:%d (Service)..."),
                        live.serverHost.c_str(), live.serverPort);
          setLiveStatus(kColWarn, buf, tr("锁屏服务·连接中", "Service · Connecting"),
                        live.serverHost + ":" + std::to_string(live.serverPort));
          g_cliConnColor = kColWarn;
          setTextUtf8(g_cliConn, std::string(tr("● 连接中 ", "● Connecting ")) + live.serverHost + ":" + std::to_string(live.serverPort) + "...");
        }
        if (g_cliConn) InvalidateRect(g_cliConn, nullptr, TRUE);
      } else {
        setLiveStatus(kColSuccess,
                      tr("锁屏后台服务运行中（正在初始化工作进程...）", "Lock-Screen Service Running (initializing worker...)"),
                      tr("锁屏服务运行中", "Service Running"), tr("初始化中...", "Starting..."));
      }
      if (hasLive && !live.fingerprint.empty()) {
        setTextUtf8(g_fpValue, live.fingerprint);
        std::string secSum = osyn::ui::formatSecuritySummary(g_cfg, live.fingerprint,
                                                             (live.role == "server") ? live.pin : "");
        setTextUtf8(g_ovHostSec, std::string(tr("安全：", "Security: ")) + secSum);
        setTextUtf8(g_ovClientSec, std::string(tr("安全：", "Security: ")) + secSum);
      }
      if (changed || force || statusChanged) { updateControlsFromModel(); syncMenuStates(); }
      return;
    }

    g_svcStatus = osyn::ServiceRuntimeStatus{};
    g_svcLogInitialized = false;
    g_svcLogOffset = 0;
    if (!g_startFailed) {
      std::string sub = g_primaryLanIp.empty() ? g_cfg.name : g_primaryLanIp;
      setLiveStatus(kColMutedDot,
                    tr("未启动 — 点击右上角「启动共享」开始", "Stopped — click Start Sharing to begin"),
                    tr("未启动", "Stopped"), sub);
    }
    if (changed) {
      g_cliConnColor = kColTextSecondary;
      setTextUtf8(g_cliConn, tr("○ 未连接", "○ Disconnected"));
      if (g_cliConn) InvalidateRect(g_cliConn, nullptr, TRUE);
    }
  }
  if (changed || force) { updateControlsFromModel(); syncMenuStates(); }
}

void updateStatusDisplay() {
  if (!g_engine) return;
  bool needRelayout = false;

  // Clipboard progress / lazy offer banner
  auto prog = g_engine->clipboardProgress();
  auto offer = g_engine->pendingClipboardOffer();
  bool showClip = prog.active || offer.available;
  if (showClip != g_showClipBanner) { g_showClipBanner = showClip; needRelayout = true; }
  if (prog.active) {
    setTextUtf8(g_clipLbl, osyn::ui::formatClipboardProgressText(
        prog.sending, prog.peer, prog.summary, prog.bytesDone, prog.bytesTotal));
    setTextUtf8(g_clipActBtn, tr("取消传输", "Cancel"));
  } else if (offer.available) {
    setTextUtf8(g_clipLbl, osyn::ui::formatClipboardOfferText(offer.from, offer.summary, offer.totalBytes));
    setTextUtf8(g_clipActBtn, tr("立即拉取", "Pull Now"));
  }

  std::string fp = g_engine->localFingerprint();
  std::string pin = g_engine->activePairingPin();
  if (!fp.empty()) setTextUtf8(g_fpValue, fp);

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
      setTextUtf8(g_approveLbl, osyn::ui::formatPendingClientPrompt(r.name, r.ip, r.screenW, r.screenH, r.fingerprint));
    }

    if (g_ovReturnHostBtn) ShowWindow(g_ovReturnHostBtn, act.empty() ? SW_HIDE : SW_SHOW);
    setTextUtf8(g_ovHostSec, std::string(tr("安全：", "Security: ")) + osyn::ui::formatSecuritySummary(g_cfg, fp, pin));

    if (!g_engine->captureActive() && g_cfg.backend == osyn::Backend::Real) {
      std::snprintf(buf, sizeof(buf), tr("主机异常（端口 %d）：键鼠钩子失败，请以管理员身份运行",
                                         "Host error (port %d): hook failed, run as Administrator"),
                    g_engine->boundPort());
      setLiveStatus(kColError, buf, tr("钩子异常", "Hook Error"), tr("请管理员运行", "Run as Admin"));
    } else {
      std::string actDisp = act.empty() ? tr("本机", "Host") : act;
      const char* fgNote = (g_cfg.backend == osyn::Backend::Real)
                               ? tr("（前台模式·锁屏不可用）", " (Foreground · No Lock Screen)")
                               : "";
      std::snprintf(buf, sizeof(buf), tr("主机运行中 · 端口 %d · %u 台在线 · 控制：%s%s",
                                         "Host Running · Port %d · %u online · Active: %s%s"),
                    g_engine->boundPort(), unsigned(clients.size()), actDisp.c_str(), fgNote);
      setLiveStatus(kColSuccess, buf, tr("前台·主机运行", "Foreground · Host"),
                    std::to_string(clients.size()) + tr(" 在线 · ", " online · ") + actDisp);
    }
    if (changed) updateScreensAndDevicesState();
    else if (g_layoutCanvas && g_activePage == NavPage::Screens) InvalidateRect(g_layoutCanvas, nullptr, FALSE);
    syncMenuStates();
  } else {
    auto [srvHost, srvPort] = g_engine->connectedServerEndpoint();
    setTextUtf8(g_ovClientSec, std::string(tr("安全：", "Security: ")) + osyn::ui::formatSecuritySummary(g_cfg, fp, ""));
    const char* fgNote = (g_cfg.backend == osyn::Backend::Real)
                             ? tr("（前台模式·锁屏不可用）", " (Foreground · No Lock Screen)")
                             : "";
    if (g_engine->connected()) {
      std::string enc = g_engine->connectionEncrypted() ? " [E2E]" : "";
      std::snprintf(buf, sizeof(buf), tr("已连接主机 %s:%d%s%s", "Connected to %s:%d%s%s"),
                    srvHost.c_str(), srvPort, enc.c_str(), fgNote);
      setLiveStatus(kColSuccess, buf, tr("前台·已连接", "Foreground · Connected"), srvHost + ":" + std::to_string(srvPort));
      g_cliConnColor = kColSuccess;
      setTextUtf8(g_cliConn, std::string(tr("● 已连接 ", "● Connected ")) + srvHost + ":" + std::to_string(srvPort) + enc);
    } else {
      std::snprintf(buf, sizeof(buf), tr("正在连接 %s:%d%s...", "Connecting to %s:%d%s..."),
                    srvHost.c_str(), srvPort, fgNote);
      setLiveStatus(kColWarn, buf, tr("前台·连接中...", "Foreground · Connecting..."), srvHost + ":" + std::to_string(srvPort));
      g_cliConnColor = kColWarn;
      setTextUtf8(g_cliConn, std::string(tr("● 连接中 ", "● Connecting ")) + srvHost + ":" + std::to_string(srvPort) + "...");
    }
    if (g_cliConn) InvalidateRect(g_cliConn, nullptr, TRUE);
    syncMenuStates();
  }
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (needRelayout && mainHwnd) relayoutMain(mainHwnd);
}

// ---- Actions ----
void saveConfigWithLog() {
  applyFormToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string loginErr;
  if (!osyn::ui::applyLaunchAtLogin(g_cfg.launchAtLogin, selfExePathUtf8(), loginErr) && !loginErr.empty()) {
    appendLog(std::string(tr("开机自启设置失败：", "Launch at login failed: ")) + loginErr);
  }

  std::string err;
  if (osyn::saveConfig(g_configPathUtf8, g_cfg, err)) {
    markConfigDirty(false);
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

  applyFormToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string err;
  if (!osyn::saveConfig(g_configPathUtf8, g_cfg, err)) {
    appendLog(std::string(tr("保存配置失败：", "Save failed: ")) + err);
    return;
  }
  markConfigDirty(false);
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
    setLiveStatus(kColError, tr("启动失败（请查看「运行日志」排查原因）", "Start failed (check Logs for details)"),
                  tr("启动失败", "Start Failed"), tr("查看运行日志", "Check Logs"));
    delete g_engine;
    g_engine = nullptr;
    refreshAllViews();
    return;
  }
  g_cfg.screens = g_engine->screensSnapshot();
  refreshServiceStatus(true);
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

  applyFormToModel();
  std::string rawServerHost = g_serverHost ? getTextUtf8(g_serverHost) : g_cfg.serverHost;
  if (g_cfg.role == osyn::Role::Client && (rawServerHost.empty() || rawServerHost == "0.0.0.0")) {
    appendLog(tr("启动失败：请先在「概览」页填写或扫描选择主机 IP。", "Start failed: enter or scan Host IP in Overview first."));
    selectPage(NavPage::Overview);
    if (g_serverHost) SetFocus(g_serverHost);
    return;
  }
  sanitizeConfigBeforeSaveOrStart();
  g_uiDiscovery.stop();

  if (g_cfg.useWindowsService && g_cfg.backend == osyn::Backend::Real) {
    std::string saveErr;
    if (!osyn::saveConfig(g_configPathUtf8, g_cfg, saveErr)) {
      appendLog(std::string(tr("保存配置失败：", "Save failed: ")) + saveErr);
      return;
    }
    markConfigDirty(false);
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

// ---- Unified UI Sync Functions ----
void selectPage(NavPage page) {
  if (g_activePage == NavPage::Screens && page != NavPage::Screens && g_dragSession.active()) {
    g_dragSession.cancel(g_cfg.screens);
  }
  g_activePage = page;
  ShowWindow(g_pageOverview, page == NavPage::Overview ? SW_SHOW : SW_HIDE);
  ShowWindow(g_pageScreens, page == NavPage::Screens ? SW_SHOW : SW_HIDE);
  ShowWindow(g_pageSettings, page == NavPage::Settings ? SW_SHOW : SW_HIDE);
  ShowWindow(g_pageLogs, page == NavPage::Logs ? SW_SHOW : SW_HIDE);
  ShowWindow(g_pageHelp, page == NavPage::Help ? SW_SHOW : SW_HIDE);

  setTextUtf8(g_pageTitle, osyn::ui::navPageTitle(page));
  setTextUtf8(g_pageSubtitle, osyn::ui::navPageSubtitle(page));
  if (g_sidebar) InvalidateRect(g_sidebar, nullptr, FALSE);

  syncDiscoveryBrowserState();
  syncMenuStates();
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (mainHwnd) relayoutMain(mainHwnd);
}

void selectSettingsTab(SettingsTab tab) {
  g_activeSettingsTab = tab;
  if (g_settingsTabSeg) segSetSelected(g_settingsTabSeg, int(tab));
  ShowWindow(g_setTabGeneral, tab == SettingsTab::General ? SW_SHOW : SW_HIDE);
  ShowWindow(g_setTabInput, tab == SettingsTab::InputClipboard ? SW_SHOW : SW_HIDE);
  ShowWindow(g_setTabSecurity, tab == SettingsTab::SecurityNetwork ? SW_SHOW : SW_HIDE);
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (mainHwnd && g_activePage == NavPage::Settings) relayoutMain(mainHwnd);
}

void updateScreensAndDevicesState() {
  bool runningHost = isSharingActive() && g_cfg.role == osyn::Role::Server;
  bool isClientRole = (g_cfg.role == osyn::Role::Client);
  if (g_clientNoticeLbl && g_switchHostQuickBtn) {
    ShowWindow(g_clientNoticeLbl, isClientRole ? SW_SHOW : SW_HIDE);
    ShowWindow(g_switchHostQuickBtn, isClientRole ? SW_SHOW : SW_HIDE);
    EnableWindow(g_switchHostQuickBtn, !isSharingActive());
  }

  std::string summary = osyn::ui::formatScreensSummary(
      g_cfg.screens.size(), g_connectedNames.size(), g_activeScreen, runningHost, g_cfg.name);
  setTextUtf8(g_layoutSummary, summary);
  setTextUtf8(g_ovHostStats, summary);

  bool validClient = g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) &&
                     !g_cfg.screens[size_t(g_selectedIndex)].isHost;
  EnableWindow(g_placeLeftBtn, validClient);
  EnableWindow(g_placeRightBtn, validClient);
  EnableWindow(g_placeTopBtn, validClient);
  EnableWindow(g_placeBottomBtn, validClient);
  EnableWindow(g_removeBtn, validClient);
  EnableWindow(g_optSwap, validClient);
  EnableWindow(g_optInvV, validClient);
  EnableWindow(g_optInvH, validClient);
  EnableWindow(g_optScaleCombo, validClient);

  if (g_machList && IsWindow(g_machList)) {
    g_syncingUI = true;
    SendMessageW(g_machList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_machList);
    for (size_t i = 0; i < g_cfg.screens.size(); ++i) {
      const auto& s = g_cfg.screens[i];
      bool online = !s.isHost && g_connectedNames.count(s.name) != 0;
      bool isActive = runningHost && ((s.isHost && g_activeScreen.empty()) || (!s.isHost && g_activeScreen == s.name));
      std::wstring colName = utf8ToWide((s.isHost ? u8"★ " : "") + s.name);
      std::wstring colStatus = utf8ToWide(osyn::ui::formatScreenStatusText(s, online, isActive));
      std::wstring colIp = utf8ToWide(
          s.isHost ? osyn::ui::formatHostTableIp(g_cfg, g_cachedNics, g_primaryLanIp)
                   : (s.ip.empty() ? "-" : s.ip));
      std::wstring colOpts = utf8ToWide(osyn::ui::formatClientOptionsSummary(s));
      char szBuf[48]; std::snprintf(szBuf, sizeof(szBuf), "%d × %d", s.w, s.h);
      std::wstring colSz = utf8ToWide(szBuf);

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

    if (validClient) {
      const auto& s = g_cfg.screens[size_t(g_selectedIndex)];
      setTextUtf8(g_machOptTitle, std::string(tr("单机选项 · ", "Per-Client · ")) + s.name);
      SendMessageW(g_optSwap, BM_SETCHECK, s.swapCmdCtrl ? BST_CHECKED : BST_UNCHECKED, 0);
      SendMessageW(g_optInvV, BM_SETCHECK, s.invertScrollV ? BST_CHECKED : BST_UNCHECKED, 0);
      SendMessageW(g_optInvH, BM_SETCHECK, s.invertScrollH ? BST_CHECKED : BST_UNCHECKED, 0);
      SendMessageW(g_optScaleCombo, CB_SETCURSEL, osyn::ui::mouseScaleToPresetIndex(s.mouseScale), 0);
    } else {
      setTextUtf8(g_machOptTitle, tr("单机选项（选中一台被控机进行调整）", "Per-Client Options (select a client row)"));
      SendMessageW(g_optSwap, BM_SETCHECK, BST_UNCHECKED, 0);
      SendMessageW(g_optInvV, BM_SETCHECK, BST_UNCHECKED, 0);
      SendMessageW(g_optInvH, BM_SETCHECK, BST_UNCHECKED, 0);
      SendMessageW(g_optScaleCombo, CB_SETCURSEL, 2, 0);
    }
    g_syncingUI = false;
  }
  if (g_layoutCanvas) InvalidateRect(g_layoutCanvas, nullptr, FALSE);
  if (g_sidebar) InvalidateRect(g_sidebar, nullptr, FALSE);
}

void updateControlsFromModel() {
  bool isClient = (g_cfg.role == osyn::Role::Client);
  bool running = isSharingActive();
  bool busy = g_svcOpBusy.load(std::memory_order_acquire);

  g_syncingUI = true;
  if (g_roleSegment) segSetSelected(g_roleSegment, isClient ? 1 : 0);
  setTextUtf8(g_name, g_cfg.name);
  setTextUtf8(g_port, std::to_string(isClient ? g_cfg.serverPort : g_cfg.port));
  setTextUtf8(g_serverHost, g_cfg.serverHost);
  if (g_backend) SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);

  SendMessageW(g_chkEncrypt, BM_SETCHECK, g_cfg.encryptionEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_chkReqPair, BM_SETCHECK, g_cfg.requirePairing ? BST_CHECKED : BST_UNCHECKED, 0);
  std::string fp, activePin = g_cfg.pairingPin;
  if (g_engine) {
    fp = g_engine->localFingerprint();
    if (!g_engine->activePairingPin().empty()) activePin = g_engine->activePairingPin();
  } else if (g_lastSvcState == osyn::ServiceState::Running && g_svcStatus.valid) {
    fp = g_svcStatus.fingerprint;
    if (!g_svcStatus.pin.empty()) activePin = g_svcStatus.pin;
  }
  setTextUtf8(g_pinEdit, activePin);
  SendMessageW(g_chkDiscovery, BM_SETCHECK, g_cfg.discoveryEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_fpValue, fp.empty() ? tr("启动共享后生成并显示 256 位身份指纹", "Generated and shown when sharing starts") : fp);

  std::string secSummary = osyn::ui::formatSecuritySummary(g_cfg, fp, isClient ? "" : activePin);
  setTextUtf8(g_ovHostSec, std::string(tr("安全：", "Security: ")) + secSummary);
  setTextUtf8(g_ovClientSec, std::string(tr("安全：", "Security: ")) + secSummary);

  SendMessageW(g_ovClipCheck, BM_SETCHECK, g_cfg.clipboardSync ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(g_clipSync, BM_SETCHECK, g_cfg.clipboardSync ? BST_CHECKED : BST_UNCHECKED, 0);
  setTextUtf8(g_ovClipSummary, osyn::ui::formatClipboardSummary(g_cfg));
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
  SendMessageW(g_chkUseWinSvc, BM_SETCHECK, g_cfg.useWindowsService ? BST_CHECKED : BST_UNCHECKED, 0);
  g_syncingUI = false;

  if (g_roleSegment) segSetEnabled(g_roleSegment, !running);
  EnableWindow(g_name, !running);
  EnableWindow(g_port, !running);
  EnableWindow(g_serverHost, !running && isClient);
  EnableWindow(g_backend, !running);
  EnableWindow(g_chkEncrypt, !running);
  EnableWindow(g_chkReqPair, !running && g_cfg.encryptionEnabled);
  EnableWindow(g_pinEdit, !running && g_cfg.encryptionEnabled && g_cfg.requirePairing);
  EnableWindow(g_chkDiscovery, !running);
  if (g_netIfaceCombo) EnableWindow(g_netIfaceCombo, !running);

  bool clipOn = g_cfg.clipboardSync;
  EnableWindow(g_clipMaxEdit, clipOn);
  EnableWindow(g_chkClipText, clipOn);
  EnableWindow(g_chkClipImg, clipOn);
  EnableWindow(g_chkClipFile, clipOn);
  EnableWindow(g_chkClipLazy, clipOn);

  setTextUtf8(g_setSecLockHint, running
                                    ? tr("共享运行中，停止共享后可修改加密与发现选项", "Stop sharing to modify encryption or discovery settings")
                                    : tr("默认启用 OSE2（Noise_XX + ChaCha20-Poly1305）端到端加密与公钥钉扎",
                                         "OSE2 (Noise_XX + ChaCha20-Poly1305) end-to-end encryption & key pinning"));

  setTextUtf8(g_roleDesc, running ? osyn::ui::roleRunningLockHint()
                                  : (isClient ? osyn::ui::roleClientDesc() : osyn::ui::roleServerDesc()));

  HWND hostCtrls[] = {g_ovHostStats, g_ovHostSec, g_ovGoScreensBtn, g_ovGoSecBtn};
  HWND cliCtrls[] = {g_serverLbl, g_serverHost, g_cliConn, g_discLbl, g_discCombo, g_discScanBtn, g_discUseBtn, g_ovClientSec};
  showCtrls(hostCtrls, 4, !isClient);
  showCtrls(cliCtrls, 8, isClient);
  if (g_ovReturnHostBtn) ShowWindow(g_ovReturnHostBtn, (g_engine && !isClient && !g_activeScreen.empty()) ? SW_SHOW : SW_HIDE);

  rebuildNicCombos();
  if (g_ovBindSummary) {
    setTextUtf8(g_ovBindSummary, osyn::ui::formatBindModeSummary(g_cfg, g_cachedNics));
    bool offlineBind = !osyn::isWildcardInterfaceSelector(g_cfg.networkInterface) &&
                       osyn::ui::findInterfaceIndexBySelector(g_cachedNics, g_cfg.networkInterface) < 0;
    g_bindSummaryColor = offlineBind ? kColWarn : kColTextSecondary;
    InvalidateRect(g_ovBindSummary, nullptr, TRUE);
  }
  if (g_ipCombo) EnableWindow(g_ipCombo, !g_cachedNics.empty());
  EnableWindow(g_copyIpBtn, !g_primaryLanIp.empty());

  g_ctaState.dangerStyle = running;
  g_ctaState.enabled = !busy;
  setTextUtf8(g_startBtn, running ? tr("停止共享", "Stop Sharing") : tr("启动共享", "Start Sharing"));
  if (g_startBtn) InvalidateRect(g_startBtn, nullptr, FALSE);
  if (g_sidebar) InvalidateRect(g_sidebar, nullptr, FALSE);

  refreshDiscoveredCombo();
}

void refreshAllViews() {
  updateControlsFromModel();
  updateScreensAndDevicesState();
  syncMenuStates();
  if (!isSharingActive() && !g_startFailed) {
    std::string sub = g_primaryLanIp.empty() ? g_cfg.name : g_primaryLanIp;
    setLiveStatus(kColMutedDot,
                  tr("未启动 — 点击右上角「启动共享」开始", "Stopped — click Start Sharing to begin"),
                  tr("未启动", "Stopped"), sub);
  }
  syncDiscoveryBrowserState();
}

// ---- Unified Top Menu Bar ----
HMENU buildMainMenu() {
  HMENU bar = CreateMenu();

  // 1. Service Menu (matches macOS)
  HMENU mService = CreatePopupMenu();
  AppendMenuW(mService, MF_STRING, kIdStart, wTr("启动共享\tCtrl+R", "Start Sharing\tCtrl+R").c_str());
  AppendMenuW(mService, MF_STRING, kIdReturnHost, wTr("切回主机\tCtrl+Shift+H", "Return to Host\tCtrl+Shift+H").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdSave, wTr("保存配置\tCtrl+S", "Save Config\tCtrl+S").c_str());
  AppendMenuW(mService, MF_STRING, kIdExportLog, wTr("导出运行日志...\tCtrl+E", "Export Logs...\tCtrl+E").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdSvc, wTr("启用锁屏后台服务(&L)", "Enable Lock-Screen Service(&L)").c_str());
  AppendMenuW(mService, MF_STRING, kIdSvcUninst, wTr("卸载锁屏后台服务(&U)", "Uninstall Service(&U)").c_str());
  AppendMenuW(mService, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mService, MF_STRING, kIdExit, wTr("退出(&X)\tAlt+F4", "Exit(&X)\tAlt+F4").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mService), wTr("服务(&S)", "Service(&S)").c_str());

  // 2. View Menu (matches macOS)
  HMENU mView = CreatePopupMenu();
  AppendMenuW(mView, MF_STRING, kIdNavOverview, (utf8ToWide(osyn::ui::navPageLabel(NavPage::Overview)) + L"\tCtrl+1").c_str());
  AppendMenuW(mView, MF_STRING, kIdNavScreens, (utf8ToWide(osyn::ui::navPageLabel(NavPage::Screens)) + L"\tCtrl+2").c_str());
  AppendMenuW(mView, MF_STRING, kIdNavSettings, (utf8ToWide(osyn::ui::navPageLabel(NavPage::Settings)) + L"\tCtrl+3").c_str());
  AppendMenuW(mView, MF_STRING, kIdNavLogs, (utf8ToWide(osyn::ui::navPageLabel(NavPage::Logs)) + L"\tCtrl+4").c_str());
  AppendMenuW(mView, MF_STRING, kIdNavHelp, (utf8ToWide(osyn::ui::navPageLabel(NavPage::Help)) + L"\tCtrl+5").c_str());
  AppendMenuW(mView, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mView, MF_STRING, kIdRoleHost, wTr("主机模式 (Server)", "Host Mode (Server)").c_str());
  AppendMenuW(mView, MF_STRING, kIdRoleClient, wTr("被控机模式 (Client)", "Client Mode (Client)").c_str());
  AppendMenuW(mView, MF_SEPARATOR, 0, nullptr);
  HMENU mLang = CreatePopupMenu();
  AppendMenuW(mLang, MF_STRING, kIdLangAuto, wTr("跟随系统 (Auto)", "System Auto").c_str());
  AppendMenuW(mLang, MF_STRING, kIdLangZh, L"\u7B80\u4F53\u4E2D\u6587");
  AppendMenuW(mLang, MF_STRING, kIdLangEn, L"English");
  AppendMenuW(mView, MF_POPUP, reinterpret_cast<UINT_PTR>(mLang), wTr("界面语言 / Language", "Language / 语言").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mView), wTr("视图(&V)", "View(&V)").c_str());

  // 3. Tools Menu (matches macOS)
  HMENU mTools = CreatePopupMenu();
  AppendMenuW(mTools, MF_STRING, kIdMenuClipSync, wTr("同步剪贴板 (实时生效)", "Clipboard Sync (Live)").c_str());
  AppendMenuW(mTools, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(mTools, MF_STRING, kIdCopyIp, wTr("复制本机局域网 IP", "Copy Local LAN IP").c_str());
  AppendMenuW(mTools, MF_STRING, kIdRefreshIp, wTr("刷新本机局域网 IP", "Refresh LAN IP").c_str());
  AppendMenuW(mTools, MF_STRING, kIdMenuScanLan, wTr("扫描局域网主机", "Scan LAN Hosts").c_str());
  AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(mTools), wTr("工具(&T)", "Tools(&T)").c_str());

  // 4. Help Menu (matches macOS)
  HMENU mHelp = CreatePopupMenu();
  AppendMenuW(mHelp, MF_STRING, kIdHelp, wTr("使用说明与快捷键\tF1", "User Guide & Shortcuts\tF1").c_str());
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

void syncMenuStates() {
  if (!g_menuBar) return;
  bool svcRunning = (g_lastSvcState == osyn::ServiceState::Running);
  bool running = isSharingActive();
  bool isHost = (g_cfg.role == osyn::Role::Server);
  bool busy = g_svcOpBusy.load(std::memory_order_acquire);

  ModifyMenuW(g_menuBar, kIdStart, MF_BYCOMMAND | MF_STRING, kIdStart,
              running ? wTr("停止共享\tCtrl+R", "Stop Sharing\tCtrl+R").c_str()
                      : wTr("启动共享\tCtrl+R", "Start Sharing\tCtrl+R").c_str());
  EnableMenuItem(g_menuBar, kIdStart, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
  EnableMenuItem(g_menuBar, kIdReturnHost, MF_BYCOMMAND | ((g_engine && isHost) ? MF_ENABLED : MF_GRAYED));

  std::wstring svcLabel = svcRunning
                              ? wTr("停止锁屏后台服务(&L)", "Stop Lock-Screen Service(&L)")
                              : ((g_lastSvcState == osyn::ServiceState::Stopped)
                                     ? wTr("启动锁屏后台服务(&L)", "Start Lock-Screen Service(&L)")
                                     : wTr("启用锁屏后台服务(&L)", "Enable Lock-Screen Service(&L)"));
  ModifyMenuW(g_menuBar, kIdSvc, MF_BYCOMMAND | MF_STRING, kIdSvc, svcLabel.c_str());
  EnableMenuItem(g_menuBar, kIdSvc, MF_BYCOMMAND | (busy ? MF_GRAYED : MF_ENABLED));
  EnableMenuItem(g_menuBar, kIdSvcUninst, MF_BYCOMMAND | ((!busy && g_lastSvcState != osyn::ServiceState::NotInstalled) ? MF_ENABLED : MF_GRAYED));

  const int navIds[osyn::ui::kNavPageCount] = {kIdNavOverview, kIdNavScreens, kIdNavSettings, kIdNavLogs, kIdNavHelp};
  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    CheckMenuItem(g_menuBar, navIds[i], MF_BYCOMMAND | (int(g_activePage) == i ? MF_CHECKED : MF_UNCHECKED));
  }
  CheckMenuItem(g_menuBar, kIdRoleHost, MF_BYCOMMAND | (isHost ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_menuBar, kIdRoleClient, MF_BYCOMMAND | (!isHost ? MF_CHECKED : MF_UNCHECKED));
  EnableMenuItem(g_menuBar, kIdRoleHost, MF_BYCOMMAND | (running ? MF_GRAYED : MF_ENABLED));
  EnableMenuItem(g_menuBar, kIdRoleClient, MF_BYCOMMAND | (running ? MF_GRAYED : MF_ENABLED));

  CheckMenuItem(g_menuBar, kIdMenuClipSync, MF_BYCOMMAND | (g_cfg.clipboardSync ? MF_CHECKED : MF_UNCHECKED));
  EnableMenuItem(g_menuBar, kIdCopyIp, MF_BYCOMMAND | (g_primaryLanIp.empty() ? MF_GRAYED : MF_ENABLED));
  CheckMenuItem(g_menuBar, kIdLangAuto, MF_BYCOMMAND | (g_cfg.language == "auto" ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_menuBar, kIdLangZh, MF_BYCOMMAND | (g_cfg.language == "zh" ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(g_menuBar, kIdLangEn, MF_BYCOMMAND | (g_cfg.language == "en" ? MF_CHECKED : MF_UNCHECKED));
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (mainHwnd) {
    DrawMenuBar(mainHwnd);
    updateTrayIcon(mainHwnd);
  }
  syncLangComboSelection();
}

void rebuildLangCombos() {
  g_syncingUI = true;
  int idx = osyn::i18n::langPrefToIndex(g_cfg.language);
  HWND combos[] = {g_ovLangCombo, g_cfgLangCombo};
  for (HWND c : combos) {
    if (!c || !IsWindow(c)) continue;
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("跟随系统 (Auto)", "System Auto").c_str()));
    SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u7B80\u4F53\u4E2D\u6587"));
    SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
    SendMessageW(c, CB_SETCURSEL, idx, 0);
  }
  g_syncingUI = false;
}

void syncLangComboSelection() {
  g_syncingUI = true;
  int idx = osyn::i18n::langPrefToIndex(g_cfg.language);
  HWND combos[] = {g_ovLangCombo, g_cfgLangCombo};
  for (HWND c : combos) {
    if (c && IsWindow(c) && SendMessageW(c, CB_GETCURSEL, 0, 0) != idx) {
      SendMessageW(c, CB_SETCURSEL, idx, 0);
    }
  }
  g_syncingUI = false;
}

void applyLocalizedTexts() {
  HWND mainHwnd = g_main.load(std::memory_order_acquire);
  if (mainHwnd) {
    rebuildMainMenu(mainHwnd);
    SetWindowTextW(mainHwnd, L"OpenSynergy");
  }
  rebuildLangCombos();

  setTextUtf8(g_pageTitle, osyn::ui::navPageTitle(g_activePage));
  setTextUtf8(g_pageSubtitle, osyn::ui::navPageSubtitle(g_activePage));
  setTextUtf8(g_saveBtn, tr("保存配置", "Save Config"));
  addTooltip(mainHwnd, g_saveBtn, osyn::ui::tooltipSaveConfig());
  markConfigDirty(g_configDirty);

  // Banners
  setTextUtf8(g_approveAllowBtn, tr("允许并加入", "Approve & Add"));
  setTextUtf8(g_approveRejectBtn, tr("拒绝", "Reject"));
  if (!g_engine) setTextUtf8(g_clipActBtn, tr("取消", "Cancel"));

  // Overview
  setTextUtf8(g_ovReturnHostBtn, tr("切回主机", "Return to Host"));
  setTextUtf8(g_ovRoleCaption, tr("本机角色", "Role"));
  segSetLabels(g_roleSegment, {wTr("主机 (Server)", "Host (Server)"), wTr("被控机 (Client)", "Client")});
  setTextUtf8(g_ovNetTitle, tr("网络与连接", "Network & Connection"));
  setTextUtf8(g_nameLbl, tr("本机名称", "Name"));
  setTextUtf8(g_portLbl, tr("端口", "Port"));
  setTextUtf8(g_ipLbl, tr("本机 IP", "LAN IP"));
  addTooltip(g_pageOverview, g_ipCombo, osyn::ui::tooltipCopyIp());
  setTextUtf8(g_copyIpBtn, tr("复制", "Copy"));
  addTooltip(g_pageOverview, g_copyIpBtn, osyn::ui::tooltipCopyIp());
  setTextUtf8(g_refreshIpBtn, tr("刷新", "Refresh"));
  addTooltip(g_pageOverview, g_serverHost, osyn::ui::tooltipServerHost());
  setTextUtf8(g_ovGoScreensBtn, tr("排列屏幕与设备 →", "Arrange Screens & Devices →"));
  setTextUtf8(g_ovGoSecBtn, tr("安全与配对设置 →", "Security & Pairing →"));
  setTextUtf8(g_serverLbl, tr("主机 IP", "Host IP"));
  setTextUtf8(g_discLbl, tr("局域网发现", "LAN Hosts"));
  setTextUtf8(g_discScanBtn, tr("扫描", "Scan"));
  setTextUtf8(g_discUseBtn, tr("填入", "Use"));
  setTextUtf8(g_ovQuickTitle, tr("快捷控制与系统状态", "Quick Controls & System"));
  setTextUtf8(g_ovClipCheck, tr("启用剪贴板同步（实时生效）", "Clipboard Sync (Live)"));
  setTextUtf8(g_ovClipMoreBtn, tr("更多设置...", "Options..."));
  setTextUtf8(g_ovLangLbl, tr("界面语言 / Language", "Language / 界面语言"));
  setTextUtf8(g_ovSvcCaption, tr("锁屏服务", "Lock Service"));

  // Screens & Devices
  setTextUtf8(g_clientNoticeLbl, tr("当前为被控机模式；屏幕布局与受控设备列表仅在主机模式下生效。",
                                    "Client mode is active; screen layout and managed devices apply in Host mode."));
  setTextUtf8(g_switchHostQuickBtn, tr("切换为主机模式", "Switch to Host"));
  setTextUtf8(g_quickLbl, tr("快捷贴边：", "Quick Place:"));
  setTextUtf8(g_placeLeftBtn, tr("← 左", "← Left"));
  setTextUtf8(g_placeRightBtn, tr("→ 右", "→ Right"));
  setTextUtf8(g_placeTopBtn, tr("↑ 上", "↑ Above"));
  setTextUtf8(g_placeBottomBtn, tr("↓ 下", "↓ Below"));
  setTextUtf8(g_layoutHint, osyn::ui::serverLayoutHint());
  setTextUtf8(g_devicesTitle, tr("受控设备管理", "Managed Devices"));
  setCueBanner(g_newName, tr("被控机名称（如 MacPC）", "Client name (e.g. MacPC)"));
  setCueBanner(g_newIp, tr("备注 / IP（可选）", "Note / IP (optional)"));
  setTextUtf8(g_addBtn, tr("添加 / 更新", "Add / Update"));
  setTextUtf8(g_removeBtn, tr("删除选中", "Remove"));
  if (g_machList) {
    auto setColTitle = [&](int idx, const char* title) {
      std::wstring wt = utf8ToWide(title);
      LVCOLUMNW col{}; col.mask = LVCF_TEXT; col.pszText = const_cast<LPWSTR>(wt.c_str());
      ListView_SetColumn(g_machList, idx, &col);
    };
    setColTitle(0, tr("屏幕名称", "Screen"));
    setColTitle(1, tr("状态", "Status"));
    setColTitle(2, tr("备注 / IP", "Note / IP"));
    setColTitle(3, tr("独立选项", "Options"));
    setColTitle(4, tr("分辨率", "Resolution"));
  }
  setTextUtf8(g_optSwap, tr("互换 Ctrl ↔ Cmd", "Swap Ctrl ↔ Cmd"));
  setTextUtf8(g_optInvV, tr("翻转垂直滚轮", "Invert V-Scroll"));
  setTextUtf8(g_optInvH, tr("翻转水平滚轮", "Invert H-Scroll"));
  setTextUtf8(g_optScaleLbl, tr("指针倍率", "Speed"));

  // Settings
  segSetLabels(g_settingsTabSeg, {
      utf8ToWide(osyn::ui::settingsTabLabel(SettingsTab::General)),
      utf8ToWide(osyn::ui::settingsTabLabel(SettingsTab::InputClipboard)),
      utf8ToWide(osyn::ui::settingsTabLabel(SettingsTab::SecurityNetwork))
  });
  setTextUtf8(g_setStartupTitle, tr("启动与系统托盘", "Startup & System Tray"));
  setTextUtf8(g_chkAutoStart, tr("打开软件时自动启动共享", "Auto-start sharing when app launches"));
  setTextUtf8(g_chkLaunchLogin, tr("登录系统时开机自启动", "Launch OpenSynergy at login"));
  setTextUtf8(g_chkCloseTray, tr("关闭主窗口时最小化到系统托盘", "Minimize to System Tray when closing window"));
  setTextUtf8(g_setLangTitle, tr("界面语言", "Display Language"));
  setTextUtf8(g_cfgLangLbl, tr("语言偏好 / Language", "Language / 语言"));
  setTextUtf8(g_cfgLangHint, tr("切换后所有页面与菜单实时刷新并自动保存", "Updates all pages & menus immediately and saves automatically"));
  setTextUtf8(g_setSvcTitle, tr("Windows 锁屏与 UAC 后台服务", "Windows Lock-Screen & UAC Service"));
  setTextUtf8(g_chkUseWinSvc, tr("启动共享时默认使用锁屏/UAC 后台服务（推荐，支持 Win+L 锁屏与 UAC 控制）",
                                 "Use Lock-Screen & UAC Service on Start Sharing (recommended, supports Win+L & UAC)"));
  setTextUtf8(g_cfgSvcUninstBtn, tr("卸载服务", "Uninstall"));

  setTextUtf8(g_setClipTitle, tr("剪贴板同步与跨机拖拽", "Clipboard Sync & Drag-and-Drop"));
  setTextUtf8(g_clipSync, tr("启用剪贴板同步（实时生效）", "Enable Clipboard Sync (Live)"));
  setTextUtf8(g_clipMaxLbl, tr("单次上限 (MB)", "Max Size (MB)"));
  setTextUtf8(g_clipTypesLbl, tr("同步类型：", "Content Types:"));
  setTextUtf8(g_chkClipText, tr("文字", "Text"));
  setTextUtf8(g_chkClipImg, tr("图片", "Image"));
  setTextUtf8(g_chkClipFile, tr("文件", "Files"));
  setTextUtf8(g_chkClipLazy, tr("大文件按需拉取 (Lazy)", "Lazy Transfer (metadata first)"));
  setTextUtf8(g_chkDragDrop, tr("启用跨机文件拖拽（按住左键将文件拖过绿色共享边）",
                                "Enable cross-machine file drag-and-drop across green edges"));
  setTextUtf8(g_setEdgeTitle, tr("边缘切屏与防误触", "Edge Switching & Anti-Accident"));
  setTextUtf8(g_dcLbl, tr("死角保护 (px)", "Dead Corner (px)"));
  setTextUtf8(g_delayLbl, tr("切屏延迟 (ms)", "Switch Delay (ms)"));
  setTextUtf8(g_chkReqMod, tr("切屏时需按住 Alt / Ctrl 键", "Require holding Alt / Ctrl to cross edge"));
  setTextUtf8(g_chkDoubleTap, tr("双击屏幕边缘触发切屏", "Double-tap screen edge to switch"));
  setTextUtf8(g_setErgoTitle, tr("快捷键与视觉反馈", "Hotkeys & Feedback"));
  setTextUtf8(g_chkHotkeys, tr("启用全局快捷键（Ctrl+Alt+Esc 返回主机，Ctrl+Alt+1..9 / 方向键切屏）",
                               "Enable global hotkeys (Ctrl+Alt+Esc return, Ctrl+Alt+1..9 / Arrows switch)"));
  setTextUtf8(g_chkWake, tr("光标切入时自动唤醒目标屏幕", "Wake display automatically on enter"));
  setTextUtf8(g_chkCue, tr("切屏时显示边缘光环视觉提示", "Show visual switch cue halo"));

  setTextUtf8(g_setSecTitle, tr("端到端加密与设备配对 (OSE2 / Noise_XX)", "End-to-End Encryption & Pairing (OSE2 / Noise_XX)"));
  setTextUtf8(g_chkEncrypt, tr("启用端到端加密（Noise_XX + ChaCha20-Poly1305）", "Enable E2E Encryption (Noise_XX + ChaCha20-Poly1305)"));
  setTextUtf8(g_chkReqPair, tr("启用 PIN 配对与新设备信任验证", "Require PIN Pairing / Trusted Peer Verification"));
  setTextUtf8(g_pinLbl, tr("配对 PIN 码", "Pairing PIN"));
  setCueBanner(g_pinEdit, tr("6 位数字（留空启动时自动生成）", "6 digits (auto-generated if empty)"));
  setTextUtf8(g_fpCaption, tr("本机身份指纹", "Local Identity FP"));
  setTextUtf8(g_setAdvTitle, tr("局域网发现、网卡绑定与高级参数", "LAN Discovery, Network Interface & Advanced"));
  setTextUtf8(g_chkDiscovery, tr("启用局域网 UDP 自动发现（多网卡并发扫描主机并追踪 IP 变化）",
                                 "Enable LAN UDP Auto-Discovery (multi-NIC scan & track IP changes)"));
  setTextUtf8(g_netIfaceLbl, tr("绑定网卡", "Bind NIC"));
  addTooltip(g_setTabSecurity, g_netIfaceCombo, osyn::ui::tooltipNetworkInterface());
  setTextUtf8(g_backendLbl, tr("输入捕获后端", "Input Backend"));
  g_syncingUI = true;
  SendMessageW(g_backend, CB_RESETCONTENT, 0, 0);
  SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("真实键鼠 (默认)", "Real Keyboard & Mouse (Default)").c_str()));
  SendMessageW(g_backend, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wTr("虚拟测试 (Null)", "Null Test (No Real Input)").c_str()));
  SendMessageW(g_backend, CB_SETCURSEL, g_cfg.backend == osyn::Backend::Null ? 1 : 0, 0);
  g_syncingUI = false;
  setTextUtf8(g_cfgPathCaption, tr("配置文件路径", "Config File"));
  setTextUtf8(g_cfgPathValue, g_configPathUtf8);

  // Logs
  setTextUtf8(g_logLevelLbl, tr("日志级别", "Log Level"));
  setTextUtf8(g_exportLogBtn, tr("导出日志...", "Export..."));
  setTextUtf8(g_copyLogBtn, tr("复制全部", "Copy All"));
  setTextUtf8(g_clearLogBtn, tr("清空", "Clear"));

  // Help
  setTextUtf8(g_helpVerLbl, "OpenSynergy 0.0.6");
  setTextUtf8(g_helpSubLbl, osyn::ui::appSubtitle());
  setTextUtf8(g_helpShortTitle, tr("主机端全局快捷键", "Host Global Hotkeys"));
  setTextUtf8(g_helpShortLbl, osyn::ui::localizedShortcutsGuide());
  if (g_helpEdit) {
    std::wstring full = toCrLf(utf8ToWide(osyn::ui::localizedFullHelpBody())) +
                        L"\r\n\r\n" + wTr("配置文件：", "Config: ") + utf8ToWide(g_configPathUtf8);
    SetWindowTextW(g_helpEdit, full.c_str());
  }

  refreshAllViews();
  if (g_engine) updateStatusDisplay();
  else refreshServiceStatus(true);
  if (mainHwnd) relayoutMain(mainHwnd);
}

void setLanguagePreference(const std::string& pref) {
  std::string norm = osyn::i18n::normalizeLangPref(pref);
  g_cfg.language = norm;
  osyn::i18n::setLangFromConfig(norm);
  applyLocalizedTexts();

  applyFormToModel();
  sanitizeConfigBeforeSaveOrStart();
  if (g_engine) g_cfg.trustedPeers = g_engine->trustedPeersSnapshot();
  std::string err;
  if (osyn::saveConfig(g_configPathUtf8, g_cfg, err)) markConfigDirty(false);
  appendLog(std::string(tr("界面语言已切换为：", "UI language switched to: ")) +
            osyn::i18n::langPrefDisplayName(norm));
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

void placeSelected(osyn::Direction d) {
  if (osyn::ui::placeClientRelativeToHost(g_cfg.screens, g_selectedIndex, d)) {
    if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
    markConfigDirty(true);
    updateScreensAndDevicesState();
  }
}

// ============================================================================
//  Responsive Cross-Platform Layout Engine (mirrors macos_gui.mm geometry!)
// ============================================================================
void relayoutMain(HWND hwnd) {
  RECT rc{}; GetClientRect(hwnd, &rc);
  int W = std::max(S(820), int(rc.right - rc.left));
  int H = std::max(S(540), int(rc.bottom - rc.top));
  int sideW = S(208);

  MoveWindow(g_sidebar, 0, 0, sideW, H, TRUE);

  int cx = sideW;
  int cW = std::max(S(540), W - cx);
  int headerH = S(64);
  int pad = S(20);

  // Header bar controls
  int startW = S(112), saveW = S(92), dirtyW = g_configDirty ? S(76) : 0;
  MoveWindow(g_startBtn, cx + cW - pad - startW, S(17), startW, S(30), TRUE);
  MoveWindow(g_saveBtn, cx + cW - pad - startW - S(8) - saveW, S(18), saveW, S(28), TRUE);
  ShowWindow(g_dirtyLbl, g_configDirty ? SW_SHOW : SW_HIDE);
  MoveWindow(g_dirtyLbl, cx + cW - pad - startW - S(8) - saveW - S(6) - dirtyW, S(24), dirtyW, S(18), TRUE);
  int titleW = std::max(S(180), cW - pad * 2 - startW - saveW - (g_configDirty ? dirtyW + S(10) : 0) - S(20));
  MoveWindow(g_pageTitle, cx + pad, S(12), titleW, S(24), TRUE);
  MoveWindow(g_pageSubtitle, cx + pad, S(37), titleW, S(18), TRUE);

  // Banners
  int y = headerH + S(12);
  int innerW = cW - pad * 2;

  ShowWindow(g_approveBanner, g_showApproveBanner ? SW_SHOW : SW_HIDE);
  if (g_showApproveBanner) {
    int bh = S(42);
    MoveWindow(g_approveBanner, cx + pad, y, innerW, bh, TRUE);
    int rejW = S(68), allowW = S(106);
    MoveWindow(g_approveRejectBtn, innerW - S(10) - rejW, S(8), rejW, S(26), TRUE);
    MoveWindow(g_approveAllowBtn, innerW - S(10) - rejW - S(8) - allowW, S(8), allowW, S(26), TRUE);
    MoveWindow(g_approveLbl, S(12), S(12), std::max(S(120), innerW - S(34) - rejW - allowW), S(18), TRUE);
    y += bh + S(10);
  }

  ShowWindow(g_clipBanner, g_showClipBanner ? SW_SHOW : SW_HIDE);
  if (g_showClipBanner) {
    int bh = S(38);
    MoveWindow(g_clipBanner, cx + pad, y, innerW, bh, TRUE);
    int actW = S(88);
    MoveWindow(g_clipActBtn, innerW - S(10) - actW, S(7), actW, S(24), TRUE);
    MoveWindow(g_clipLbl, S(12), S(10), std::max(S(120), innerW - S(30) - actW), S(18), TRUE);
    y += bh + S(10);
  }

  int stageX = cx + pad, stageY = y;
  int sW = innerW, sH = std::max(S(240), H - y - S(14));

  // ---- Page 0: Overview ----
  MoveWindow(g_pageOverview, stageX, stageY, sW, sH, TRUE);
  {
    g_visOverview.cards.clear();
    g_visOverview.lines.clear();
    int py = 0;

    // Card 1: Status & Mode
    int c1H = S(108);
    g_visOverview.cards.push_back({{0, py, sW, py + c1H}, kColCardBg, kColCardBorder, true});
    g_visOverview.hasStatusDot = true;
    g_visOverview.statusDotRect = {S(18), py + S(16), S(28), py + S(26)};
    int retW = S(92);
    bool showRet = (g_engine && g_cfg.role == osyn::Role::Server && !g_activeScreen.empty());
    MoveWindow(g_ovReturnHostBtn, sW - S(16) - retW, py + S(10), retW, S(26), TRUE);
    MoveWindow(g_ovStatusLbl, S(36), py + S(13), std::max(S(180), sW - S(52) - (showRet ? retW + S(10) : 0)), S(20), TRUE);
    MoveWindow(g_ovRoleCaption, S(16), py + S(48), S(74), S(18), TRUE);
    MoveWindow(g_roleSegment, S(94), py + S(42), S(276), S(28), TRUE);
    MoveWindow(g_roleDesc, S(16), py + S(78), sW - S(32), S(20), TRUE);
    py += c1H + S(10);

    // Card 2: Network & Connection
    bool isCli = (g_cfg.role == osyn::Role::Client);
    int c2H = isCli ? S(204) : S(192);
    g_visOverview.cards.push_back({{0, py, sW, py + c2H}, kColCardBg, kColCardBorder, true});
    MoveWindow(g_ovNetTitle, S(16), py + S(10), sW - S(32), S(20), TRUE);
    int ry1 = py + S(36);
    MoveWindow(g_nameLbl, S(16), ry1 + S(3), S(62), S(18), TRUE);
    int nameW = std::min(S(190), std::max(S(120), int(sW * 0.28)));
    MoveWindow(g_name, S(80), ry1, nameW, S(24), TRUE);
    int px = S(80) + nameW + S(14);
    MoveWindow(g_portLbl, px, ry1 + S(3), S(38), S(18), TRUE);
    MoveWindow(g_port, px + S(40), ry1, S(66), S(24), TRUE);
    int bindX = px + S(40) + S(66) + S(14);
    MoveWindow(g_ovBindSummary, bindX, ry1 + S(3), std::max(S(100), sW - S(16) - bindX), S(18), TRUE);

    int ry2 = py + S(68);
    int refW = S(54), cpW = S(54);
    MoveWindow(g_refreshIpBtn, sW - S(16) - refW, ry2, refW, S(24), TRUE);
    MoveWindow(g_copyIpBtn, sW - S(16) - refW - S(6) - cpW, ry2, cpW, S(24), TRUE);
    MoveWindow(g_ipLbl, S(16), ry2 + S(3), S(62), S(18), TRUE);
    MoveWindow(g_ipCombo, S(80), ry2, std::max(S(160), sW - S(16) - refW - S(6) - cpW - S(8) - S(80)), S(220), TRUE);

    g_visOverview.lines.push_back({S(16), py + S(102), sW - S(16), py + S(102), kColDivider, true});
    int sy = py + S(112);
    if (!isCli) {
      MoveWindow(g_ovHostStats, S(16), sy, sW - S(32), S(18), TRUE);
      MoveWindow(g_ovHostSec, S(16), sy + S(22), sW - S(32), S(18), TRUE);
      MoveWindow(g_ovGoScreensBtn, S(16), sy + S(46), S(206), S(26), TRUE);
      MoveWindow(g_ovGoSecBtn, S(230), sy + S(46), S(174), S(26), TRUE);
    } else {
      MoveWindow(g_serverLbl, S(16), sy + S(3), S(62), S(18), TRUE);
      MoveWindow(g_serverHost, S(80), sy, S(216), S(24), TRUE);
      MoveWindow(g_cliConn, S(308), sy + S(3), std::max(S(120), sW - S(324)), S(18), TRUE);
      int dy = sy + S(32);
      int uW = S(58), scW = S(58);
      MoveWindow(g_discLbl, S(16), dy + S(3), S(74), S(18), TRUE);
      MoveWindow(g_discUseBtn, sW - S(16) - uW, dy, uW, S(24), TRUE);
      MoveWindow(g_discScanBtn, sW - S(16) - uW - S(6) - scW, dy, scW, S(24), TRUE);
      MoveWindow(g_discCombo, S(92), dy, std::max(S(140), sW - S(92) - S(16) - uW - scW - S(14)), S(160), TRUE);
      MoveWindow(g_ovClientSec, S(16), dy + S(32), sW - S(32), S(18), TRUE);
    }
    py += c2H + S(10);

    // Card 3: Quick Controls & System
    int c3H = S(112);
    g_visOverview.cards.push_back({{0, py, sW, py + c3H}, kColCardBg, kColCardBorder, true});
    MoveWindow(g_ovQuickTitle, S(16), py + S(10), sW - S(32), S(20), TRUE);
    int moreW = S(86);
    MoveWindow(g_ovClipMoreBtn, sW - S(16) - moreW, py + S(33), moreW, S(24), TRUE);
    MoveWindow(g_ovClipCheck, S(16), py + S(36), S(200), S(20), TRUE);
    MoveWindow(g_ovClipSummary, S(220), py + S(38), std::max(S(90), sW - S(220) - S(16) - moreW - S(10)), S(18), TRUE);
    g_visOverview.lines.push_back({S(16), py + S(65), sW - S(16), py + S(65), kColDivider, true});
    MoveWindow(g_ovLangLbl, S(16), py + S(78), S(132), S(18), TRUE);
    MoveWindow(g_ovLangCombo, S(152), py + S(74), S(166), S(120), TRUE);
    int svcBtnW = S(88);
    MoveWindow(g_ovSvcBtn, sW - S(16) - svcBtnW, py + S(75), svcBtnW, S(24), TRUE);
    int svcAreaX = std::max(S(338), sW - S(16) - svcBtnW - S(176));
    MoveWindow(g_ovSvcCaption, svcAreaX, py + S(78), S(74), S(18), TRUE);
    MoveWindow(g_ovSvcStatus, svcAreaX + S(76), py + S(78), std::max(S(60), sW - S(16) - svcBtnW - S(8) - (svcAreaX + S(76))), S(18), TRUE);
  }

  // ---- Page 1: Screens & Devices ----
  MoveWindow(g_pageScreens, stageX, stageY, sW, sH, TRUE);
  {
    g_visScreens.cards.clear();
    g_visScreens.lines.clear();
    int py = 0;
    if (g_cfg.role == osyn::Role::Client) {
      int nh = S(38);
      g_visScreens.cards.push_back({{0, py, sW, py + nh}, kColBannerBlueBg, kColBannerBlueBd, true});
      int btnW = S(124);
      MoveWindow(g_switchHostQuickBtn, sW - S(10) - btnW, py + S(6), btnW, S(25), TRUE);
      MoveWindow(g_clientNoticeLbl, S(12), py + S(10), std::max(S(120), sW - S(150)), S(18), TRUE);
      py += nh + S(10);
    }

    int remH = std::max(S(360), sH - py);
    int canvasCardH = std::max(S(210), int(remH * 0.54));
    int devCardH = std::max(S(170), remH - canvasCardH - S(10));

    g_visScreens.cards.push_back({{0, py, sW, py + canvasCardH}, kColCardBg, kColCardBorder, true});
    {
      int qW = S(62), qGap = S(5);
      int qTotal = qW * 4 + qGap * 3;
      int qx = sW - S(12) - qTotal;
      MoveWindow(g_placeLeftBtn, qx, py + S(8), qW, S(24), TRUE);
      MoveWindow(g_placeRightBtn, qx + (qW + qGap), py + S(8), qW, S(24), TRUE);
      MoveWindow(g_placeTopBtn, qx + (qW + qGap) * 2, py + S(8), qW, S(24), TRUE);
      MoveWindow(g_placeBottomBtn, qx + (qW + qGap) * 3, py + S(8), qW, S(24), TRUE);
      MoveWindow(g_quickLbl, qx - S(76), py + S(11), S(74), S(18), TRUE);
      MoveWindow(g_layoutSummary, S(14), py + S(11), std::max(S(140), qx - S(92)), S(18), TRUE);

      int cvY = py + S(38), hintH = S(18);
      int cvH = std::max(S(130), canvasCardH - S(38) - hintH - S(14));
      MoveWindow(g_layoutCanvas, S(12), cvY, sW - S(24), cvH, TRUE);
      MoveWindow(g_layoutHint, S(14), cvY + cvH + S(5), sW - S(28), hintH, TRUE);
    }
    py += canvasCardH + S(10);

    g_visScreens.cards.push_back({{0, py, sW, py + devCardH}, kColCardBg, kColCardBorder, true});
    {
      MoveWindow(g_devicesTitle, S(14), py + S(12), S(124), S(18), TRUE);
      int remW = S(78), addW = S(94);
      MoveWindow(g_removeBtn, sW - S(12) - remW, py + S(9), remW, S(24), TRUE);
      MoveWindow(g_addBtn, sW - S(12) - remW - S(6) - addW, py + S(9), addW, S(24), TRUE);
      int availF = std::max(S(140), sW - S(12) - remW - S(6) - addW - S(10) - S(142));
      int nW = int(availF * 0.52), iW = availF - nW - S(6);
      MoveWindow(g_newName, S(142), py + S(10), nW, S(22), TRUE);
      MoveWindow(g_newIp, S(142) + nW + S(6), py + S(10), iW, S(22), TRUE);

      int optBarH = S(54), tblY = py + S(40);
      int tblH = std::max(S(64), devCardH - S(40) - optBarH - S(8));
      MoveWindow(g_machList, S(12), tblY, sW - S(24), tblH, TRUE);

      int oy = tblY + tblH + S(6);
      g_visScreens.lines.push_back({S(12), oy, sW - S(12), oy, kColDivider, true});
      MoveWindow(g_machOptTitle, S(14), oy + S(6), sW - S(28), S(16), TRUE);
      int cy = oy + S(26);
      MoveWindow(g_optSwap, S(14), cy, S(150), S(20), TRUE);
      MoveWindow(g_optInvV, S(170), cy, S(116), S(20), TRUE);
      MoveWindow(g_optInvH, S(292), cy, S(116), S(20), TRUE);
      MoveWindow(g_optScaleLbl, S(418), cy + S(2), S(56), S(18), TRUE);
      MoveWindow(g_optScaleCombo, S(478), cy - S(2), S(82), S(120), TRUE);
    }
  }

  // ---- Page 2: Settings ----
  MoveWindow(g_pageSettings, stageX, stageY, sW, sH, TRUE);
  {
    int tabH = S(30);
    int segW = std::min(sW, S(460));
    MoveWindow(g_settingsTabSeg, 0, 0, segW, tabH, TRUE);
    int ty0 = tabH + S(14);
    int tabAreaH = std::max(S(260), sH - ty0);
    MoveWindow(g_setTabGeneral, 0, ty0, sW, tabAreaH, TRUE);
    MoveWindow(g_setTabInput, 0, ty0, sW, tabAreaH, TRUE);
    MoveWindow(g_setTabSecurity, 0, ty0, sW, tabAreaH, TRUE);

    // Tab 0: General & System
    {
      g_visSetGen.cards.clear();
      int ty = 0;
      int c1H = S(118);
      g_visSetGen.cards.push_back({{0, ty, sW, ty + c1H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setStartupTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkAutoStart, S(16), ty + S(38), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkLaunchLogin, S(16), ty + S(63), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkCloseTray, S(16), ty + S(88), sW - S(32), S(20), TRUE);
      ty += c1H + S(12);

      int c2H = S(80);
      g_visSetGen.cards.push_back({{0, ty, sW, ty + c2H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setLangTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_cfgLangLbl, S(16), ty + S(43), S(132), S(18), TRUE);
      MoveWindow(g_cfgLangCombo, S(152), ty + S(39), S(184), S(120), TRUE);
      MoveWindow(g_cfgLangHint, S(346), ty + S(43), std::max(S(120), sW - S(362)), S(18), TRUE);
      ty += c2H + S(12);

      int c3H = S(116);
      g_visSetGen.cards.push_back({{0, ty, sW, ty + c3H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setSvcTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkUseWinSvc, S(16), ty + S(38), sW - S(32), S(20), TRUE);
      int unW = S(86), svcW = S(116);
      MoveWindow(g_cfgSvcUninstBtn, sW - S(16) - unW, ty + S(72), unW, S(26), TRUE);
      MoveWindow(g_cfgSvcBtn, sW - S(16) - unW - S(8) - svcW, ty + S(72), svcW, S(26), TRUE);
      MoveWindow(g_cfgSvcStatus, S(16), ty + S(76), std::max(S(140), sW - S(42) - unW - svcW), S(18), TRUE);
    }

    // Tab 1: Input & Clipboard
    {
      g_visSetInp.cards.clear();
      int ty = 0;
      int c1H = S(142);
      g_visSetInp.cards.push_back({{0, ty, sW, ty + c1H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setClipTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_clipSync, S(16), ty + S(38), S(224), S(20), TRUE);
      MoveWindow(g_clipMaxLbl, S(254), ty + S(40), S(98), S(18), TRUE);
      MoveWindow(g_clipMaxEdit, S(356), ty + S(37), S(64), S(23), TRUE);
      MoveWindow(g_clipTypesLbl, S(16), ty + S(70), S(92), S(18), TRUE);
      MoveWindow(g_chkClipText, S(112), ty + S(69), S(68), S(20), TRUE);
      MoveWindow(g_chkClipImg, S(184), ty + S(69), S(70), S(20), TRUE);
      MoveWindow(g_chkClipFile, S(258), ty + S(69), S(70), S(20), TRUE);
      MoveWindow(g_chkClipLazy, S(338), ty + S(69), std::max(S(160), sW - S(354)), S(20), TRUE);
      MoveWindow(g_chkDragDrop, S(16), ty + S(102), sW - S(32), S(20), TRUE);
      ty += c1H + S(12);

      int c2H = S(108);
      g_visSetInp.cards.push_back({{0, ty, sW, ty + c2H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setEdgeTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_dcLbl, S(16), ty + S(42), S(106), S(18), TRUE);
      MoveWindow(g_dcEdit, S(126), ty + S(39), S(62), S(23), TRUE);
      MoveWindow(g_delayLbl, S(212), ty + S(42), S(112), S(18), TRUE);
      MoveWindow(g_delayEdit, S(328), ty + S(39), S(66), S(23), TRUE);
      MoveWindow(g_chkReqMod, S(16), ty + S(74), S(250), S(20), TRUE);
      MoveWindow(g_chkDoubleTap, S(274), ty + S(74), std::max(S(180), sW - S(290)), S(20), TRUE);
      ty += c2H + S(12);

      int c3H = S(100);
      g_visSetInp.cards.push_back({{0, ty, sW, ty + c3H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setErgoTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkHotkeys, S(16), ty + S(38), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkWake, S(16), ty + S(65), S(250), S(20), TRUE);
      MoveWindow(g_chkCue, S(274), ty + S(65), std::max(S(180), sW - S(290)), S(20), TRUE);
    }

    // Tab 2: Security & Advanced
    {
      g_visSetSec.cards.clear();
      int ty = 0;
      int c1H = S(172);
      g_visSetSec.cards.push_back({{0, ty, sW, ty + c1H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setSecTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_setSecLockHint, S(16), ty + S(33), sW - S(32), S(16), TRUE);
      MoveWindow(g_chkEncrypt, S(16), ty + S(55), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkReqPair, S(16), ty + S(80), sW - S(32), S(20), TRUE);
      MoveWindow(g_pinLbl, S(16), ty + S(110), S(92), S(18), TRUE);
      MoveWindow(g_pinEdit, S(112), ty + S(107), S(240), S(23), TRUE);
      MoveWindow(g_fpCaption, S(16), ty + S(142), S(92), S(18), TRUE);
      MoveWindow(g_fpValue, S(112), ty + S(142), std::max(S(160), sW - S(128)), S(18), TRUE);
      ty += c1H + S(12);

      int c2H = S(162);
      g_visSetSec.cards.push_back({{0, ty, sW, ty + c2H}, kColCardBg, kColCardBorder, true});
      MoveWindow(g_setAdvTitle, S(16), ty + S(12), sW - S(32), S(20), TRUE);
      MoveWindow(g_chkDiscovery, S(16), ty + S(38), sW - S(32), S(20), TRUE);
      MoveWindow(g_netIfaceLbl, S(16), ty + S(69), S(96), S(18), TRUE);
      MoveWindow(g_netIfaceCombo, S(116), ty + S(65), std::max(S(240), sW - S(132)), S(220), TRUE);
      MoveWindow(g_backendLbl, S(16), ty + S(102), S(96), S(18), TRUE);
      MoveWindow(g_backend, S(116), ty + S(98), S(246), S(110), TRUE);
      MoveWindow(g_cfgPathCaption, S(16), ty + S(132), S(96), S(18), TRUE);
      MoveWindow(g_cfgPathValue, S(116), ty + S(132), std::max(S(160), sW - S(132)), S(18), TRUE);
    }
  }

  // ---- Page 3: Logs ----
  MoveWindow(g_pageLogs, stageX, stageY, sW, sH, TRUE);
  {
    g_visLogs.cards.clear();
    g_visLogs.cards.push_back({{0, 0, sW, sH}, kColCardBg, kColCardBorder, true});
    int clrW = S(64), cpW = S(78), expW = S(86);
    MoveWindow(g_clearLogBtn, sW - S(12) - clrW, S(10), clrW, S(24), TRUE);
    MoveWindow(g_copyLogBtn, sW - S(12) - clrW - S(6) - cpW, S(10), cpW, S(24), TRUE);
    MoveWindow(g_exportLogBtn, sW - S(12) - clrW - S(6) - cpW - S(6) - expW, S(10), expW, S(24), TRUE);
    MoveWindow(g_logLevelLbl, S(14), S(13), S(64), S(18), TRUE);
    MoveWindow(g_logLevel, S(82), S(10), S(86), S(90), TRUE);
    MoveWindow(g_log, S(12), S(42), sW - S(24), std::max(S(100), sH - S(54)), TRUE);
  }

  // ---- Page 4: Help & Guide ----
  MoveWindow(g_pageHelp, stageX, stageY, sW, sH, TRUE);
  {
    g_visHelp.cards.clear();
    int topH = S(96);
    g_visHelp.cards.push_back({{0, 0, sW, topH}, kColCardBg, kColCardBorder, true});
    MoveWindow(g_helpVerLbl, S(16), S(12), S(200), S(20), TRUE);
    MoveWindow(g_helpSubLbl, S(16), S(34), sW - S(32), S(18), TRUE);
    MoveWindow(g_helpShortTitle, S(16), S(56), S(140), S(16), TRUE);
    MoveWindow(g_helpShortLbl, S(16), S(73), sW - S(32), S(18), TRUE);

    int bodyY = topH + S(12);
    int bodyH = std::max(S(160), sH - bodyY);
    g_visHelp.cards.push_back({{0, bodyY, sW, bodyY + bodyH}, kColCardBg, kColCardBorder, true});
    MoveWindow(g_helpEdit, S(12), bodyY + S(12), sW - S(24), std::max(S(100), bodyH - S(24)), TRUE);
  }

  RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

// ---- Main Window Procedure ----
HWND mkPageContainer(HWND parent, PageVisualSpec* spec, bool visible) {
  HWND h = CreateWindowExW(0, L"OpenSynergyPage", L"",
                           WS_CHILD | WS_CLIPCHILDREN | (visible ? WS_VISIBLE : 0),
                           0, 0, 100, 100, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
  SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(spec));
  return h;
}

LRESULT CALLBACK mainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE: {
      g_main.store(hwnd, std::memory_order_release);
      g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
      HINSTANCE hInst = GetModuleHandleW(nullptr);

      g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, hInst, nullptr);
      if (g_tooltip) {
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, S(360));
        SendMessageW(g_tooltip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);
      }

      // Sidebar & Header Chrome
      g_sidebar = CreateWindowExW(0, L"OpenSynergySidebar", L"", WS_CHILD | WS_VISIBLE,
                                  0, 0, S(208), S(600), hwnd, nullptr, hInst, nullptr);
      g_pageTitle = mkLabel(hwnd, "", g_titleFont);
      g_pageSubtitle = mkLabel(hwnd, "", g_smallFont);
      g_dirtyLbl = mkLabel(hwnd, "", g_smallFont, SS_RIGHT);
      g_saveBtn = mkButton(hwnd, kIdSave, "");
      g_startBtn = CreateWindowExW(0, L"OpenSynergyAccentBtn", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                   0, 0, S(112), S(30), hwnd, reinterpret_cast<HMENU>(INT_PTR(kIdStart)), hInst, nullptr);

      // Contextual Banners
      g_approveBanner = CreateWindowExW(0, L"OpenSynergyBanner", L"", WS_CHILD | WS_CLIPCHILDREN,
                                        0, 0, 400, 42, hwnd, nullptr, hInst, nullptr);
      g_approveLbl = mkLabel(g_approveBanner, "", g_boldFont);
      g_approveAllowBtn = mkButton(g_approveBanner, kIdApproveAllow, "");
      g_approveRejectBtn = mkButton(g_approveBanner, kIdApproveReject, "");

      g_clipBanner = CreateWindowExW(0, L"OpenSynergyBanner", L"", WS_CHILD | WS_CLIPCHILDREN,
                                     0, 0, 400, 38, hwnd, nullptr, hInst, nullptr);
      g_clipLbl = mkLabel(g_clipBanner, "", g_smallFont);
      g_clipActBtn = mkButton(g_clipBanner, kIdClipAct, "");

      // Page 0: Overview
      g_pageOverview = mkPageContainer(hwnd, &g_visOverview, true);
      g_ovStatusLbl = mkLabel(g_pageOverview, "", g_headingFont);
      g_ovReturnHostBtn = mkButton(g_pageOverview, kIdReturnHost, "");
      ShowWindow(g_ovReturnHostBtn, SW_HIDE);
      g_ovRoleCaption = mkLabel(g_pageOverview, "");
      g_roleSegment = CreateWindowExW(0, L"OpenSynergySegment", L"", WS_CHILD | WS_VISIBLE,
                                      0, 0, S(276), S(28), g_pageOverview, reinterpret_cast<HMENU>(INT_PTR(kIdRoleSegment)), hInst, nullptr);
      g_roleDesc = mkLabel(g_pageOverview, "", g_smallFont);

      g_ovNetTitle = mkLabel(g_pageOverview, "", g_boldFont);
      g_nameLbl = mkLabel(g_pageOverview, "");
      g_name = mkEdit(g_pageOverview, kIdName, ""); setCueBanner(g_name, "WinPC");
      g_portLbl = mkLabel(g_pageOverview, "");
      g_port = mkEdit(g_pageOverview, kIdPort, "24800");
      g_ovBindSummary = mkLabel(g_pageOverview, "", g_smallFont, SS_RIGHT);
      g_ipLbl = mkLabel(g_pageOverview, "");
      g_ipCombo = mkCombo(g_pageOverview, kIdIpCombo, g_monoFont);
      g_copyIpBtn = mkButton(g_pageOverview, kIdCopyIp, "");
      g_refreshIpBtn = mkButton(g_pageOverview, kIdRefreshIp, "");

      g_ovHostStats = mkLabel(g_pageOverview, "");
      g_ovHostSec = mkLabel(g_pageOverview, "", g_smallFont);
      g_ovGoScreensBtn = mkButton(g_pageOverview, kIdOvGoScreens, "");
      g_ovGoSecBtn = mkButton(g_pageOverview, kIdOvGoSec, "");

      g_serverLbl = mkLabel(g_pageOverview, "");
      g_serverHost = mkEdit(g_pageOverview, kIdServerHost, "127.0.0.1"); setCueBanner(g_serverHost, "192.168.1.20 (or ip1, ip2)");
      g_cliConn = mkLabel(g_pageOverview, "", g_smallFont);
      g_discLbl = mkLabel(g_pageOverview, "");
      g_discCombo = mkCombo(g_pageOverview, kIdDiscCombo);
      g_discScanBtn = mkButton(g_pageOverview, kIdDiscScan, "");
      g_discUseBtn = mkButton(g_pageOverview, kIdDiscUse, "");
      g_ovClientSec = mkLabel(g_pageOverview, "", g_smallFont);

      g_ovQuickTitle = mkLabel(g_pageOverview, "", g_boldFont);
      g_ovClipCheck = mkCheck(g_pageOverview, kIdOvClipCheck, "");
      g_ovClipSummary = mkLabel(g_pageOverview, "", g_smallFont);
      g_ovClipMoreBtn = mkButton(g_pageOverview, kIdOvClipMore, "");
      g_ovLangLbl = mkLabel(g_pageOverview, "");
      g_ovLangCombo = mkCombo(g_pageOverview, kIdOvLang);
      g_ovSvcCaption = mkLabel(g_pageOverview, "");
      g_ovSvcStatus = mkLabel(g_pageOverview, "", g_boldFont);
      g_ovSvcBtn = mkButton(g_pageOverview, kIdOvSvcBtn, "");

      // Page 1: Screens & Devices
      g_pageScreens = mkPageContainer(hwnd, &g_visScreens, false);
      g_clientNoticeLbl = mkLabel(g_pageScreens, "", g_smallFont);
      g_switchHostQuickBtn = mkButton(g_pageScreens, kIdSwitchHostQuick, "");
      g_layoutSummary = mkLabel(g_pageScreens, "", g_boldFont);
      g_quickLbl = mkLabel(g_pageScreens, "", g_smallFont, SS_RIGHT);
      g_placeLeftBtn = mkButton(g_pageScreens, kIdPlaceLeft, "");
      g_placeRightBtn = mkButton(g_pageScreens, kIdPlaceRight, "");
      g_placeTopBtn = mkButton(g_pageScreens, kIdPlaceTop, "");
      g_placeBottomBtn = mkButton(g_pageScreens, kIdPlaceBottom, "");
      g_layoutCanvas = CreateWindowExW(0, L"OpenSynergyLayout", L"", WS_CHILD | WS_VISIBLE,
                                       0, 0, 400, 220, g_pageScreens, nullptr, hInst, nullptr);
      g_layoutHint = mkLabel(g_pageScreens, "", g_smallFont);

      g_devicesTitle = mkLabel(g_pageScreens, "", g_boldFont);
      g_newName = mkEdit(g_pageScreens, kIdNewName, "");
      g_newIp = mkEdit(g_pageScreens, kIdNewIp, "");
      g_addBtn = mkButton(g_pageScreens, kIdAdd, "");
      g_removeBtn = mkButton(g_pageScreens, kIdRemove, "");

      g_machList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                   0, 0, 500, 120, g_pageScreens, reinterpret_cast<HMENU>(INT_PTR(kIdMachList)), nullptr, nullptr);
      applyFont(g_machList, g_uiFont);
      ListView_SetExtendedListViewStyle(g_machList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
      auto addCol = [&](int idx, int w) {
        LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<LPWSTR>(L""); col.cx = S(w); col.iSubItem = idx;
        ListView_InsertColumn(g_machList, idx, &col);
      };
      addCol(0, 130); addCol(1, 135); addCol(2, 125); addCol(3, 145); addCol(4, 100);

      g_machOptTitle = mkLabel(g_pageScreens, "", g_smallFont);
      g_optSwap = mkCheck(g_pageScreens, kIdOptSwap, "");
      g_optInvV = mkCheck(g_pageScreens, kIdOptInvV, "");
      g_optInvH = mkCheck(g_pageScreens, kIdOptInvH, "");
      g_optScaleLbl = mkLabel(g_pageScreens, "", g_smallFont);
      g_optScaleCombo = mkCombo(g_pageScreens, kIdOptScale, g_smallFont);
      const wchar_t* scales[] = {L"0.50x", L"0.75x", L"1.00x", L"1.25x", L"1.50x", L"2.00x"};
      for (auto* sc : scales) SendMessageW(g_optScaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(sc));

      // Page 2: Settings (Tabbed)
      g_pageSettings = mkPageContainer(hwnd, nullptr, false);
      g_settingsTabSeg = CreateWindowExW(0, L"OpenSynergySegment", L"", WS_CHILD | WS_VISIBLE,
                                         0, 0, S(460), S(30), g_pageSettings, reinterpret_cast<HMENU>(INT_PTR(kIdSettingsTabSeg)), hInst, nullptr);

      g_setTabGeneral = mkPageContainer(g_pageSettings, &g_visSetGen, true);
      g_setStartupTitle = mkLabel(g_setTabGeneral, "", g_boldFont);
      g_chkAutoStart = mkCheck(g_setTabGeneral, kIdAutoStart, "");
      g_chkLaunchLogin = mkCheck(g_setTabGeneral, kIdLaunchLogin, "");
      g_chkCloseTray = mkCheck(g_setTabGeneral, kIdCloseTray, "");
      g_setLangTitle = mkLabel(g_setTabGeneral, "", g_boldFont);
      g_cfgLangLbl = mkLabel(g_setTabGeneral, "");
      g_cfgLangCombo = mkCombo(g_setTabGeneral, kIdCfgLang);
      g_cfgLangHint = mkLabel(g_setTabGeneral, "", g_smallFont);
      g_setSvcTitle = mkLabel(g_setTabGeneral, "", g_boldFont);
      g_chkUseWinSvc = mkCheck(g_setTabGeneral, kIdUseWinSvc, "");
      g_cfgSvcStatus = mkLabel(g_setTabGeneral, "", g_smallFont);
      g_cfgSvcBtn = mkButton(g_setTabGeneral, kIdCfgSvc, "", osyn::ui::tooltipLockScreenService());
      g_cfgSvcUninstBtn = mkButton(g_setTabGeneral, kIdCfgSvcUninst, "");

      g_setTabInput = mkPageContainer(g_pageSettings, &g_visSetInp, false);
      g_setClipTitle = mkLabel(g_setTabInput, "", g_boldFont);
      g_clipSync = mkCheck(g_setTabInput, kIdClipSync, "");
      g_clipMaxLbl = mkLabel(g_setTabInput, "");
      g_clipMaxEdit = mkEdit(g_setTabInput, kIdClipMax, "100");
      g_clipTypesLbl = mkLabel(g_setTabInput, "");
      g_chkClipText = mkCheck(g_setTabInput, kIdClipText, "");
      g_chkClipImg = mkCheck(g_setTabInput, kIdClipImg, "");
      g_chkClipFile = mkCheck(g_setTabInput, kIdClipFile, "");
      g_chkClipLazy = mkCheck(g_setTabInput, kIdClipLazy, "");
      g_chkDragDrop = mkCheck(g_setTabInput, kIdDragDrop, "");
      g_setEdgeTitle = mkLabel(g_setTabInput, "", g_boldFont);
      g_dcLbl = mkLabel(g_setTabInput, "");
      g_dcEdit = mkEdit(g_setTabInput, kIdDeadCorner, "32");
      g_delayLbl = mkLabel(g_setTabInput, "");
      g_delayEdit = mkEdit(g_setTabInput, kIdDelay, "0");
      g_chkReqMod = mkCheck(g_setTabInput, kIdReqMod, "");
      g_chkDoubleTap = mkCheck(g_setTabInput, kIdDoubleTap, "");
      g_setErgoTitle = mkLabel(g_setTabInput, "", g_boldFont);
      g_chkHotkeys = mkCheck(g_setTabInput, kIdHotkeys, "");
      g_chkWake = mkCheck(g_setTabInput, kIdWake, "");
      g_chkCue = mkCheck(g_setTabInput, kIdCue, "");

      g_setTabSecurity = mkPageContainer(g_pageSettings, &g_visSetSec, false);
      g_setSecTitle = mkLabel(g_setTabSecurity, "", g_boldFont);
      g_setSecLockHint = mkLabel(g_setTabSecurity, "", g_smallFont);
      g_chkEncrypt = mkCheck(g_setTabSecurity, kIdEncrypt, "");
      g_chkReqPair = mkCheck(g_setTabSecurity, kIdReqPair, "");
      g_pinLbl = mkLabel(g_setTabSecurity, "");
      g_pinEdit = mkEdit(g_setTabSecurity, kIdPin, "");
      g_fpCaption = mkLabel(g_setTabSecurity, "");
      g_fpValue = mkLabel(g_setTabSecurity, "", g_monoFont);
      g_setAdvTitle = mkLabel(g_setTabSecurity, "", g_boldFont);
      g_chkDiscovery = mkCheck(g_setTabSecurity, kIdDiscovery, "");
      g_netIfaceLbl = mkLabel(g_setTabSecurity, "");
      g_netIfaceCombo = mkCombo(g_setTabSecurity, kIdNetIfaceCombo);
      g_backendLbl = mkLabel(g_setTabSecurity, "");
      g_backend = mkCombo(g_setTabSecurity, kIdBackend);
      g_cfgPathCaption = mkLabel(g_setTabSecurity, "");
      g_cfgPathValue = mkLabel(g_setTabSecurity, "", g_monoFont);

      // Page 3: Logs
      g_pageLogs = mkPageContainer(hwnd, &g_visLogs, false);
      g_logLevelLbl = mkLabel(g_pageLogs, "");
      g_logLevel = mkCombo(g_pageLogs, kIdLogLevel, g_smallFont);
      SendMessageW(g_logLevel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Debug"));
      SendMessageW(g_logLevel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Info"));
      SendMessageW(g_logLevel, CB_SETCURSEL, 1, 0);
      g_exportLogBtn = mkButton(g_pageLogs, kIdExportLog, "");
      g_copyLogBtn = mkButton(g_pageLogs, kIdCopyLog, "");
      g_clearLogBtn = mkButton(g_pageLogs, kIdClearLog, "");
      g_log = mkEdit(g_pageLogs, kIdLog, "", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL);
      applyFont(g_log, g_monoFont ? g_monoFont : g_uiFont);
      SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);

      // Page 4: Help
      g_pageHelp = mkPageContainer(hwnd, &g_visHelp, false);
      g_helpVerLbl = mkLabel(g_pageHelp, "OpenSynergy 0.0.6", g_headingFont);
      g_helpSubLbl = mkLabel(g_pageHelp, "", g_smallFont);
      g_helpShortTitle = mkLabel(g_pageHelp, "", g_boldFont);
      g_helpShortLbl = mkLabel(g_pageHelp, "", g_smallFont);
      g_helpEdit = CreateWindowExW(0, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                                   0, 0, 620, 360, g_pageHelp, nullptr, nullptr, nullptr);
      applyFont(g_helpEdit, g_uiFont);

      updateTrayIcon(hwnd);
      applyLocalizedTexts();
      selectSettingsTab(SettingsTab::General);
      selectPage(NavPage::Overview);
      refreshLanIps(false);
      SetTimer(hwnd, kTimerStatus, 500, nullptr);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      RECT rc{}; GetClientRect(hwnd, &rc);
      int sideW = S(208), headerH = S(64);
      // Right content background
      RECT bodyRc = {sideW, headerH, rc.right, rc.bottom};
      FillRect(dc, &bodyRc, g_surfaceBrush);
      // Top white header bar
      RECT hdrRc = {sideW, 0, rc.right, headerH};
      FillRect(dc, &hdrRc, g_cardBrush);
      // 1px bottom divider under header
      RECT divRc = {sideW, headerH, rc.right, headerH + 1};
      HBRUSH db = CreateSolidBrush(kColDivider);
      FillRect(dc, &divRc, db); DeleteObject(db);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      SetBkMode(hdc, OPAQUE);
      SetBkColor(hdc, kColCardBg);
      if (ctrl == g_dirtyLbl) SetTextColor(hdc, kColWarn);
      else if (ctrl == g_pageSubtitle) SetTextColor(hdc, kColTextSecondary);
      else SetTextColor(hdc, kColTextPrimary);
      return reinterpret_cast<LRESULT>(g_cardBrush);
    }
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lParam);
      mm->ptMinTrackSize.x = S(840);
      mm->ptMinTrackSize.y = S(560);
      return 0;
    }
    case WM_SIZE: if (wParam != SIZE_MINIMIZED) relayoutMain(hwnd); return 0;
    case kMsgTray: {
      if (lParam == WM_LBUTTONDBLCLK) {
        ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); SetForegroundWindow(hwnd);
        syncDiscoveryBrowserState();
      } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        showTrayMenu(hwnd);
      }
      return 0;
    }
    case WM_TIMER:
      if (IsWindowVisible(hwnd) && (++g_nicPollCounter % 6) == 0) {
        bool ipOpen = (g_ipCombo && SendMessageW(g_ipCombo, CB_GETDROPPEDSTATE, 0, 0) != FALSE);
        bool bindOpen = (g_netIfaceCombo && SendMessageW(g_netIfaceCombo, CB_GETDROPPEDSTATE, 0, 0) != FALSE);
        if (!ipOpen && !bindOpen) {
          auto rawNics = osyn::listNetworkInterfaces(true);
          std::vector<osyn::NetworkInterface> filtered;
          for (auto& ni : rawNics) if (!ni.isFakeIpTun) filtered.push_back(std::move(ni));
          if (osyn::ui::computeInterfacesSignature(filtered) != g_lastNicsSig) {
            refreshLanIps(false);
          }
        }
      }
      if (g_activePage == NavPage::Overview && g_cfg.role == osyn::Role::Client && IsWindowVisible(hwnd)) {
        refreshDiscoveredCombo();
      }
      if (g_engine) {
        if (g_cfg.role == osyn::Role::Server && !g_dragSession.active()) {
          auto snap = g_engine->screensSnapshot();
          if (snap.size() == g_cfg.screens.size()) {
            for (size_t i = 0; i < snap.size(); ++i) {
              if (snap[i].w != g_cfg.screens[i].w || snap[i].h != g_cfg.screens[i].h ||
                  snap[i].x != g_cfg.screens[i].x || snap[i].y != g_cfg.screens[i].y ||
                  snap[i].monitors.size() != g_cfg.screens[i].monitors.size()) {
                g_cfg.screens = snap;
                updateScreensAndDevicesState();
                break;
              }
            }
          }
        }
        updateStatusDisplay();
      }
      // Keep lock-screen service status badge/buttons accurate even while foreground mode runs.
      refreshServiceStatus(false);
      return 0;
    case WM_NOTIFY: {
      auto* hdr = reinterpret_cast<NMHDR*>(lParam);
      if (hdr && hdr->idFrom == kIdMachList && hdr->code == LVN_ITEMCHANGED && !g_syncingUI) {
        auto* lv = reinterpret_cast<NMLISTVIEW*>(lParam);
        if (lv->uChanged & LVIF_STATE) {
          if (lv->uNewState & LVIS_SELECTED) {
            g_selectedIndex = lv->iItem;
            updateScreensAndDevicesState();
          } else if ((lv->uOldState & LVIS_SELECTED) && ListView_GetNextItem(g_machList, -1, LVNI_SELECTED) < 0) {
            g_selectedIndex = -1;
            updateScreensAndDevicesState();
          }
        }
      }
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(wParam), code = HIWORD(wParam);
      if (g_syncingUI) return 0;
      switch (id) {
        case kIdShowMain:
          ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); SetForegroundWindow(hwnd);
          syncDiscoveryBrowserState();
          break;
        case kIdStart: PostMessageW(hwnd, kMsgDeferredSvc, WPARAM(kIdStart), 0); break;
        case kIdReturnHost: if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->returnToHost(); break;
        case kIdSvc: case kIdOvSvcBtn: case kIdCfgSvc: PostMessageW(hwnd, kMsgDeferredSvc, WPARAM(kIdSvc), 0); break;
        case kIdSvcUninst: case kIdCfgSvcUninst: PostMessageW(hwnd, kMsgDeferredSvc, WPARAM(kIdSvcUninst), 0); break;
        case kIdSave: saveConfigWithLog(); break;
        case kIdExit: g_quitting = true; DestroyWindow(hwnd); break;

        // Navigation
        case kIdNavOverview: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); selectPage(NavPage::Overview); break;
        case kIdNavScreens: case kIdOvGoScreens: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); selectPage(NavPage::Screens); break;
        case kIdNavSettings: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); selectPage(NavPage::Settings); break;
        case kIdOvClipMore: selectPage(NavPage::Settings); selectSettingsTab(SettingsTab::InputClipboard); break;
        case kIdOvGoSec: selectPage(NavPage::Settings); selectSettingsTab(SettingsTab::SecurityNetwork); break;
        case kIdNavLogs: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); selectPage(NavPage::Logs); break;
        case kIdNavHelp: case kIdHelp: ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); selectPage(NavPage::Help); break;

        case kIdSettingsTabSeg:
          selectSettingsTab(SettingsTab(segGetSelected(g_settingsTabSeg)));
          break;
        case kIdRoleSegment:
          if (!isSharingActive()) {
            g_cfg.role = (segGetSelected(g_roleSegment) == 1) ? osyn::Role::Client : osyn::Role::Server;
            markConfigDirty(true);
            refreshAllViews();
            relayoutMain(hwnd);
          }
          break;
        case kIdRoleHost: case kIdSwitchHostQuick:
          if (!isSharingActive()) {
            g_cfg.role = osyn::Role::Server;
            markConfigDirty(true);
            refreshAllViews();
            relayoutMain(hwnd);
          }
          break;
        case kIdRoleClient:
          if (!isSharingActive()) {
            g_cfg.role = osyn::Role::Client;
            markConfigDirty(true);
            refreshAllViews();
            relayoutMain(hwnd);
          }
          break;

        // Clipboard toggles
        case kIdMenuClipSync:
          g_cfg.clipboardSync = !g_cfg.clipboardSync;
          if (g_engine) g_engine->setClipboardSyncLive(g_cfg.clipboardSync);
          markConfigDirty(true);
          refreshAllViews();
          break;
        case kIdOvClipCheck:
          if (code == BN_CLICKED) {
            g_cfg.clipboardSync = (SendMessageW(g_ovClipCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (g_engine) g_engine->setClipboardSyncLive(g_cfg.clipboardSync);
            markConfigDirty(true);
            refreshAllViews();
          }
          break;
        case kIdClipSync:
          if (code == BN_CLICKED) {
            g_cfg.clipboardSync = (SendMessageW(g_clipSync, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (g_engine) g_engine->setClipboardSyncLive(g_cfg.clipboardSync);
            markConfigDirty(true);
            refreshAllViews();
          }
          break;

        // Network & Discovery
        case kIdIpCombo:
          if (code == CBN_SELCHANGE) {
            int sel = int(SendMessageW(g_ipCombo, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < int(g_cachedNics.size())) {
              g_selectedLocalNicId = g_cachedNics[size_t(sel)].id;
              g_primaryLanIp = g_cachedNics[size_t(sel)].ip;
              EnableWindow(g_copyIpBtn, !g_primaryLanIp.empty());
              syncMenuStates();
              updateScreensAndDevicesState();
              if (!isSharingActive() && !g_startFailed) {
                setLiveStatus(kColMutedDot,
                              tr("未启动 — 点击右上角「启动共享」开始", "Stopped — click Start Sharing to begin"),
                              tr("未启动", "Stopped"), g_primaryLanIp);
              }
            }
          }
          break;
        case kIdNetIfaceCombo:
          if (code == CBN_SELCHANGE && !isSharingActive()) {
            int sel = int(SendMessageW(g_netIfaceCombo, CB_GETCURSEL, 0, 0));
            if (sel <= 0) {
              g_cfg.networkInterface.clear();
              if (!osyn::isWildcardInterfaceSelector(g_cfg.listenHost)) g_cfg.listenHost = "0.0.0.0";
            } else if (sel <= int(g_cachedNics.size())) {
              g_cfg.networkInterface = g_cachedNics[size_t(sel - 1)].id;
              g_cfg.listenHost = "0.0.0.0";
              g_selectedLocalNicId = g_cfg.networkInterface;
            } else {
              break;
            }
            markConfigDirty(true);
            refreshAllViews();
          }
          break;
        case kIdCopyIp:
          if (!g_primaryLanIp.empty()) {
            copyTextToClipboard(hwnd, utf8ToWide(g_primaryLanIp));
            appendLog(std::string(tr("已复制局域网 IP：", "Copied LAN IP: ")) + g_primaryLanIp);
          }
          break;
        case kIdRefreshIp: refreshLanIps(true); break;
        case kIdMenuScanLan:
          ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE);
          selectPage(NavPage::Overview);
          // fallthrough to scan
        case kIdDiscScan:
          if (g_engine) g_engine->refreshDiscovery();
          else { g_uiDiscovery.startClientBrowser(g_cfg.discoveryPort, g_cfg.networkInterface); g_uiDiscovery.sendProbeNow(); }
          refreshDiscoveredCombo();
          break;
        case kIdDiscUse:
          if (!isSharingActive()) {
            int sel = int(SendMessageW(g_discCombo, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < int(g_cachedDiscovered.size())) {
              const auto& s = g_cachedDiscovered[size_t(sel)];
              g_cfg.serverHost = s.ip; g_cfg.serverPort = s.tcpPort; g_cfg.port = s.tcpPort;
              g_cfg.encryptionEnabled = s.encrypted;
              markConfigDirty(true);
              refreshAllViews();
            }
          }
          break;

        // Language
        case kIdLangAuto: setLanguagePreference("auto"); break;
        case kIdLangZh: setLanguagePreference("zh"); break;
        case kIdLangEn: setLanguagePreference("en"); break;
        case kIdOvLang:
          if (code == CBN_SELCHANGE) setLanguagePreference(osyn::i18n::langPrefFromIndex(int(SendMessageW(g_ovLangCombo, CB_GETCURSEL, 0, 0))));
          break;
        case kIdCfgLang:
          if (code == CBN_SELCHANGE) setLanguagePreference(osyn::i18n::langPrefFromIndex(int(SendMessageW(g_cfgLangCombo, CB_GETCURSEL, 0, 0))));
          break;

        // Screens & Devices
        case kIdPlaceLeft: placeSelected(osyn::Direction::Left); break;
        case kIdPlaceRight: placeSelected(osyn::Direction::Right); break;
        case kIdPlaceTop: placeSelected(osyn::Direction::Up); break;
        case kIdPlaceBottom: placeSelected(osyn::Direction::Down); break;
        case kIdAdd: {
          sanitizeConfigBeforeSaveOrStart();
          bool updated = false; std::string err;
          std::string nm = getTextUtf8(g_newName);
          int idx = osyn::ui::addOrUpdateClientScreen(g_cfg, nm, getTextUtf8(g_newIp), updated, err);
          if (idx < 0) {
            appendLog(err);
            MessageBoxW(hwnd, utf8ToWide(err).c_str(), wTr("无法添加被控机", "Cannot Add Client").c_str(), MB_OK | MB_ICONINFORMATION);
            break;
          }
          g_dragSession.reset();
          g_selectedIndex = idx;
          if (!updated) { setTextW(g_newName, L""); setTextW(g_newIp, L""); }
          if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
          markConfigDirty(true);
          updateScreensAndDevicesState();
          appendLog(std::string(updated ? tr("已更新被控机：", "Updated client: ") : tr("已添加被控机：", "Added client: ")) + nm);
          break;
        }
        case kIdRemove: {
          int sel = ListView_GetNextItem(g_machList, -1, LVNI_SELECTED);
          if (sel < 0) sel = g_selectedIndex;
          std::string removed, err;
          if (!osyn::ui::removeClientScreen(g_cfg, sel, removed, err)) { appendLog(err); break; }
          g_dragSession.reset();
          g_selectedIndex = -1;
          if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
          markConfigDirty(true);
          updateScreensAndDevicesState();
          appendLog(std::string(tr("已移除被控机：", "Removed client: ")) + removed);
          break;
        }
        case kIdOptSwap: case kIdOptInvV: case kIdOptInvH:
          if (code == BN_CLICKED && g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) &&
              !g_cfg.screens[size_t(g_selectedIndex)].isHost) {
            auto& s = g_cfg.screens[size_t(g_selectedIndex)];
            s.swapCmdCtrl = (SendMessageW(g_optSwap, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.invertScrollV = (SendMessageW(g_optInvV, BM_GETCHECK, 0, 0) == BST_CHECKED);
            s.invertScrollH = (SendMessageW(g_optInvH, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
            markConfigDirty(true);
            updateScreensAndDevicesState();
          }
          break;
        case kIdOptScale:
          if (code == CBN_SELCHANGE && g_selectedIndex >= 0 && g_selectedIndex < int(g_cfg.screens.size()) &&
              !g_cfg.screens[size_t(g_selectedIndex)].isHost) {
            int idx = int(SendMessageW(g_optScaleCombo, CB_GETCURSEL, 0, 0));
            g_cfg.screens[size_t(g_selectedIndex)].mouseScale = osyn::ui::mouseScaleFromPresetIndex(idx);
            if (g_engine && g_cfg.role == osyn::Role::Server) g_engine->updateScreens(g_cfg.screens);
            markConfigDirty(true);
            updateScreensAndDevicesState();
          }
          break;

        // Settings checkboxes & inputs
        case kIdEncrypt: case kIdReqPair: case kIdDiscovery:
        case kIdClipText: case kIdClipImg: case kIdClipFile: case kIdClipLazy:
        case kIdReqMod: case kIdDoubleTap: case kIdHotkeys: case kIdDragDrop:
        case kIdWake: case kIdCue: case kIdAutoStart: case kIdLaunchLogin:
        case kIdCloseTray: case kIdUseWinSvc:
          if (code == BN_CLICKED) {
            applyFormToModel();
            markConfigDirty(true);
            refreshAllViews();
          }
          break;
        case kIdBackend:
          if (code == CBN_SELCHANGE) {
            applyFormToModel();
            markConfigDirty(true);
            refreshAllViews();
          }
          break;
        case kIdName: case kIdPort: case kIdServerHost: case kIdPin:
        case kIdClipMax: case kIdDeadCorner: case kIdDelay:
          if (code == EN_CHANGE) {
            applyFormToModel();
            markConfigDirty(true);
          }
          break;

        // Banners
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

        // Logs & About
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
        case kIdAbout:
          MessageBoxW(hwnd, utf8ToWide(std::string("OpenSynergy 0.0.6\n") + osyn::ui::appSubtitle() +
                                       "\n\n" + tr("配置文件：", "Config: ") + g_configPathUtf8).c_str(),
                      L"OpenSynergy", MB_OK | MB_ICONINFORMATION);
          break;
        default: break;
      }
      return 0;
    }
    case kMsgLog: {
      std::wstring* line = reinterpret_cast<std::wstring*>(wParam);
      if (line && g_log) {
        int len = int(SendMessageW(g_log, WM_GETTEXTLENGTH, 0, 0));
        if (len > 120000) {
          SendMessageW(g_log, EM_SETSEL, 0, 24000);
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
    case kMsgDeferredSvc: {
      // Run engine stop / ShellExecuteExW elevation cleanly outside child SendMessageW(WM_COMMAND).
      int action = int(wParam);
      if (action == kIdStart) startStop();
      else if (action == kIdSvc) toggleLockScreenService(hwnd);
      else if (action == kIdSvcUninst) uninstallLockScreenService(hwnd);
      return 0;
    }
    case WM_CLOSE:
      if (g_cfg.closeToTray && !g_quitting) {
        if (g_dragSession.active()) g_dragSession.cancel(g_cfg.screens);
        g_uiDiscovery.stop();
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
      g_log = nullptr;
      g_main.store(nullptr, std::memory_order_release);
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

void registerCustomClasses(HINSTANCE hInst) {
  auto reg = [&](const wchar_t* cls, WNDPROC proc, HCURSOR cur, HICON ic = nullptr, HICON icSm = nullptr) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = hInst;
    wc.lpszClassName = cls;
    wc.hIcon = ic;
    wc.hIconSm = icSm;
    wc.hCursor = cur;
    RegisterClassExW(&wc);
  };
  HCURSOR arrow = LoadCursorW(nullptr, IDC_ARROW);
  HCURSOR hand = LoadCursorW(nullptr, IDC_HAND);
  reg(L"OpenSynergyMain", mainProc, arrow, g_appIcon, g_appIconSmall ? g_appIconSmall : g_appIcon);
  reg(L"OpenSynergySidebar", sidebarProc, hand);
  reg(L"OpenSynergySegment", segmentProc, hand);
  reg(L"OpenSynergyAccentBtn", accentBtnProc, hand);
  reg(L"OpenSynergyPage", pageContainerProc, arrow);
  reg(L"OpenSynergyBanner", bannerProc, arrow);
  reg(L"OpenSynergyLayout", layoutCanvasProc, arrow);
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

  g_surfaceBrush = CreateSolidBrush(kColSurfaceBg);
  g_cardBrush = CreateSolidBrush(kColCardBg);
  g_bannerBlueBrush = CreateSolidBrush(kColBannerBlueBg);
  g_bannerGrnBrush = CreateSolidBrush(kColBannerGrnBg);

  NONCLIENTMETRICSW ncm{}; ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
    LOGFONTW baseLf = ncm.lfMessageFont;
    baseLf.lfHeight = -S(13);
    baseLf.lfQuality = CLEARTYPE_QUALITY;
    g_uiFont = CreateFontIndirectW(&baseLf);
    LOGFONTW boldLf = baseLf; boldLf.lfWeight = FW_SEMIBOLD;
    g_boldFont = CreateFontIndirectW(&boldLf);
    LOGFONTW headLf = baseLf; headLf.lfHeight = -S(14); headLf.lfWeight = FW_SEMIBOLD;
    g_headingFont = CreateFontIndirectW(&headLf);
    LOGFONTW titleLf = baseLf; titleLf.lfHeight = -S(19); titleLf.lfWeight = FW_BOLD;
    g_titleFont = CreateFontIndirectW(&titleLf);
    LOGFONTW smallLf = baseLf; smallLf.lfHeight = -S(12);
    g_smallFont = CreateFontIndirectW(&smallLf);
  }
  HFONT defFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  if (!g_uiFont) g_uiFont = defFont;
  if (!g_boldFont) g_boldFont = g_uiFont;
  if (!g_headingFont) g_headingFont = g_boldFont;
  if (!g_titleFont) g_titleFont = g_headingFont;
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

  registerCustomClasses(hInstance);

  g_menuBar = buildMainMenu();
  HWND mainHwnd = CreateWindowExW(0, L"OpenSynergyMain", L"OpenSynergy",
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, CW_USEDEFAULT, S(960), S(640),
                                  nullptr, g_menuBar, hInstance, nullptr);
  g_main.store(mainHwnd, std::memory_order_release);
  if (!mainHwnd) return 1;

  // Cross-platform keyboard shortcuts (matching macOS Cmd+1..5 / Cmd+, / Cmd+R / Cmd+S / Cmd+E / F1)
  ACCEL accels[] = {
    {FCONTROL | FVIRTKEY, '1', kIdNavOverview},
    {FCONTROL | FVIRTKEY, '2', kIdNavScreens},
    {FCONTROL | FVIRTKEY, '3', kIdNavSettings},
    {FCONTROL | FVIRTKEY, '4', kIdNavLogs},
    {FCONTROL | FVIRTKEY, '5', kIdNavHelp},
    {FCONTROL | FVIRTKEY, VK_OEM_COMMA, kIdNavSettings},
    {FCONTROL | FVIRTKEY, 'R', kIdStart},
    {FCONTROL | FSHIFT | FVIRTKEY, 'H', kIdReturnHost},
    {FCONTROL | FVIRTKEY, 'S', kIdSave},
    {FCONTROL | FVIRTKEY, 'E', kIdExportLog},
    {FVIRTKEY, VK_F1, kIdHelp},
  };
  HACCEL hAccel = CreateAcceleratorTableW(accels, int(sizeof(accels) / sizeof(accels[0])));

  osyn::Logger::instance().setSink([](const std::string& line) { appendLog(line); });
  refreshServiceStatus(true);
  ShowWindow(mainHwnd, nCmdShow);
  UpdateWindow(mainHwnd);

  appendLog(std::string(tr("OpenSynergy 0.0.6 已就绪。配置文件：", "OpenSynergy 0.0.6 ready. Config: ")) + g_configPathUtf8);
  if (g_cfg.autoStartSharing && osyn::queryWindowsServiceState() != osyn::ServiceState::Running) {
    startStop();
  }

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (!hAccel || !TranslateAcceleratorW(mainHwnd, hAccel, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  if (hAccel) DestroyAcceleratorTable(hAccel);
  auto delFont = [&](HFONT f) { if (f && f != defFont) DeleteObject(f); };
  delFont(g_monoFont);
  if (g_titleFont != g_headingFont) delFont(g_titleFont);
  if (g_headingFont != g_boldFont) delFont(g_headingFont);
  if (g_boldFont != g_uiFont) delFont(g_boldFont);
  if (g_smallFont != g_uiFont) delFont(g_smallFont);
  delFont(g_uiFont);
  if (g_surfaceBrush) DeleteObject(g_surfaceBrush);
  if (g_cardBrush) DeleteObject(g_cardBrush);
  if (g_bannerBlueBrush) DeleteObject(g_bannerBlueBrush);
  if (g_bannerGrnBrush) DeleteObject(g_bannerGrnBrush);
  if (comInitialized) CoUninitialize();
  return 0;
}
