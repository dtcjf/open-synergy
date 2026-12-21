#pragma once
#include <string>

#ifdef _WIN32

namespace osyn {

enum class ServiceState {
  NotInstalled,
  Stopped,
  Running,
  Other,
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

// Launch the same binary elevated via UAC ("runas") and wait for exit code.
// Returns true if the elevated process exited with code 0.
bool runElevatedCli(const std::string& cliExePathUtf8,
                    const std::string& argsUtf8,
                    std::string& err);

}  // namespace osyn

#endif  // _WIN32
