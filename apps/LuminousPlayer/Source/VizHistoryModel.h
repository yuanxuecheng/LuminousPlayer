#pragma once
// M21：声波池用的逐扬声器 12 Hz 电平历史（纯算法，不依赖 JUCE / GL）。
// GL 线程每帧追加当前电平（保留约 4.5 s 原始样本），渲染前线性插值成
// kSpeakerHistorySamples（32 点，索引 0 最旧 → 31 最新）送进 VolumeParams。

#include "VolumeParams.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace lp::ui {

struct VizHistoryEntry {
  double t = 0.0;
  std::array<float, luminous::render::kMaxSpeakers> level{};
};

inline constexpr double kVizHistoryRetentionSec = 4.5;
inline constexpr double kVizHistoryRateHz = 12.0;

/// 追加一个时间点的逐扬声器电平：
/// - 非法/越界值夹到 0..1（NaN/Inf 记 0）
/// - 距上一样本 < 4 ms 时覆盖最后一条（GL 15~30 fps 时避免重复堆积）
/// - 只保留最近约 4.5 s（至少保留 2 条，供线性插值）
inline void appendVizSpeakerHistory(std::vector<VizHistoryEntry>& entries, double t,
                                    const std::array<float, luminous::render::kMaxSpeakers>& levels) {
  VizHistoryEntry entry;
  entry.t = t;
  for (int i = 0; i < luminous::render::kMaxSpeakers; ++i) {
    const float v = levels[static_cast<std::size_t>(i)];
    entry.level[static_cast<std::size_t>(i)] =
        std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
  }
  if (!entries.empty() && t - entries.back().t < 0.004) {
    entries.back() = entry;
  } else {
    entries.push_back(entry);
  }
  while (entries.size() > 2 && entries.front().t < t - kVizHistoryRetentionSec) {
    entries.erase(entries.begin());
  }
}

/// 把原始历史重采样到 VolumeParams::speakerHistory（每只扬声器 32 点，0 最旧→31 最新）。
/// target 早于最早样本或历史为空时写 0；晚于最新样本时保持最新值（零阶保持）。
inline void fillVizSpeakerHistory(const std::vector<VizHistoryEntry>& entries, double t,
                                  luminous::render::VolumeParams& params) {
  constexpr int kN = luminous::render::kSpeakerHistorySamples;
  const double window = static_cast<double>(kN - 1) / kVizHistoryRateHz;
  params.historyWindowSec = static_cast<float>(window);

  for (int k = 0; k < kN; ++k) {
    const double target = t - static_cast<double>(kN - 1 - k) / kVizHistoryRateHz;
    for (int s = 0; s < luminous::render::kMaxSpeakers; ++s) {
      float value = 0.0f;
      if (!entries.empty() && target >= entries.front().t) {
        if (target >= entries.back().t) {
          value = entries.back().level[static_cast<std::size_t>(s)];
        } else {
          // 原始样本很少（约 4.5 s × 30 fps = 135 条），线性扫描足够
          for (std::size_t i = 0; i + 1 < entries.size(); ++i) {
            const auto& a = entries[i];
            const auto& b = entries[i + 1];
            if (target >= a.t && target <= b.t) {
              const double span = std::max(1e-6, b.t - a.t);
              const float f = static_cast<float>((target - a.t) / span);
              value = a.level[static_cast<std::size_t>(s)] * (1.0f - f) +
                      b.level[static_cast<std::size_t>(s)] * f;
              break;
            }
          }
        }
      }
      params.speakerHistory[static_cast<std::size_t>(s)][static_cast<std::size_t>(k)] = value;
    }
  }
}

} // namespace lp::ui