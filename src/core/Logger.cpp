#include "Logger.h"
#include <cstdio>

namespace osyn {
Logger& Logger::instance() { static Logger l; return l; }
void Logger::setSink(Sink s) { std::lock_guard<std::mutex> lk(mu_); sink_ = std::move(s); }
void Logger::log(const std::string& line) {
  Sink s;
  { std::lock_guard<std::mutex> lk(mu_); s = sink_; }
  std::fprintf(stderr, "%s\n", line.c_str());
  std::fflush(stderr);
  if (s) s(line);
}
}  // namespace osyn
