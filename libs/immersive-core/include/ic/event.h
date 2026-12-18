#pragma once
#include "export.h"

#include <cstdint>
#include <string>

namespace ic {

enum class EventType : uint8_t {
  Opened = 0,     // 打开流程结束（成功）
  ProbeReady,     // 探针结果就绪
  Playing,
  Paused,
  Ended,
  WarningRaised,  // code = 警告码 / i18n key（不致命）
  ErrorRaised,    // code = 错误码（PRD §9）
  EngineSwitched,
  Seeked,
  StateChanged,
};

struct Event {
  EventType type = EventType::Opened;
  int64_t ptsUs = 0;
  std::string code;
  std::string msg;
};

ICORE_API const char* toString(EventType t) noexcept;

} // namespace ic