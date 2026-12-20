#pragma once

#include <algorithm>
#include <cmath>

// A02 主音量纯函数（与 JUCE 解耦，便于单测与跨平台复用）。
// 口径：volume 为 0..1 线性数字增益，1.0 = 单位增益（内容原始幅度，不做响度归一化）；
// muted=true 时有效增益为 0；主音量仅作用于输出端，不改变 ISA/响度/可视化所见的源内容指标。
namespace lp::ui {

inline float clampVolume(float v) noexcept {
  if (!std::isfinite(v)) return 1.0f;
  return std::clamp(v, 0.0f, 1.0f);
}

inline float effectiveMasterGain(float volume, bool muted) noexcept {
  return muted ? 0.0f : clampVolume(volume);
}

inline float stepVolume(float volume, float delta) noexcept {
  const float next = std::round((clampVolume(volume) + delta) * 100.0f) / 100.0f;
  return clampVolume(next);
}

inline int volumePercent(float volume) noexcept {
  return static_cast<int>(std::lround(clampVolume(volume) * 100.0f));
}

// 滑杆 x 偏移（0..trackWidth）→ 音量。
inline float sliderOffsetToVolume(float offset, float trackWidth) noexcept {
  if (!(trackWidth > 0.0f) || !std::isfinite(offset)) return 0.0f;
  return clampVolume(offset / trackWidth);
}

} // namespace lp::ui