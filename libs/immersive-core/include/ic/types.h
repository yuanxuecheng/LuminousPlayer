#pragma once
#include "export.h"

#include <cstdint>
#include <string>

namespace ic {

// 容器类型（M01 探针输出）
enum class Container : uint8_t {
  Unknown = 0,
  Mp4,
  Mov,
  Mkv,
  Wav,
  Adm, // 未来：Audio Definition Model (BW64/ADM)
};

enum class TrackType : uint8_t { Unknown = 0, Audio, Video, Subtitle };

enum class Codec : uint8_t {
  Unknown = 0,
  Eac3,
  Ac3,
  TrueHd,
  Aac,
  Pcm,
  Flac,
  Opus,
  Vorbis,
  Hevc,
  H264,
  Av1,
  Vp9,
  Mpeg2,
};

// 探针结论可信度：容器级 + 码流级 + 第三方交叉验证一致才给 High（PRD §6.1.1）
enum class ProbeConfidence : uint8_t { Low = 0, Medium, High };

// 用户对引擎的选择（Auto = 走决策矩阵）
enum class EnginePreference : uint8_t { Auto = 0, Immersive, System };

// 实际生效的引擎：A = 自研渲染（Immersive），B = 系统渲染（System）
enum class EngineId : uint8_t { None = 0, A, B };

// TrueHD / MAT 三态，报告里不允许把 Maybe 写成 Yes（PRD §6.1.2）
enum class MatchLevel : uint8_t { No = 0, Maybe, Yes };

enum class SessionState : uint8_t { Idle = 0, Opening, Ready, Playing, Paused, Ended, Error };

ICORE_API const char* toString(Container v) noexcept;
ICORE_API const char* toString(TrackType v) noexcept;
ICORE_API const char* toString(Codec v) noexcept;
ICORE_API const char* toString(ProbeConfidence v) noexcept;
ICORE_API const char* toString(EngineId v) noexcept;
ICORE_API const char* toString(EnginePreference v) noexcept;
ICORE_API const char* toString(MatchLevel v) noexcept;
ICORE_API const char* toString(SessionState v) noexcept;

ICORE_API Container containerFromName(const std::string& name) noexcept;
ICORE_API Codec codecFromName(const std::string& name) noexcept;

} // namespace ic