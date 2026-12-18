#include "lp/log.h"

#include <cstdio>
#include <mutex>

namespace lp {
namespace {
LogLevel gLevel = LogLevel::Info;
std::mutex gMutex;
const char* levelName(LogLevel lv) {
  switch (lv) {
    case LogLevel::Trace: return "TRACE";
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Error: return "ERROR";
    default: return "OFF";
  }
}
} // namespace

void setLogLevel(LogLevel lv) noexcept { gLevel = lv; }
LogLevel logLevel() noexcept { return gLevel; }

void log(LogLevel lv, const char* module, const std::string& msg) {
  if (lv < gLevel || lv == LogLevel::Off) return;
  std::lock_guard<std::mutex> g(gMutex);
  std::fprintf(stderr, "[%s][%s] %s\n", levelName(lv), module ? module : "-", msg.c_str());
  std::fflush(stderr);
}

} // namespace lp