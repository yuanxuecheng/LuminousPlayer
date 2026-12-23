#pragma once
#include "export.h"
#include "types.h"

#include <string>
#include <vector>

namespace ic {

// PRD §4.1 决策输入
struct DecisionInput {
  EnginePreference userPreference = EnginePreference::Auto;
  Container container = Container::Unknown;
  Codec acodec = Codec::Unknown;
  bool hasJOC = false;
  bool hasMAT = false;
  int deviceChannels = 0;
  int osMajor = 14; // macOS 主版本；mock/Windows 默认按 14.2 能力评估
  int osMinor = 2;
  bool tapPermission = false;
  bool jocRendererAvailable = false;
  double durationSec = 0.0;
};

struct Decision {
  EngineId recommended = EngineId::A;
  std::string reasonKey;    // i18n key，例如 "engine.reason.joc"
  std::vector<std::string> warnings; // 警告码，例如 "E_JOC_UNSUPPORTED" / "WARN_DEVICE_CHANNELS"
  int ruleId = 9;           // 命中的规则编号（1..9），便于日志与测试断言
};

// PRD §4.2 规则表 R1–R9，自上而下首个命中生效。
ICORE_API Decision decideEngine(const DecisionInput& in);

// 面向用户的中文理由文案（PRD 规则表原文），按 reasonKey 查表；未知 key 返回 key 本身。
ICORE_API std::string reasonTextZh(const std::string& reasonKey);

// 系统是否具备进程音频捕获能力（macOS ≥ 14.2）
ICORE_API bool isProcessTapSupported(int osMajor, int osMinor) noexcept;

// 容器是否支持 Engine B（仅 MP4 / MOV）
ICORE_API bool containerSupportsSystemEngine(Container c) noexcept;

} // namespace ic