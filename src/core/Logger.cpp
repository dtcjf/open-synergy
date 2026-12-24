#include "Logger.h"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace osyn {
namespace {

constexpr size_t kMaxHistoryLines = 4000;
thread_local int t_sinkDepth = 0;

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
  auto totalMs = duration_cast<milliseconds>(now.time_since_epoch()).count();
  long long sec = totalMs / 1000;
  long long ms = totalMs % 1000;
  if (ms < 0) {
    ms += 1000;
    --sec;
  }
  std::time_t tt = static_cast<std::time_t>(sec);
  std::tm tmBuf{};
#ifdef _WIN32
  localtime_s(&tmBuf, &tt);
#else
  localtime_r(&tt, &tmBuf);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d ",
                tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, int(ms));
  return buf;
}

std::string sanitizeForLog(const std::string& msg) {
  std::string out;
  out.reserve(msg.size());
  for (char c : msg) {
    if (c == '\0') out.push_back(' ');
    else out.push_back(c);
  }
  return out;
}

}  // namespace

Logger& Logger::instance() {
  static Logger l;
  return l;
}

void Logger::setSink(Sink s) {
  std::unique_lock<std::mutex> lk(mu_);
  sink_ = std::move(s);
  // Wait for any in-flight sink invocations on other threads so callers can safely
  // tear down UI objects immediately after setSink(nullptr).
  if (t_sinkDepth == 0) {
    sinkCv_.wait(lk, [&] { return activeSinks_ == 0; });
  }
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
    line += sanitizeForLog(msg);
    if (history_.size() >= kMaxHistoryLines) history_.pop_front();
    history_.push_back(line);
    if (sink_) {
      s = sink_;
      ++activeSinks_;
    }
  }
  {
    std::lock_guard<std::mutex> elk(stderrMu_);
    std::fwrite(line.data(), 1, line.size(), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
  }
  if (s) {
    struct Guard {
      Logger* self;
      ~Guard() {
        --t_sinkDepth;
        std::lock_guard<std::mutex> lk(self->mu_);
        if (--self->activeSinks_ == 0) self->sinkCv_.notify_all();
      }
    };
    ++t_sinkDepth;
    Guard g{this};
    s(line);
  }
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
  out.flush();
  if (!out) {
    err = "write failed: " + utf8Path;
    return false;
  }
  out.close();
  if (!out) {
    err = "close failed: " + utf8Path;
    return false;
  }
  return true;
}

}  // namespace osyn
