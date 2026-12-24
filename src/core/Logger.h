#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace osyn {

enum class LogLevel : int { Debug = 0, Info = 1, Warn = 2, Error = 3 };

// Thread-safe logger: stderr by default, optional sink (GUI log pane),
// timestamps, level filter, and in-memory ring buffer for diagnostic export.
class Logger {
 public:
  using Sink = std::function<void(const std::string&)>;
  static Logger& instance();
  // Replaces sink and waits for any in-flight invocations of the previous sink to complete.
  void setSink(Sink s);
  void setMinLevel(LogLevel lvl);
  LogLevel minLevel() const;
  void setIncludeTimestamp(bool enable);
  void log(LogLevel lvl, const std::string& msg);
  void log(const std::string& line) { log(LogLevel::Info, line); }
  void debug(const std::string& msg) { log(LogLevel::Debug, msg); }
  void info(const std::string& msg) { log(LogLevel::Info, msg); }
  void warn(const std::string& msg) { log(LogLevel::Warn, msg); }
  void error(const std::string& msg) { log(LogLevel::Error, msg); }
  std::vector<std::string> recentLines() const;
  bool exportToFile(const std::string& utf8Path, std::string& err) const;

 private:
  Logger() = default;
  mutable std::mutex mu_;
  std::condition_variable sinkCv_;
  Sink sink_;
  size_t activeSinks_ = 0;
  std::mutex stderrMu_;
  LogLevel minLevel_ = LogLevel::Info;
  bool includeTimestamp_ = true;
  std::deque<std::string> history_;
};

#define OSYN_LOGD ::osyn::Logger::instance().debug
#define OSYN_LOGI ::osyn::Logger::instance().info
#define OSYN_LOGW ::osyn::Logger::instance().warn
#define OSYN_LOGE ::osyn::Logger::instance().error

}  // namespace osyn
