#pragma once
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32

namespace osyn {

enum class ServiceState {
  NotInstalled,
  Stopped,
  Running,
  Other,
};

struct ServiceRuntimeStatus {
  bool valid = false;
  uint32_t pid = 0;
  uint64_t updatedTickMs = 0;
  std::string role;          // "server" or "client"
  std::string name;
  bool connected = false;
  bool encrypted = false;
  bool captureActive = false;
  std::string serverHost;
  int serverPort = 24800;
  int boundPort = 24800;
  std::string activeScreen;
  std::vector<std::string> clients;
  std::string fingerprint;
  std::string pin;
  std::string desktop;
};

// Query the status of the "OpenSynergy" LocalSystem lock-screen service.
ServiceState queryWindowsServiceState();

// Install (or update binary path / config path of) the "OpenSynergy" Windows
// service running as LocalSystem (auto-start) and start it. Requires Admin.
bool installWindowsService(const std::string& cliExePathUtf8,
                           const std::string& configPathUtf8,
                           std::string& err);

// Stop (if running) and delete the "OpenSynergy" Windows service. Requires Admin.
bool uninstallWindowsService(std::string& err);

bool startWindowsService(std::string& err);
bool stopWindowsService(std::string& err);
bool restartWindowsService(std::string& err);

// Config path recorded in HKLM\Software\OpenSynergy\ConfigPath (or fallback
// under %ProgramData%\OpenSynergy\open-synergy.conf).
std::string loadServiceConfigPath();
bool saveServiceConfigPath(const std::string& configPathUtf8, std::string& err);

// Redirect OSYN_LOG* output to %ProgramData%\OpenSynergy\service.log (rotating).
void setupServiceFileLogging(const char* tag);

// Entry point for `open-synergy-cli.exe --service` (Session 0 SCM dispatcher).
int runWindowsServiceMain();

// True if the current process token is already elevated (Administrator).
bool isProcessElevated();

// Escape one command-line argument according to Windows CommandLineToArgvW rules.
std::string quoteWindowsArgUtf8(const std::string& arg);

// Launch the CLI binary elevated via UAC ("runas") or CreateProcessW if already elevated.
// Must be called from a COM STA UI thread (e.g., WinMain thread); wait on outProcHandle
// using waitElevatedCliProcess() on a background thread.
bool launchElevatedCli(void* ownerHwnd,
                       const std::string& cliExePathUtf8,
                       const std::string& argsUtf8,
                       void*& outProcHandle,
                       std::string& err,
                       bool& cancelled);

// Wait for a process handle returned by launchElevatedCli() and close it.
// Uses only kernel32 APIs (safe to invoke on a worker thread).
bool waitElevatedCliProcess(void* procHandle, std::string& err, int timeoutMs = 25000);

// Synchronous helper (STA COM + SEE_MASK_NOASYNC safe).
bool runElevatedCli(const std::string& cliExePathUtf8,
                    const std::string& argsUtf8,
                    std::string& err);

// Persist/read detailed error text from elevated CLI service operations.
void recordServiceLastError(const std::string& err);
std::string readServiceLastError();

// Atomic runtime status snapshot (%ProgramData%\OpenSynergy\service.status)
// and incremental log tailing (%ProgramData%\OpenSynergy\service.log).
void writeServiceRuntimeStatus(const ServiceRuntimeStatus& st);
void clearServiceRuntimeStatus();
bool readServiceRuntimeStatus(ServiceRuntimeStatus& out);
bool readNewServiceLogLines(uint64_t& offset, std::vector<std::string>& outLines, bool tailInitial = false);

// Query the currently active input desktop name (e.g. "Default", "Winlogon").
std::string queryActiveInputDesktopNameUtf8();

}  // namespace osyn

#endif  // _WIN32
