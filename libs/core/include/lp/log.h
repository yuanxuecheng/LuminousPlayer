#pragma once
#include <string>

// 极简日志：级别 + 模块前缀，写到 stderr；GUI 可接管 sink。
namespace lp {

enum class LogLevel : int { Trace = 0, Debug, Info, Warn, Error, Off };

void setLogLevel(LogLevel lv) noexcept;
LogLevel logLevel() noexcept;
void log(LogLevel lv, const char* module, const std::string& msg);

inline void logInfo(const char* module, const std::string& msg) { log(LogLevel::Info, module, msg); }
inline void logWarn(const char* module, const std::string& msg) { log(LogLevel::Warn, module, msg); }
inline void logError(const char* module, const std::string& msg) { log(LogLevel::Error, module, msg); }

} // namespace lp