#include "Logger.h"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace osyn {
namespace {

constexpr size_t kMaxHistoryLines = 4000;

const char* levelTag(LogLevel lvl) {
  switch (lvl) {
    case LogLevel::Debug: return "[debug] ";
    case LogLevel::Info:  return "[info] ";
    case LogLevel::Warn:  return "[warn] ";
    case LogLevel::Error: return "[error] ";
  }
  return "[info] ";
}

std::string formatTimestamp() {
  using namespace std::chrono;
  auto now = system_clock::now();
  auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
  std::time_t tt = system_clock::to_time_t(now);
  std::tm tmBuf{};
#ifdef _WIN32
  localtime_s(&tmBuf, &tt);
#else
  localtime_r(&tt, &tmBuf);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d ",
                tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, int(ms.count()));
  return buf;
}

}  // namespace

Logger& Logger::instance() {
  static Logger l;
  return l;
}

void Logger::setSink(Sink s) {
  std::lock_guard<std::mutex> lk(mu_);
  sink_ = std::move(s);
}

void Logger::setMinLevel(LogLevel lvl) {
  std::lock_guard<std::mutex> lk(mu_);
  minLevel_ = lvl;
}

LogLevel Logger::minLevel() const {
  std::lock_guard<std::mutex> lk(mu_);
  return minLevel_;
}

void Logger::setIncludeTimestamp(bool enable) {
  std::lock_guard<std::mutex> lk(mu_);
  includeTimestamp_ = enable;
}

void Logger::log(LogLevel lvl, const std::string& msg) {
  Sink s;
  std::string line;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (int(lvl) < int(minLevel_)) return;
    if (includeTimestamp_) line = formatTimestamp();
    line += levelTag(lvl);
    line += msg;
    if (history_.size() >= kMaxHistoryLines) history_.pop_front();
    history_.push_back(line);
    s = sink_;
  }
  std::fprintf(stderr, "%s\n", line.c_str());
  std::fflush(stderr);
  if (s) s(line);
}

std::vector<std::string> Logger::recentLines() const {
  std::lock_guard<std::mutex> lk(mu_);
  return std::vector<std::string>(history_.begin(), history_.end());
}

bool Logger::exportToFile(const std::string& utf8Path, std::string& err) const {
  auto lines = recentLines();
  std::ofstream out(std::filesystem::u8path(utf8Path), std::ios::binary | std::ios::trunc);
  if (!out) {
    err = "cannot open log export path: " + utf8Path;
    return false;
  }
  for (const auto& l : lines) {
    out << l << "\n";
  }
  if (!out) {
    err = "write failed: " + utf8Path;
    return false;
  }
  return true;
}

}  // namespace osyn
