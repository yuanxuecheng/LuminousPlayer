#pragma once
#include "export.h"
#include "types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ic {

struct TrackInfo {
  int index = -1;
  TrackType type = TrackType::Unknown;
  Codec codec = Codec::Unknown;
  std::string codecName; // ffprobe codec_name 原文
  std::string profile;   // 例如 "Dolby Digital Plus + Dolby Atmos"
  std::string codecTag;  // 例如 "ec-3" / "mlpa"
  int sampleRate = 0;
  int channels = 0;
  int bitsPerSample = 0;
  std::string layoutName;      // "5.1" / "7.1" ...
  uint64_t channelMask = 0;    // dwChannelMask，未知为 0
  bool hasJOC = false;         // ✅/🟡 由探针三级交叉验证得出（PRD §6.1.1）
  // ---- JOC 证据明细（PRD §6.1.1 三级交叉验证：容器级 dec3 + 码流级 addbsi 交叉核对）----
  bool jocBitstreamChecked = false; // 码流级是否实际解析到 E-AC-3 syncframe
  bool jocBitstreamJoc = false;     // 码流级确认：flag_ec3_extension_type_a=1 且索引 1..16
  bool jocDec3Present = false;      // 容器级 dec3 / MKV CodecPrivate 是否解析到
  bool jocDec3Joc = false;          // 容器级 dec3 是否声明 JOC 扩展
  bool jocCrossVerified = false;    // 码流级与容器级结论一致（可信度可升至 HIGH）
  int jocComplexityIndex = -1;      // complexity_index_type_a（码流级优先，其次 dec3；未知 -1）
  MatchLevel hasMAT = MatchLevel::No; // TrueHD+MAT 三态（PRD §6.1.2）
  std::string language;
  std::string title;
  int64_t bitrate = 0;
  double durationSec = 0.0;
  bool isDefault = false;
  int64_t streamIndex = -1; // 容器内绝对流索引（ffprobe index）
};

struct Warning {
  std::string code;    // 错误码 / i18n key（PRD §9）
  std::string message; // 面向开发者的简述；UI 文案走 i18n
};

struct MediaInfo {
  std::string path;
  Container container = Container::Unknown;
  std::string formatName;
  std::string formatLongName;
  double durationSec = 0.0;
  int64_t sizeBytes = 0;
  int64_t bitrate = 0;
  std::vector<TrackInfo> tracks;
  ProbeConfidence conf = ProbeConfidence::Low;
  std::vector<Warning> warnings;

  const TrackInfo* firstAudio() const noexcept {
    for (const auto& t : tracks)
      if (t.type == TrackType::Audio) return &t;
    return nullptr;
  }
  const TrackInfo* firstVideo() const noexcept {
    for (const auto& t : tracks)
      if (t.type == TrackType::Video) return &t;
    return nullptr;
  }
  int trackCount(TrackType t) const noexcept {
    int n = 0;
    for (const auto& tr : tracks)
      if (tr.type == t) ++n;
    return n;
  }
};

} // namespace ic