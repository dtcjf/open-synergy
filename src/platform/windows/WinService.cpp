// Windows LocalSystem service support for OpenSynergy.
//
// Why this exists:
//   Windows isolates the lock screen, login screen, and UAC prompts on the
//   secure desktop ("WinSta0\Winlogon"). A normal user process (even elevated
//   to Administrator) cannot call SendInput, SetCursorPos, or install input
//   hooks on Winlogon.
//
// Security hardening:
//   - %ProgramData%\OpenSynergy and %ProgramData%\OpenSynergy\bin are created
//     with an explicit protected DACL (SYSTEM & Administrators full control,
//     Users read-only) and reject NTFS reparse points / symlinks.
//   - Installing the service copies open-synergy-cli.exe into the ACL-locked
//     %ProgramData%\OpenSynergy\bin\ directory and rewrites identityKeyPath to
//     %ProgramData%\OpenSynergy\identity.key so LocalSystem never executes or
//     writes through user-writable directories.
//   - Spawned session workers prefer duplicating the active session's
//     winlogon.exe primary token (matching Synergy/TightVNC so Win7/Win10
//     Winlogon SendInput & WTSQueryUserToken work reliably), falling back to a
//     session-targeted LocalSystem token while preserving SeTcbPrivilege, and
//     receive properly CommandLineToArgvW-escaped arguments.
//
// Compatible with Windows 7 SP1 x86 (uses only Win2k/XP/Vista+ APIs).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "WinService.h"
#include "Config.h"
#include "Logger.h"
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#ifndef CREATE_BREAKAWAY_FROM_JOB
#define CREATE_BREAKAWAY_FROM_JOB 0x01000000
#endif
#ifndef SEE_MASK_NOASYNC
#define SEE_MASK_NOASYNC 0x00000100
#endif
#ifndef SEE_MASK_FLAG_NO_UI
#define SEE_MASK_FLAG_NO_UI 0x00000400
#endif

namespace osyn {
namespace {

constexpr const wchar_t* kServiceName = L"OpenSynergy";
constexpr const wchar_t* kServiceDisplayName = L"OpenSynergy Lock-Screen Service";
constexpr const wchar_t* kServiceDesc =
    L"Enables OpenSynergy keyboard/mouse sharing on the Windows lock screen, login screen, and UAC prompts.";
constexpr const wchar_t* kRegKey = L"Software\\OpenSynergy";
constexpr const wchar_t* kRegConfigVal = L"ConfigPath";

// Protected DACL: SYSTEM full, Builtin Administrators full, Builtin Users read-only.
constexpr const wchar_t* kProtectedDirSddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;BU)";

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty() || s.size() > size_t(INT_MAX)) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::string wideToUtf8(const std::wstring& w) {
  if (w.empty() || w.size() > size_t(INT_MAX)) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  if (need <= 0) return "";
  std::string out(size_t(need), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &out[0], need, nullptr, nullptr);
  return out;
}

std::wstring getSelfExePath() {
  DWORD cap = 512;
  while (cap <= 32768) {
    std::wstring buf(cap, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &buf[0], cap);
    if (n == 0) return L"";
    if (n < cap - 1) {
      buf.resize(n);
      return buf;
    }
    cap *= 2;
  }
  return L"";
}

std::wstring dirOf(const std::wstring& p) {
  size_t pos = p.find_last_of(L"\\/");
  return pos == std::wstring::npos ? L"" : p.substr(0, pos);
}

std::wstring fullNormalizedPath(const std::wstring& p) {
  if (p.empty()) return L"";
  DWORD need = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
  if (need == 0 || need > 32768) return p;
  std::wstring out(need, L'\0');
  DWORD got = GetFullPathNameW(p.c_str(), need, &out[0], nullptr);
  if (got == 0 || got >= need) return p;
  out.resize(got);
  return out;
}

bool isReparsePoint(const std::wstring& path) {
  DWORD attr = GetFileAttributesW(path.c_str());
  return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
}

std::string winErrStr(const char* prefix, DWORD err) {
  char buf[128];
  std::snprintf(buf, sizeof(buf), "%s (error %lu)", prefix, static_cast<unsigned long>(err));
  return buf;
}

bool ensureProtectedDir(const std::wstring& dir, std::string* errOut = nullptr) {
  if (isReparsePoint(dir)) {
    if (errOut) *errOut = "refusing to use directory symlink/reparse point";
    return false;
  }
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          kProtectedDirSddl, SDDL_REVISION_1, &sd, nullptr)) {
    if (errOut) *errOut = winErrStr("ConvertStringSecurityDescriptor failed", GetLastError());
    return false;
  }
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.lpSecurityDescriptor = sd;
  sa.bInheritHandle = FALSE;

  BOOL created = CreateDirectoryW(dir.c_str(), &sa);
  DWORD createErr = GetLastError();
  bool ok = true;
  if (!created) {
    if (createErr == ERROR_ALREADY_EXISTS) {
      DWORD attr = GetFileAttributesW(dir.c_str());
      if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
          (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        if (errOut) *errOut = "protected directory path is invalid or a symlink";
        ok = false;
      } else {
        // Harden ACL on pre-existing directory (best-effort when non-admin, strict when admin).
        SetFileSecurityW(dir.c_str(),
                         DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd);
      }
    } else {
      if (errOut) *errOut = winErrStr("CreateDirectory failed", createErr);
      ok = false;
    }
  }
  LocalFree(sd);
  if (ok && isReparsePoint(dir)) {
    if (errOut) *errOut = "directory became a reparse point";
    return false;
  }
  return ok;
}

std::wstring programDataBase() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
  return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : L"C:\\ProgramData";
}

std::wstring programDataDir() {
  std::wstring dir = programDataBase() + L"\\OpenSynergy";
  ensureProtectedDir(dir);
  return dir;
}

// Escape one command-line argument according to Windows CommandLineToArgvW rules.
std::wstring quoteWinArg(const std::wstring& arg) {
  std::wstring out;
  out.push_back(L'"');
  size_t backslashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      ++backslashes;
    } else if (c == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
      out.push_back(L'"');
      backslashes = 0;
    } else {
      if (backslashes > 0) {
        out.append(backslashes, L'\\');
        backslashes = 0;
      }
      out.push_back(c);
    }
  }
  if (backslashes > 0) out.append(backslashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}

// ---- Global service state (protected by g_svcMu) ----
std::mutex g_svcMu;
SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_serviceStatus{};
HANDLE g_svcStopEvent = nullptr;
HANDLE g_sessionChangeEvent = nullptr;

void reportStatus(DWORD state, DWORD win32Exit = NO_ERROR, DWORD waitHint = 0) {
  static DWORD checkPoint = 1;
  std::lock_guard<std::mutex> lk(g_svcMu);
  g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_serviceStatus.dwCurrentState = state;
  g_serviceStatus.dwWin32ExitCode = win32Exit;
  g_serviceStatus.dwWaitHint = waitHint;
  if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING || state == SERVICE_STOPPED) {
    g_serviceStatus.dwControlsAccepted = 0;
  } else {
    g_serviceStatus.dwControlsAccepted =
        SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE;
  }
  if (state == SERVICE_RUNNING || state == SERVICE_STOPPED) {
    g_serviceStatus.dwCheckPoint = 0;
  } else {
    g_serviceStatus.dwCheckPoint = checkPoint++;
  }
  if (g_statusHandle) SetServiceStatus(g_statusHandle, &g_serviceStatus);
}

DWORD WINAPI serviceCtrlHandler(DWORD ctrl, DWORD eventType, LPVOID /*eventData*/, LPVOID /*ctx*/) {
  switch (ctrl) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN: {
      reportStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
      std::lock_guard<std::mutex> lk(g_svcMu);
      if (g_svcStopEvent) SetEvent(g_svcStopEvent);
      return NO_ERROR;
    }
    case SERVICE_CONTROL_SESSIONCHANGE:
      if (eventType == WTS_CONSOLE_CONNECT || eventType == WTS_CONSOLE_DISCONNECT ||
          eventType == WTS_SESSION_LOGON || eventType == WTS_SESSION_LOGOFF ||
          eventType == WTS_SESSION_LOCK || eventType == WTS_SESSION_UNLOCK) {
        std::lock_guard<std::mutex> lk(g_svcMu);
        if (g_sessionChangeEvent) SetEvent(g_sessionChangeEvent);
      }
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void setPrivilegeAttr(HANDLE tok, const wchar_t* name, DWORD attrs) {
  LUID luid{};
  if (!LookupPrivilegeValueW(nullptr, name, &luid)) return;
  TOKEN_PRIVILEGES tp{};
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Luid = luid;
  tp.Privileges[0].Attributes = attrs;
  AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
}

DWORD findWinlogonPidInSession(DWORD sessionId) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W pe{};
  pe.dwSize = sizeof(pe);
  DWORD foundPid = 0;
  if (Process32FirstW(snap, &pe)) {
    do {
      if (_wcsicmp(pe.szExeFile, L"winlogon.exe") == 0) {
        DWORD psid = 0xFFFFFFFFu;
        if (ProcessIdToSessionId(pe.th32ProcessID, &psid) && psid == sessionId) {
          foundPid = pe.th32ProcessID;
          break;
        }
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  return foundPid;
}

bool duplicateWinlogonPrimaryToken(DWORD sessionId, HANDLE& outTok, DWORD& outWlPid, DWORD& outErr) {
  outTok = nullptr;
  outWlPid = findWinlogonPidInSession(sessionId);
  outErr = 0;
  if (outWlPid == 0) {
    outErr = ERROR_NOT_FOUND;
    return false;
  }
  HANDLE wlProc = OpenProcess(MAXIMUM_ALLOWED, FALSE, outWlPid);
  if (!wlProc) wlProc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, outWlPid);
  if (!wlProc) {
    outErr = GetLastError();
    return false;
  }
  HANDLE wlTok = nullptr;
  BOOL tokOk = OpenProcessToken(
      wlProc,
      TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT |
          TOKEN_ADJUST_SESSIONID | TOKEN_ADJUST_PRIVILEGES,
      &wlTok);
  if (!tokOk) tokOk = OpenProcessToken(wlProc, TOKEN_DUPLICATE | TOKEN_QUERY, &wlTok);
  if (!tokOk) {
    outErr = GetLastError();
    CloseHandle(wlProc);
    return false;
  }
  BOOL dupOk = DuplicateTokenEx(wlTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                                TokenPrimary, &outTok);
  if (!dupOk) outErr = GetLastError();
  CloseHandle(wlTok);
  CloseHandle(wlProc);
  return dupOk != FALSE;
}

bool spawnWorkerInSession(DWORD sessionId,
                          const std::wstring& exePath,
                          const std::string& configPathUtf8,
                          const std::wstring& stopEventName,
                          PROCESS_INFORMATION& outPi) {
  outPi = PROCESS_INFORMATION{};

  HANDLE selfTok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT |
                            TOKEN_ADJUST_PRIVILEGES | TOKEN_ASSIGN_PRIMARY,
                        &selfTok)) {
    OSYN_LOGE(winErrStr("OpenProcessToken failed", GetLastError()));
    return false;
  }
  setPrivilegeAttr(selfTok, SE_DEBUG_NAME, SE_PRIVILEGE_ENABLED);
  setPrivilegeAttr(selfTok, SE_TCB_NAME, SE_PRIVILEGE_ENABLED);
  setPrivilegeAttr(selfTok, SE_ASSIGNPRIMARYTOKEN_NAME, SE_PRIVILEGE_ENABLED);
  setPrivilegeAttr(selfTok, SE_INCREASE_QUOTA_NAME, SE_PRIVILEGE_ENABLED);

  std::wstring workDir = dirOf(exePath);
  std::wstring cmd = quoteWinArg(exePath) + L" --service-worker --stop-event " + quoteWinArg(stopEventName);
  if (!configPathUtf8.empty()) {
    cmd += L" --config " + quoteWinArg(utf8ToWide(configPathUtf8));
  }

  auto tryCreateWithToken = [&](HANDLE workerTok, const std::string& tokenDesc, DWORD& outErr) -> bool {
    outErr = 0;
    // Keep SE_TCB_NAME enabled: required on Windows 7 for Winlogon/TCB operations and
    // WTSQueryUserToken (private user clipboard directory resolution).
    setPrivilegeAttr(workerTok, SE_TCB_NAME, SE_PRIVILEGE_ENABLED);

    // Try WinSta0\Default first; if unavailable (e.g. early boot pre-logon), try Winlogon.
    const wchar_t* desktops[] = {L"winsta0\\default", L"winsta0\\winlogon"};
    const DWORD flagSets[] = {
        CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS | CREATE_BREAKAWAY_FROM_JOB,
        CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS,
    };
    for (const wchar_t* desk : desktops) {
      for (DWORD flags : flagSets) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = const_cast<LPWSTR>(desk);
        std::wstring cmdBuf = cmd;
        if (CreateProcessAsUserW(workerTok, exePath.c_str(), &cmdBuf[0],
                                 nullptr, nullptr, FALSE, flags,
                                 nullptr, workDir.empty() ? nullptr : workDir.c_str(),
                                 &si, &outPi)) {
          OSYN_LOGI("service worker launched in session " + std::to_string(sessionId) +
                    " (pid " + std::to_string(outPi.dwProcessId) + ", " + tokenDesc +
                    ", desktop=" + wideToUtf8(desk) + ")");
          return true;
        }
        outErr = GetLastError();
        if (outErr != ERROR_ACCESS_DENIED) break;
      }
    }
    return false;
  };

  DWORD lastErr = 0;
  bool launched = false;

  // 1. Primary path (Synergy / TightVNC / RustDesk pattern): duplicate the target session's
  //    winlogon.exe primary token directly. It already belongs to sessionId at System integrity
  //    with the exact LogonSession/privileges expected by WinSta0\Winlogon on Windows 7+.
  HANDLE wlTok = nullptr;
  DWORD wlPid = 0;
  DWORD wlErr = 0;
  if (duplicateWinlogonPrimaryToken(sessionId, wlTok, wlPid, wlErr)) {
    launched = tryCreateWithToken(wlTok, "token=winlogon(" + std::to_string(wlPid) + ")", lastErr);
    CloseHandle(wlTok);
    if (!launched) {
      OSYN_LOGW(winErrStr("worker launch with winlogon token failed, falling back to self token", lastErr));
    }
  } else {
    std::string msg = "could not duplicate winlogon.exe token for session " +
                      std::to_string(sessionId) + ", falling back to self token";
    OSYN_LOGW(winErrStr(msg.c_str(), wlErr));
  }

  // 2. Fallback path: duplicate LocalSystem service token and retarget TokenSessionId.
  //    Do NOT force TokenUIAccess=1 on an unsigned binary or strip SE_TCB_NAME.
  if (!launched) {
    HANDLE workerTok = nullptr;
    if (DuplicateTokenEx(selfTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                         TokenPrimary, &workerTok)) {
      if (SetTokenInformation(workerTok, TokenSessionId, &sessionId, sizeof(sessionId))) {
        launched = tryCreateWithToken(workerTok, "token=self-session", lastErr);
      } else {
        lastErr = GetLastError();
        OSYN_LOGE(winErrStr("SetTokenInformation(TokenSessionId) failed", lastErr));
      }
      CloseHandle(workerTok);
    } else {
      lastErr = GetLastError();
      OSYN_LOGE(winErrStr("DuplicateTokenEx failed", lastErr));
    }
  }

  CloseHandle(selfTok);
  if (!launched) {
    OSYN_LOGE(winErrStr("CreateProcessAsUserW failed", lastErr));
  }
  return launched;
}

void stopWorker(HANDLE& proc, HANDLE& stopEv) {
  if (stopEv) SetEvent(stopEv);
  if (proc) {
    if (WaitForSingleObject(proc, 4000) != WAIT_OBJECT_0) {
      TerminateProcess(proc, 0);
      WaitForSingleObject(proc, 1000);
    }
    CloseHandle(proc);
    proc = nullptr;
  }
  if (stopEv) {
    CloseHandle(stopEv);
    stopEv = nullptr;
  }
}

VOID WINAPI serviceMain(DWORD /*argc*/, LPWSTR* /*argv*/) {
  setupServiceFileLogging("service");
  {
    std::lock_guard<std::mutex> lk(g_svcMu);
    g_statusHandle = RegisterServiceCtrlHandlerExW(kServiceName, serviceCtrlHandler, nullptr);
  }
  if (!g_statusHandle) return;
  reportStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

  HANDLE stopEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE sessEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!stopEv || !sessEv) {
    DWORD e = GetLastError();
    if (stopEv) CloseHandle(stopEv);
    if (sessEv) CloseHandle(sessEv);
    reportStatus(SERVICE_STOPPED, e);
    return;
  }
  {
    std::lock_guard<std::mutex> lk(g_svcMu);
    g_svcStopEvent = stopEv;
    g_sessionChangeEvent = sessEv;
  }

  std::wstring exePath = getSelfExePath();
  reportStatus(SERVICE_RUNNING);
  OSYN_LOGI("OpenSynergy service started (config: " + loadServiceConfigPath() + ")");

  HANDLE workerProc = nullptr;
  HANDLE workerStopEv = nullptr;
  DWORD workerSession = 0xFFFFFFFFu;
  DWORD seq = 0;
  ULONGLONG noSessionSince = 0;

  while (WaitForSingleObject(stopEv, 0) != WAIT_OBJECT_0) {
    DWORD activeSession = WTSGetActiveConsoleSessionId();

    // Check whether existing worker exited on its own.
    if (workerProc && WaitForSingleObject(workerProc, 0) == WAIT_OBJECT_0) {
      DWORD exitCode = 0;
      GetExitCodeProcess(workerProc, &exitCode);
      char codeBuf[64];
      std::snprintf(codeBuf, sizeof(codeBuf), "0x%08lX", static_cast<unsigned long>(exitCode));
      OSYN_LOGW(std::string("service worker exited (code=") + codeBuf + "); restarting soon");
      stopWorker(workerProc, workerStopEv);
      workerSession = 0xFFFFFFFFu;
      if (WaitForSingleObject(stopEv, 1000) == WAIT_OBJECT_0) break;
    }

    // Session changed (logout, login, fast user switching).
    // Ignore transient 0xFFFFFFFF for up to 2s so brief display/lock transitions do not drop TCP.
    if (activeSession == 0xFFFFFFFFu) {
      if (workerProc) {
        ULONGLONG nowTick = GetTickCount64();
        if (noSessionSince == 0) noSessionSince = nowTick;
        if (nowTick - noSessionSince >= 2000) {
          OSYN_LOGI("no active console session for 2s; stopping worker");
          stopWorker(workerProc, workerStopEv);
          workerSession = 0xFFFFFFFFu;
          clearServiceRuntimeStatus();
        }
      }
    } else {
      noSessionSince = 0;
      if (workerProc && activeSession != workerSession) {
        OSYN_LOGI("active console session changed: " + std::to_string(workerSession) +
                  " -> " + std::to_string(activeSession));
        stopWorker(workerProc, workerStopEv);
        workerSession = 0xFFFFFFFFu;
      }
    }

    // Launch worker in active console session if needed.
    if (!workerProc && activeSession != 0xFFFFFFFFu && !exePath.empty()) {
      wchar_t evName[128];
      std::swprintf(evName, sizeof(evName) / sizeof(evName[0]),
                    L"Global\\OpenSynergyWorkerStop_%lu_%lu",
                    static_cast<unsigned long>(GetCurrentProcessId()),
                    static_cast<unsigned long>(++seq));
      HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, evName);
      if (ev) {
        if (GetLastError() == ERROR_ALREADY_EXISTS) ResetEvent(ev);
        PROCESS_INFORMATION pi{};
        std::string cfgPath = loadServiceConfigPath();
        if (spawnWorkerInSession(activeSession, exePath, cfgPath, evName, pi)) {
          CloseHandle(pi.hThread);
          workerProc = pi.hProcess;
          workerStopEv = ev;
          workerSession = activeSession;
        } else {
          CloseHandle(ev);
          if (WaitForSingleObject(stopEv, 2000) == WAIT_OBJECT_0) break;
        }
      }
    }

    // Wait for stop, session change, worker exit, or periodic poll (2s).
    HANDLE waits[3];
    DWORD nWaits = 0;
    waits[nWaits++] = stopEv;
    waits[nWaits++] = sessEv;
    if (workerProc) waits[nWaits++] = workerProc;
    WaitForMultipleObjects(nWaits, waits, FALSE, 2000);
  }

  OSYN_LOGI("OpenSynergy service stopping");
  stopWorker(workerProc, workerStopEv);
  clearServiceRuntimeStatus();

  // Detach global pointers under lock, report SERVICE_STOPPED, and THEN close handles.
  {
    std::lock_guard<std::mutex> lk(g_svcMu);
    g_sessionChangeEvent = nullptr;
    g_svcStopEvent = nullptr;
  }
  reportStatus(SERVICE_STOPPED, NO_ERROR);
  CloseHandle(sessEv);
  CloseHandle(stopEv);
}

bool waitForServiceState(SC_HANDLE svc, DWORD desired, int timeoutMs) {
  DWORD start = GetTickCount();
  SERVICE_STATUS st{};
  while (int(GetTickCount() - start) < timeoutMs) {
    if (!QueryServiceStatus(svc, &st)) return false;
    if (st.dwCurrentState == desired) return true;
    Sleep(100);
  }
  return QueryServiceStatus(svc, &st) && st.dwCurrentState == desired;
}

bool stopServiceHandle(SC_HANDLE svc, std::string& err) {
  SERVICE_STATUS st{};
  if (!QueryServiceStatus(svc, &st)) {
    err = winErrStr("QueryServiceStatus failed", GetLastError());
    return false;
  }
  if (st.dwCurrentState == SERVICE_STOPPED) return true;
  if (st.dwCurrentState != SERVICE_STOP_PENDING) {
    if (!ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
      DWORD e = GetLastError();
      if (e != ERROR_SERVICE_NOT_ACTIVE) {
        err = winErrStr("ControlService(STOP) failed", e);
        return false;
      }
      return true;
    }
  }
  if (!waitForServiceState(svc, SERVICE_STOPPED, 7000)) {
    err = "service did not stop in time";
    return false;
  }
  return true;
}

}  // namespace

void setupServiceFileLogging(const char* tag) {
  static std::mutex mu;
  std::wstring dir = programDataDir();
  std::wstring logPath = dir + L"\\service.log";
  std::string tagStr = tag ? tag : "svc";
  Logger::instance().setSink([logPath, tagStr](const std::string& line) {
    std::lock_guard<std::mutex> lk(mu);
    if (isReparsePoint(logPath)) return;
    // Rotate roughly above 1 MB.
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    bool truncate = false;
    if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &fad)) {
      if ((fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return;
      if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > 1024 * 1024) {
        truncate = true;
      }
    }
    HANDLE f = CreateFileW(logPath.c_str(),
                           truncate ? GENERIC_WRITE : FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           truncate ? CREATE_ALWAYS : OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION bhfi{};
    if (!GetFileInformationByHandle(f, &bhfi) ||
        (bhfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
      CloseHandle(f);
      return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "%04u-%02u-%02u %02u:%02u:%02u [%s] ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, tagStr.c_str());
    std::string out = std::string(hdr) + line + "\r\n";
    DWORD written = 0;
    WriteFile(f, out.data(), DWORD(out.size()), &written, nullptr);
    CloseHandle(f);
  });
}

bool saveServiceConfigPath(const std::string& configPathUtf8, std::string& err) {
  HKEY hk = nullptr;
  LONG rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr);
  if (rc != ERROR_SUCCESS) {
    err = winErrStr("RegCreateKeyEx failed", DWORD(rc));
    return false;
  }
  std::wstring w = utf8ToWide(configPathUtf8);
  rc = RegSetValueExW(hk, kRegConfigVal, 0, REG_SZ,
                      reinterpret_cast<const BYTE*>(w.c_str()),
                      DWORD((w.size() + 1) * sizeof(wchar_t)));
  RegCloseKey(hk);
  if (rc != ERROR_SUCCESS) {
    err = winErrStr("RegSetValueEx failed", DWORD(rc));
    return false;
  }
  return true;
}

std::string loadServiceConfigPath() {
  HKEY hk = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRegKey, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
    wchar_t buf[1024] = {};
    DWORD type = 0;
    DWORD sz = sizeof(buf) - sizeof(wchar_t);
    LONG rc = RegQueryValueExW(hk, kRegConfigVal, nullptr, &type, reinterpret_cast<BYTE*>(buf), &sz);
    RegCloseKey(hk);
    if (rc == ERROR_SUCCESS && type == REG_SZ && buf[0] != L'\0') {
      return wideToUtf8(buf);
    }
  }
  return wideToUtf8(programDataDir() + L"\\open-synergy.conf");
}

ServiceState queryWindowsServiceState() {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) return ServiceState::NotInstalled;
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
  if (!svc) {
    CloseServiceHandle(scm);
    return ServiceState::NotInstalled;
  }
  SERVICE_STATUS st{};
  ServiceState res = ServiceState::Other;
  if (QueryServiceStatus(svc, &st)) {
    if (st.dwCurrentState == SERVICE_RUNNING) res = ServiceState::Running;
    else if (st.dwCurrentState == SERVICE_STOPPED) res = ServiceState::Stopped;
    else res = ServiceState::Other;
  }
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return res;
}

bool installWindowsService(const std::string& cliExePathUtf8,
                           const std::string& configPathUtf8,
                           std::string& err) {
  std::wstring srcExeW = cliExePathUtf8.empty() ? getSelfExePath() : utf8ToWide(cliExePathUtf8);
  if (srcExeW.empty()) {
    err = "cannot determine CLI executable path";
    return false;
  }

  // 1. Create ACL-locked %ProgramData%\OpenSynergy and %ProgramData%\OpenSynergy\bin.
  std::wstring progDir = programDataBase() + L"\\OpenSynergy";
  std::wstring binDir = progDir + L"\\bin";
  if (!ensureProtectedDir(progDir, &err) || !ensureProtectedDir(binDir, &err)) {
    return false;
  }

  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
  if (!scm) {
    err = winErrStr("OpenSCManager failed (administrator rights required)", GetLastError());
    return false;
  }

  // 2. If the service already exists, stop it first so we can safely update the protected binary.
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
  if (svc) {
    std::string stopErr;
    if (!stopServiceHandle(svc, stopErr)) {
      err = "failed to stop existing service before upgrade: " + stopErr;
      CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  }

  // 3. Copy CLI executable into ACL-locked %ProgramData%\OpenSynergy\bin\open-synergy-cli.exe
  //    so LocalSystem never executes a binary from a user-writable directory (e.g. Downloads).
  std::wstring dstExeW = binDir + L"\\open-synergy-cli.exe";
  if (isReparsePoint(dstExeW)) {
    err = "refusing to overwrite symlink at protected service binary path";
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return false;
  }
  std::wstring normSrc = fullNormalizedPath(srcExeW);
  std::wstring normDst = fullNormalizedPath(dstExeW);
  if (_wcsicmp(normSrc.c_str(), normDst.c_str()) != 0) {
    bool copied = false;
    DWORD copyErr = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
      if (CopyFileW(srcExeW.c_str(), dstExeW.c_str(), FALSE)) {
        copied = true;
        break;
      }
      copyErr = GetLastError();
      if (copyErr != ERROR_SHARING_VIOLATION && copyErr != ERROR_ACCESS_DENIED) break;
      Sleep(150);
    }
    if (!copied) {
      err = winErrStr("failed to copy CLI binary to protected ProgramData\\OpenSynergy\\bin", copyErr);
      if (svc) CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  }

  // 4. Copy & sanitize service config into %ProgramData%\OpenSynergy\open-synergy.conf and
  //    rewrite identityKeyPath to %ProgramData%\OpenSynergy\identity.key.
  if (!configPathUtf8.empty()) {
    std::wstring dstCfgW = progDir + L"\\open-synergy.conf";
    std::wstring dstKeyW = progDir + L"\\identity.key";
    if (isReparsePoint(dstCfgW) || isReparsePoint(dstKeyW)) {
      err = "refusing to overwrite symlink in ProgramData\\OpenSynergy";
      if (svc) CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
    AppConfig cfg;
    std::string loadErr;
    if (!loadConfig(configPathUtf8, cfg, loadErr)) {
      err = "failed to read source config for service: " + loadErr;
      if (svc) CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
    // Preserve existing identity key when migrating into protected ProgramData directory.
    std::wstring srcKeyW;
    if (!cfg.identityKeyPath.empty()) {
      srcKeyW = utf8ToWide(cfg.identityKeyPath);
    } else {
      std::wstring srcCfgDir = dirOf(utf8ToWide(configPathUtf8));
      if (!srcCfgDir.empty()) srcKeyW = srcCfgDir + L"\\.open-synergy.key";
    }
    if (!srcKeyW.empty()) {
      std::wstring normSrcKey = fullNormalizedPath(srcKeyW);
      std::wstring normDstKey = fullNormalizedPath(dstKeyW);
      if (_wcsicmp(normSrcKey.c_str(), normDstKey.c_str()) != 0 && !isReparsePoint(srcKeyW)) {
        DWORD attr = GetFileAttributesW(srcKeyW.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
          CopyFileW(srcKeyW.c_str(), dstKeyW.c_str(), FALSE);
        }
      }
    }
    std::string dstCfgUtf8 = wideToUtf8(dstCfgW);
    cfg.identityKeyPath = wideToUtf8(dstKeyW);
    std::string saveErr;
    if (!saveConfig(dstCfgUtf8, cfg, saveErr)) {
      err = "failed to write protected service config: " + saveErr;
      if (svc) CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
    if (!saveServiceConfigPath(dstCfgUtf8, err)) {
      if (svc) CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  }

  // 5. Create or reconfigure the Windows Service to run from the protected binary path.
  std::wstring binPath = quoteWinArg(dstExeW) + L" --service";
  if (svc) {
    if (!ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START,
                              SERVICE_ERROR_NORMAL, binPath.c_str(),
                              nullptr, nullptr, nullptr,
                              L"LocalSystem", L"", kServiceDisplayName)) {
      err = winErrStr("ChangeServiceConfig failed", GetLastError());
      CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  } else {
    svc = CreateServiceW(scm, kServiceName, kServiceDisplayName,
                         SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                         SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                         binPath.c_str(),
                         nullptr, nullptr, nullptr,
                         L"LocalSystem", L"");
    if (!svc) {
      err = winErrStr("CreateService failed", GetLastError());
      CloseServiceHandle(scm);
      return false;
    }
  }

  SERVICE_DESCRIPTIONW sd{};
  sd.lpDescription = const_cast<LPWSTR>(kServiceDesc);
  ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &sd);

  // Auto-restart after failure (5s delay).
  SC_ACTION actions[3] = {
      {SC_ACTION_RESTART, 5000},
      {SC_ACTION_RESTART, 5000},
      {SC_ACTION_NONE, 0},
  };
  SERVICE_FAILURE_ACTIONSW sfa{};
  sfa.dwResetPeriod = 60;
  sfa.cActions = 3;
  sfa.lpsaActions = actions;
  ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &sfa);

  bool started = StartServiceW(svc, 0, nullptr) != FALSE;
  if (!started) {
    DWORD e = GetLastError();
    if (e != ERROR_SERVICE_ALREADY_RUNNING) {
      err = winErrStr("StartService failed", e);
      CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  }
  bool reachedRunning = waitForServiceState(svc, SERVICE_RUNNING, 7000);
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  if (!reachedRunning) {
    err = "service did not reach RUNNING state within 7s (check ProgramData\\OpenSynergy\\service.log)";
    return false;
  }
  return true;
}

bool uninstallWindowsService(std::string& err) {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
  if (!scm) {
    err = winErrStr("OpenSCManager failed (administrator rights required)", GetLastError());
    return false;
  }
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
  if (!svc) {
    DWORD e = GetLastError();
    CloseServiceHandle(scm);
    if (e == ERROR_SERVICE_DOES_NOT_EXIST) return true;
    err = winErrStr("OpenService failed", e);
    return false;
  }
  std::string stopErr;
  if (!stopServiceHandle(svc, stopErr)) {
    OSYN_LOGW("uninstall stop warning: " + stopErr);
  }
  bool ok = DeleteService(svc) != FALSE;
  if (!ok) {
    DWORD e = GetLastError();
    if (e == ERROR_SERVICE_MARKED_FOR_DELETE) ok = true;
    else err = winErrStr("DeleteService failed", e);
  }
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return ok;
}

bool startWindowsService(std::string& err) {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) {
    err = winErrStr("OpenSCManager failed", GetLastError());
    return false;
  }
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
  if (!svc) {
    err = winErrStr("OpenService failed", GetLastError());
    CloseServiceHandle(scm);
    return false;
  }
  bool ok = StartServiceW(svc, 0, nullptr) != FALSE;
  if (!ok && GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) ok = true;
  if (!ok) {
    err = winErrStr("StartService failed", GetLastError());
  } else if (!waitForServiceState(svc, SERVICE_RUNNING, 7000)) {
    err = "service did not reach RUNNING state in time";
    ok = false;
  }
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return ok;
}

bool stopWindowsService(std::string& err) {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) {
    err = winErrStr("OpenSCManager failed", GetLastError());
    return false;
  }
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
  if (!svc) {
    DWORD e = GetLastError();
    CloseServiceHandle(scm);
    if (e == ERROR_SERVICE_DOES_NOT_EXIST) return true;
    err = winErrStr("OpenService failed", e);
    return false;
  }
  bool ok = stopServiceHandle(svc, err);
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return ok;
}

bool restartWindowsService(std::string& err) {
  if (!stopWindowsService(err)) return false;
  return startWindowsService(err);
}

int runWindowsServiceMain() {
  SERVICE_TABLE_ENTRYW table[] = {
      {const_cast<LPWSTR>(kServiceName), serviceMain},
      {nullptr, nullptr},
  };
  if (!StartServiceCtrlDispatcherW(table)) {
    return int(GetLastError());
  }
  return 0;
}

bool isProcessElevated() {
  HANDLE tok = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
  TOKEN_ELEVATION elev{};
  DWORD sz = 0;
  bool elevated = false;
  if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz)) {
    elevated = (elev.TokenIsElevated != 0);
  }
  CloseHandle(tok);
  return elevated;
}

std::string quoteWindowsArgUtf8(const std::string& arg) {
  return wideToUtf8(quoteWinArg(utf8ToWide(arg)));
}

void recordServiceLastError(const std::string& err) {
  std::wstring dir = programDataDir();
  std::wstring path = dir + L"\\service-last-error.txt";
  if (isReparsePoint(dir) || isReparsePoint(path)) return;
  if (err.empty()) {
    DeleteFileW(path.c_str());
    return;
  }
  std::wstring tmp = dir + L"\\service-last-error.tmp";
  if (isReparsePoint(tmp)) return;
  HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(f, err.data(), DWORD(err.size()), &written, nullptr);
  CloseHandle(f);
  MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string readServiceLastError() {
  std::wstring path = programDataBase() + L"\\OpenSynergy\\service-last-error.txt";
  if (isReparsePoint(path)) return "";
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return "";
  char buf[1024] = {};
  DWORD got = 0;
  BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(f);
  if (!ok || got == 0) return "";
  std::string out(buf, size_t(got));
  while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) out.pop_back();
  return out;
}

bool launchElevatedCli(void* ownerHwnd,
                       const std::string& cliExePathUtf8,
                       const std::string& argsUtf8,
                       void*& outProcHandle,
                       std::string& err,
                       bool& cancelled) {
  outProcHandle = nullptr;
  cancelled = false;
  std::wstring exe = utf8ToWide(cliExePathUtf8);
  std::wstring args = utf8ToWide(argsUtf8);
  std::wstring dir = dirOf(exe);

  DWORD attr = GetFileAttributesW(exe.c_str());
  if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    err = "open-synergy-cli.exe not found: " + cliExePathUtf8;
    return false;
  }

  // Already running as Administrator: launch directly without Shell32/COM involvement.
  if (isProcessElevated()) {
    std::wstring cmd = quoteWinArg(exe);
    if (!args.empty()) {
      cmd.push_back(L' ');
      cmd += args;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmdBuf = cmd;
    if (!CreateProcessW(exe.c_str(), &cmdBuf[0], nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS, nullptr,
                        dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
      err = winErrStr("CreateProcessW failed", GetLastError());
      return false;
    }
    CloseHandle(pi.hThread);
    outProcHandle = pi.hProcess;
    return true;
  }

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.hwnd = reinterpret_cast<HWND>(ownerHwnd);
  // SEE_MASK_NOASYNC avoids spawning unmanaged shell/DDE async threads on Windows 7.
  sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  sei.lpVerb = L"runas";
  sei.lpFile = exe.c_str();
  sei.lpParameters = args.c_str();
  sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) {
    DWORD e = GetLastError();
    if (e == ERROR_CANCELLED) {
      cancelled = true;
      err = "cancelled by user";
    } else {
      err = winErrStr("UAC elevation failed", e);
    }
    return false;
  }
  outProcHandle = sei.hProcess;
  return true;
}

bool waitElevatedCliProcess(void* procHandle, std::string& err, int timeoutMs) {
  HANDLE hProc = reinterpret_cast<HANDLE>(procHandle);
  if (!hProc) return true;
  DWORD waitMs = timeoutMs > 0 ? DWORD(timeoutMs) : 25000u;
  DWORD w = WaitForSingleObject(hProc, waitMs);
  if (w == WAIT_TIMEOUT) {
    CloseHandle(hProc);
    err = "timed out waiting for elevated service command";
    return false;
  }
  DWORD code = 1;
  if (!GetExitCodeProcess(hProc, &code)) {
    DWORD e = GetLastError();
    CloseHandle(hProc);
    err = winErrStr("GetExitCodeProcess failed", e);
    return false;
  }
  CloseHandle(hProc);
  if (code != 0) {
    std::string detail = readServiceLastError();
    err = detail.empty() ? ("service command exited with code " + std::to_string(code)) : detail;
    return false;
  }
  return true;
}

bool runElevatedCli(const std::string& cliExePathUtf8,
                    const std::string& argsUtf8,
                    std::string& err) {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  bool comInit = (hr == S_OK || hr == S_FALSE);
  void* hProc = nullptr;
  bool cancelled = false;
  bool ok = launchElevatedCli(nullptr, cliExePathUtf8, argsUtf8, hProc, err, cancelled);
  if (comInit) CoUninitialize();
  if (!ok) return false;
  return waitElevatedCliProcess(hProc, err, 25000);
}

namespace {
std::string sanitizeStatusVal(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c == '\r' || c == '\n' || c == '\0') continue;
    out.push_back(char(c));
  }
  return out;
}
}  // namespace

void writeServiceRuntimeStatus(const ServiceRuntimeStatus& st) {
  std::wstring dir = programDataDir();
  std::wstring path = dir + L"\\service.status";
  std::wstring tmp = dir + L"\\service.status.tmp";
  if (isReparsePoint(dir) || isReparsePoint(path) || isReparsePoint(tmp)) return;

  std::ostringstream oss;
  oss << "pid=" << (st.pid ? st.pid : uint32_t(GetCurrentProcessId())) << "\n";
  oss << "updatedTickMs=" << (st.updatedTickMs ? st.updatedTickMs : uint64_t(GetTickCount64())) << "\n";
  oss << "role=" << sanitizeStatusVal(st.role) << "\n";
  oss << "name=" << sanitizeStatusVal(st.name) << "\n";
  oss << "connected=" << (st.connected ? 1 : 0) << "\n";
  oss << "encrypted=" << (st.encrypted ? 1 : 0) << "\n";
  oss << "captureActive=" << (st.captureActive ? 1 : 0) << "\n";
  oss << "serverHost=" << sanitizeStatusVal(st.serverHost) << "\n";
  oss << "serverPort=" << st.serverPort << "\n";
  oss << "boundPort=" << st.boundPort << "\n";
  oss << "activeScreen=" << sanitizeStatusVal(st.activeScreen) << "\n";
  oss << "fingerprint=" << sanitizeStatusVal(st.fingerprint) << "\n";
  oss << "pin=" << sanitizeStatusVal(st.pin) << "\n";
  oss << "desktop=" << sanitizeStatusVal(st.desktop) << "\n";
  std::string clientsJoined;
  for (size_t i = 0; i < st.clients.size(); ++i) {
    if (i) clientsJoined.push_back('\t');
    clientsJoined += sanitizeStatusVal(st.clients[i]);
  }
  oss << "clients=" << clientsJoined << "\n";

  std::string data = oss.str();
  HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (f == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  BOOL ok = WriteFile(f, data.data(), DWORD(data.size()), &written, nullptr);
  CloseHandle(f);
  if (ok && written == data.size()) {
    MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
  } else {
    DeleteFileW(tmp.c_str());
  }
}

void clearServiceRuntimeStatus() {
  std::wstring path = programDataBase() + L"\\OpenSynergy\\service.status";
  if (!isReparsePoint(path)) DeleteFileW(path.c_str());
}

bool readServiceRuntimeStatus(ServiceRuntimeStatus& out) {
  out = ServiceRuntimeStatus{};
  std::wstring path = programDataBase() + L"\\OpenSynergy\\service.status";
  if (isReparsePoint(path)) return false;
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  char buf[8192] = {};
  DWORD got = 0;
  BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(f);
  if (!ok || got == 0) return false;

  std::istringstream iss(std::string(buf, size_t(got)));
  std::string line;
  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq);
    std::string v = line.substr(eq + 1);
    if (k == "pid") out.pid = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
    else if (k == "updatedTickMs") out.updatedTickMs = std::strtoull(v.c_str(), nullptr, 10);
    else if (k == "role") out.role = v;
    else if (k == "name") out.name = v;
    else if (k == "connected") out.connected = (v == "1");
    else if (k == "encrypted") out.encrypted = (v == "1");
    else if (k == "captureActive") out.captureActive = (v == "1");
    else if (k == "serverHost") out.serverHost = v;
    else if (k == "serverPort") out.serverPort = std::atoi(v.c_str());
    else if (k == "boundPort") out.boundPort = std::atoi(v.c_str());
    else if (k == "activeScreen") out.activeScreen = v;
    else if (k == "fingerprint") out.fingerprint = v;
    else if (k == "pin") out.pin = v;
    else if (k == "desktop") out.desktop = v;
    else if (k == "clients" && !v.empty()) {
      size_t pos = 0;
      while (pos <= v.size()) {
        size_t tab = v.find('\t', pos);
        std::string item = v.substr(pos, tab == std::string::npos ? std::string::npos : tab - pos);
        if (!item.empty()) out.clients.push_back(std::move(item));
        if (tab == std::string::npos) break;
        pos = tab + 1;
      }
    }
  }
  ULONGLONG nowTick = GetTickCount64();
  if (out.updatedTickMs == 0 || nowTick < out.updatedTickMs || nowTick - out.updatedTickMs > 12000ULL) {
    return false;
  }
  out.valid = !out.role.empty();
  return out.valid;
}

bool readNewServiceLogLines(uint64_t& offset, std::vector<std::string>& outLines, bool tailInitial) {
  outLines.clear();
  std::wstring path = programDataBase() + L"\\OpenSynergy\\service.log";
  if (isReparsePoint(path)) return false;
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER fsize{};
  if (!GetFileSizeEx(f, &fsize) || fsize.QuadPart <= 0) {
    CloseHandle(f);
    offset = 0;
    return false;
  }
  uint64_t total = uint64_t(fsize.QuadPart);
  if (total < offset) offset = 0;  // log rotated/truncated
  bool skipPartialFirst = false;
  if (tailInitial && offset == 0 && total > 8192ULL) {
    offset = total - 8192ULL;
    skipPartialFirst = true;
  }
  if (offset >= total) {
    CloseHandle(f);
    return false;
  }
  LARGE_INTEGER seekPos{};
  seekPos.QuadPart = LONGLONG(offset);
  if (!SetFilePointerEx(f, seekPos, nullptr, FILE_BEGIN)) {
    CloseHandle(f);
    return false;
  }
  DWORD toRead = DWORD(std::min<uint64_t>(total - offset, 65536ULL));
  std::string buf(size_t(toRead), '\0');
  DWORD got = 0;
  BOOL ok = ReadFile(f, &buf[0], toRead, &got, nullptr);
  CloseHandle(f);
  if (!ok || got == 0) return false;
  buf.resize(size_t(got));

  size_t lastNl = buf.rfind('\n');
  if (lastNl == std::string::npos) return false;
  offset += uint64_t(lastNl + 1);

  size_t pos = 0;
  if (skipPartialFirst) {
    size_t firstNl = buf.find('\n');
    if (firstNl != std::string::npos && firstNl <= lastNl) pos = firstNl + 1;
  }
  while (pos <= lastNl) {
    size_t nl = buf.find('\n', pos);
    if (nl == std::string::npos || nl > lastNl) break;
    std::string ln = buf.substr(pos, nl - pos);
    if (!ln.empty() && ln.back() == '\r') ln.pop_back();
    if (!ln.empty()) outLines.push_back(std::move(ln));
    pos = nl + 1;
  }
  return !outLines.empty();
}

std::string queryActiveInputDesktopNameUtf8() {
  HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (!d) return "";
  wchar_t buf[128] = {};
  DWORD needed = 0;
  std::string out;
  if (GetUserObjectInformationW(d, UOI_NAME, buf, sizeof(buf), &needed)) {
    out = wideToUtf8(buf);
  }
  CloseDesktop(d);
  return out;
}

}  // namespace osyn
