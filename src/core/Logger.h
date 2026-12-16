#pragma once
#include <functional>
#include <mutex>
#include <string>

namespace osyn {

// Thread-safe logger: stderr by default, optional sink (GUI log pane).
class Logger {
 public:
  using Sink = std::function<void(const std::string&)>;
  static Logger& instance();
  void setSink(Sink s);
  void log(const std::string& line);
  void info(const std::string& msg) { log("[info] " + msg); }
  void warn(const std::string& msg) { log("[warn] " + msg); }
  void error(const std::string& msg) { log("[error] " + msg); }
 private:
  Logger() = default;
  std::mutex mu_;
  Sink sink_;
};

#define OSYN_LOGI ::osyn::Logger::instance().info
#define OSYN_LOGW ::osyn::Logger::instance().warn
#define OSYN_LOGE ::osyn::Logger::instance().error

}  // namespace osyn
