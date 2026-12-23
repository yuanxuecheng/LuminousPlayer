#include "ic/decision.h"

namespace ic {
namespace {
constexpr const char* kForcedA = "engine.reason.forcedA";
constexpr const char* kForcedB = "engine.reason.forcedB";
constexpr const char* kTrueHdMkv = "engine.reason.truehd_mkv";
constexpr const char* kMatBed = "engine.reason.mat_bed";
constexpr const char* kJoc = "engine.reason.joc";
constexpr const char* kJocMissing = "engine.reason.joc_renderer_missing";
constexpr const char* kLowChannels = "engine.reason.low_channels";
constexpr const char* kLegacyOs = "engine.reason.legacy_os";
constexpr const char* kShortClip = "engine.reason.short_clip";
constexpr const char* kDefault = "engine.reason.default";
} // namespace

bool isProcessTapSupported(int osMajor, int osMinor) noexcept {
  return osMajor > 14 || (osMajor == 14 && osMinor >= 2);
}

bool containerSupportsSystemEngine(Container c) noexcept {
  return c == Container::Mp4 || c == Container::Mov;
}

Decision decideEngine(const DecisionInput& in) {
  Decision d;

  // R1 · 用户强制
  if (in.userPreference == EnginePreference::Immersive) {
    d.recommended = EngineId::A;
    d.reasonKey = kForcedA;
    d.ruleId = 1;
    return d;
  }
  if (in.userPreference == EnginePreference::System) {
    d.recommended = EngineId::B;
    d.reasonKey = kForcedB;
    d.ruleId = 1;
    if (!containerSupportsSystemEngine(in.container)) d.warnings.push_back("E_ENGINE_B_MKV");
    return d;
  }

  // R2 · MKV + TrueHD 只能走 A
  if (in.container == Container::Mkv && in.acodec == Codec::TrueHd) {
    d.recommended = EngineId::A;
    d.reasonKey = kTrueHdMkv;
    d.ruleId = 2;
    if (in.hasMAT) d.warnings.push_back("E_MAT_UNSUPPORTED");
    return d;
  }

  // R3 · hasMAT → A，并提示仅 bed 层分析
  if (in.hasMAT) {
    d.recommended = EngineId::A;
    d.reasonKey = kMatBed;
    d.ruleId = 3;
    d.warnings.push_back("E_MAT_UNSUPPORTED");
    return d;
  }

  // R4 · JOC + 渲染器可用 → A
  if (in.hasJOC && in.jocRendererAvailable) {
    d.recommended = EngineId::A;
    d.reasonKey = kJoc;
    d.ruleId = 4;
    return d;
  }

  // R5 · JOC 但渲染器不可用 → 若 MP4/MOV 走 B 对照；否则保留 A 并告警
  if (in.hasJOC && !in.jocRendererAvailable) {
    d.reasonKey = kJocMissing;
    d.ruleId = 5;
    d.warnings.push_back("E_JOC_UNSUPPORTED");
    if (containerSupportsSystemEngine(in.container)) {
      d.recommended = EngineId::B;
    } else {
      d.recommended = EngineId::A;
      d.warnings.push_back("WARN_ENGINE_B_UNSUPPORTED");
    }
    return d;
  }

  // R6 · 设备通道不足 6 → B + 强提示（MKV 无法走 B，则保持 A 并告警）
  if (in.deviceChannels > 0 && in.deviceChannels < 6) {
    d.reasonKey = kLowChannels;
    d.ruleId = 6;
    d.warnings.push_back("WARN_LOW_DEVICE_CHANNELS");
    if (containerSupportsSystemEngine(in.container)) {
      d.recommended = EngineId::B;
    } else {
      d.recommended = EngineId::A;
      d.warnings.push_back("WARN_ENGINE_B_UNSUPPORTED");
    }
    return d;
  }

  // R7 · 系统版本 < 14.2 → B 且关闭 Tap
  if (!isProcessTapSupported(in.osMajor, in.osMinor)) {
    d.recommended = EngineId::B;
    d.reasonKey = kLegacyOs;
    d.ruleId = 7;
    d.warnings.push_back("WARN_TAP_UNAVAILABLE");
    if (!containerSupportsSystemEngine(in.container)) {
      d.recommended = EngineId::A;
      d.warnings.push_back("WARN_ENGINE_B_UNSUPPORTED");
    }
    return d;
  }

  // R8 · 短片段且无 Atmos → B
  if (in.durationSec > 0.0 && in.durationSec < 30.0 && !in.hasJOC && !in.hasMAT &&
      containerSupportsSystemEngine(in.container)) {
    d.recommended = EngineId::B;
    d.reasonKey = kShortClip;
    d.ruleId = 8;
    return d;
  }

  // R9 · 其他 → A
  d.recommended = EngineId::A;
  d.reasonKey = kDefault;
  d.ruleId = 9;
  return d;
}

std::string reasonTextZh(const std::string& key) {
  if (key == kForcedA) return "已按你的设置强制使用 Engine A";
  if (key == kForcedB) return "已按你的设置强制使用 Engine B";
  if (key == kTrueHdMkv) return "TrueHD/MKV 只能由自研链路解码";
  if (key == kMatBed) return "检测到 TrueHD+Atmos，自研链路可分析 bed 层";
  if (key == kJoc) return "检测到 JOC 对象流，Engine A 可渲染并逐通道分析";
  if (key == kJocMissing) return "自研渲染器不可用，建议系统渲染对照";
  if (key == kLowChannels) return "当前输出不足 6 通道，无法体现多音箱效果";
  if (key == kLegacyOs) return "系统版本不支持进程音频捕获";
  if (key == kShortClip) return "短片段快速试听用系统链路更快";
  if (key == kDefault) return "默认走可分析链路";
  return key;
}

} // namespace ic