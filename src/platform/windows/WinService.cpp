// Windows LocalSystem service support for OpenSynergy.
//
// Why this exists:
//   Windows isolates the lock screen, login screen, and UAC prompts on the
//   secure desktop ("WinSta0\Winlogon"). A normal user process (even elevated
//   to Administrator) cannot call SendInput, SetCursorPos, or install input
//   hooks on Winlogon.
//
// How this works (same architecture as Synergy/Barrier/Deskflow):
//   1. A Windows Service ("OpenSynergy") runs in Session 0 as LocalSystem.
//   2. The service duplicates its own SYSTEM token, sets TokenSessionId to
//      WTSGetActiveConsoleSessionId(), and launches:
//        open-synergy-cli.exe --service-worker --config <path> --stop-event <ev>
//      inside the active interactive session.
//   3. Inside that worker process, WinPlatform automatically attaches its input
//      thread (and capture hook thread) to whichever desktop is active
//      (Default <-> Winlogon <-> Screen-saver) via OpenInputDesktop +
//      SetThreadDesktop, so mouse/keyboard control keeps working while locked.
//   4. When the active console session changes or the service stops, the
//      service signals the stop event and cleans up / respawns the worker.
//
// Compatible with Windows 7 SP1 x86 (uses only Win2k/XP/Vista+ APIs).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "WinService.h"
#include "Logger.h"
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>

namespace osyn {
namespace {

constexpr const wchar_t* kServiceName = L"OpenSynergy";
constexpr const wchar_t* kServiceDisplayName = L"OpenSynergy Lock-Screen Service";
constexpr const wchar_t* kServiceDesc =
    L"Enables OpenSynergy keyboard/mouse sharing on the Windows lock screen, login screen, and UAC prompts.";
constexpr const wchar_t* kRegKey = L"Software\\OpenSynergy";
constexpr const wchar_t* kRegConfigVal = L"ConfigPath";

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  if (need <= 0) return L"";
  std::wstring out(size_t(need), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &out[0], need);
  return out;
}

std::string wideToUtf8(const std::wstring& w) {
  if (w.empty()) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  if (need <= 0) return "";
  std::string out(size_t(need), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &out[0], need, nullptr, nullptr);
  return out;
}

std::wstring getSelfExePath() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

std::wstring dirOf(const std::wstring& p) {
  size_t pos = p.find_last_of(L"\\/");
  return pos == std::wstring::npos ? L"" : p.substr(0, pos);
}

std::wstring programDataDir() {
  wchar_t buf[MAX_PATH] = {};
  DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
  std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : L"C:\\ProgramData";
  std::wstring dir = base + L"\\OpenSynergy";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

std::string winErrStr(const char* prefix, DWORD err) {
  char buf[128];
  std::snprintf(buf, sizeof(buf), "%s (error %lu)", prefix, static_cast<unsigned long>(err));
  return buf;
}

// ---- Global service state ----
SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_serviceStatus{};
HANDLE g_svcStopEvent = nullptr;
HANDLE g_sessionChangeEvent = nullptr;

void reportStatus(DWORD state, DWORD win32Exit = NO_ERROR, DWORD waitHint = 0) {
  static DWORD checkPoint = 1;
  g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_serviceStatus.dwCurrentState = state;
  g_serviceStatus.dwWin32ExitCode = win32Exit;
  g_serviceStatus.dwWaitHint = waitHint;
  if (state == SERVICE_START_PENDING) {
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
    case SERVICE_CONTROL_SHUTDOWN:
      reportStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
      if (g_svcStopEvent) SetEvent(g_svcStopEvent);
      return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
      if (eventType == WTS_CONSOLE_CONNECT || eventType == WTS_CONSOLE_DISCONNECT ||
          eventType == WTS_SESSION_LOGON || eventType == WTS_SESSION_LOGOFF ||
          eventType == WTS_SESSION_LOCK || eventType == WTS_SESSION_UNLOCK) {
        if (g_sessionChangeEvent) SetEvent(g_sessionChangeEvent);
      }
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void enablePrivilege(HANDLE tok, const wchar_t* name) {
  LUID luid{};
  if (!LookupPrivilegeValueW(nullptr, name, &luid)) return;
  TOKEN_PRIVILEGES tp{};
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Luid = luid;
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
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
  enablePrivilege(selfTok, SE_TCB_NAME);
  enablePrivilege(selfTok, SE_ASSIGNPRIMARYTOKEN_NAME);
  enablePrivilege(selfTok, SE_INCREASE_QUOTA_NAME);

  HANDLE workerTok = nullptr;
  BOOL dupOk = DuplicateTokenEx(selfTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                                TokenPrimary, &workerTok);
  CloseHandle(selfTok);
  if (!dupOk) {
    OSYN_LOGE(winErrStr("DuplicateTokenEx failed", GetLastError()));
    return false;
  }

  if (!SetTokenInformation(workerTok, TokenSessionId, &sessionId, sizeof(sessionId))) {
    OSYN_LOGE(winErrStr("SetTokenInformation(TokenSessionId) failed", GetLastError()));
    CloseHandle(workerTok);
    return false;
  }

  std::wstring workDir = dirOf(exePath);
  std::wstring cmd = L"\"" + exePath + L"\" --service-worker --stop-event \"" + stopEventName + L"\"";
  if (!configPathUtf8.empty()) {
    cmd += L" --config \"" + utf8ToWide(configPathUtf8) + L"\"";
  }

  // Try WinSta0\Default first; if unavailable (e.g. early boot pre-logon), try Winlogon.
  const wchar_t* desktops[] = {L"winsta0\\default", L"winsta0\\winlogon"};
  bool launched = false;
  DWORD lastErr = 0;
  for (const wchar_t* desk : desktops) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = const_cast<LPWSTR>(desk);
    std::wstring cmdBuf = cmd;
    if (CreateProcessAsUserW(workerTok, exePath.c_str(), &cmdBuf[0],
                             nullptr, nullptr, FALSE,
                             CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS,
                             nullptr, workDir.empty() ? nullptr : workDir.c_str(),
                             &si, &outPi)) {
      launched = true;
      OSYN_LOGI("service worker launched in session " + std::to_string(sessionId) +
                " (pid " + std::to_string(outPi.dwProcessId) + ")");
      break;
    }
    lastErr = GetLastError();
  }
  CloseHandle(workerTok);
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
  g_statusHandle = RegisterServiceCtrlHandlerExW(kServiceName, serviceCtrlHandler, nullptr);
  if (!g_statusHandle) return;
  reportStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

  g_svcStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_sessionChangeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!g_svcStopEvent || !g_sessionChangeEvent) {
    reportStatus(SERVICE_STOPPED, GetLastError());
    return;
  }

  std::wstring exePath = getSelfExePath();
  reportStatus(SERVICE_RUNNING);
  OSYN_LOGI("OpenSynergy service started (config: " + loadServiceConfigPath() + ")");

  HANDLE workerProc = nullptr;
  HANDLE workerStopEv = nullptr;
  DWORD workerSession = 0xFFFFFFFFu;
  DWORD seq = 0;

  while (WaitForSingleObject(g_svcStopEvent, 0) != WAIT_OBJECT_0) {
    DWORD activeSession = WTSGetActiveConsoleSessionId();

    // Check whether existing worker exited on its own.
    if (workerProc && WaitForSingleObject(workerProc, 0) == WAIT_OBJECT_0) {
      OSYN_LOGW("service worker exited; restarting soon");
      stopWorker(workerProc, workerStopEv);
      workerSession = 0xFFFFFFFFu;
      if (WaitForSingleObject(g_svcStopEvent, 1000) == WAIT_OBJECT_0) break;
    }

    // Session changed (logout, login, fast user switching).
    if (workerProc && activeSession != workerSession) {
      OSYN_LOGI("active console session changed: " + std::to_string(workerSession) +
                " -> " + std::to_string(activeSession));
      stopWorker(workerProc, workerStopEv);
      workerSession = 0xFFFFFFFFu;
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
        PROCESS_INFORMATION pi{};
        std::string cfgPath = loadServiceConfigPath();
        if (spawnWorkerInSession(activeSession, exePath, cfgPath, evName, pi)) {
          CloseHandle(pi.hThread);
          workerProc = pi.hProcess;
          workerStopEv = ev;
          workerSession = activeSession;
        } else {
          CloseHandle(ev);
          if (WaitForSingleObject(g_svcStopEvent, 2000) == WAIT_OBJECT_0) break;
        }
      }
    }

    // Wait for stop, session change, worker exit, or periodic poll (2s).
    HANDLE waits[3];
    DWORD nWaits = 0;
    waits[nWaits++] = g_svcStopEvent;
    waits[nWaits++] = g_sessionChangeEvent;
    if (workerProc) waits[nWaits++] = workerProc;
    WaitForMultipleObjects(nWaits, waits, FALSE, 2000);
  }

  OSYN_LOGI("OpenSynergy service stopping");
  stopWorker(workerProc, workerStopEv);
  CloseHandle(g_sessionChangeEvent);
  CloseHandle(g_svcStopEvent);
  g_sessionChangeEvent = nullptr;
  g_svcStopEvent = nullptr;
  reportStatus(SERVICE_STOPPED, NO_ERROR);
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
  std::wstring logPath = programDataDir() + L"\\service.log";
  std::string tagStr = tag ? tag : "svc";
  Logger::instance().setSink([logPath, tagStr](const std::string& line) {
    std::lock_guard<std::mutex> lk(mu);
    // Rotate roughly above 1 MB.
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    std::ios::openmode mode = std::ios::app;
    if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &fad)) {
      if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > 1024 * 1024) {
        mode = std::ios::trunc;
      }
    }
    HANDLE f = CreateFileW(logPath.c_str(),
                           (mode == std::ios::trunc) ? GENERIC_WRITE : FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           (mode == std::ios::trunc) ? CREATE_ALWAYS : OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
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
  std::wstring exeW = cliExePathUtf8.empty() ? getSelfExePath() : utf8ToWide(cliExePathUtf8);
  if (exeW.empty()) {
    err = "cannot determine CLI executable path";
    return false;
  }
  if (!configPathUtf8.empty()) {
    // Copy config into %ProgramData%\OpenSynergy\open-synergy.conf (pure ASCII
    // path readable by LocalSystem even before logon or with non-ASCII usernames).
    std::wstring srcW = utf8ToWide(configPathUtf8);
    std::wstring dstW = programDataDir() + L"\\open-synergy.conf";
    std::string finalCfg = configPathUtf8;
    if (CopyFileW(srcW.c_str(), dstW.c_str(), FALSE)) {
      finalCfg = wideToUtf8(dstW);
    }
    if (!saveServiceConfigPath(finalCfg, err)) return false;
  }

  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
  if (!scm) {
    err = winErrStr("OpenSCManager failed (administrator rights required)", GetLastError());
    return false;
  }

  std::wstring binPath = L"\"" + exeW + L"\" --service";
  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
  if (svc) {
    // Stop first so the updated binary path/config takes effect cleanly.
    std::string stopErr;
    stopServiceHandle(svc, stopErr);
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
  waitForServiceState(svc, SERVICE_RUNNING, 7000);
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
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
  stopServiceHandle(svc, stopErr);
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
  } else {
    waitForServiceState(svc, SERVICE_RUNNING, 7000);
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

bool runElevatedCli(const std::string& cliExePathUtf8,
                    const std::string& argsUtf8,
                    std::string& err) {
  std::wstring exe = utf8ToWide(cliExePathUtf8);
  std::wstring args = utf8ToWide(argsUtf8);
  std::wstring dir = dirOf(exe);
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = exe.c_str();
  sei.lpParameters = args.c_str();
  sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) {
    DWORD e = GetLastError();
    err = (e == ERROR_CANCELLED) ? "cancelled by user" : winErrStr("UAC elevation failed", e);
    return false;
  }
  if (!sei.hProcess) return true;
  WaitForSingleObject(sei.hProcess, 15000);
  DWORD code = 1;
  GetExitCodeProcess(sei.hProcess, &code);
  CloseHandle(sei.hProcess);
  if (code != 0) {
    err = "service command exited with code " + std::to_string(code);
    return false;
  }
  return true;
}

}  // namespace osyn
