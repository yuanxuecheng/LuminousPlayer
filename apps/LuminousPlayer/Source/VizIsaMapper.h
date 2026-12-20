#pragma once
// M5：把沉浸式核心的 ISA 指标帧（ic::MeterFrame）接到 Luminous 体积渲染参数。
//
// 口径（PRD §6.8.3 / §6.9）：
//   * 光团位置 posA  ← 声场能量重心向量 E 的方向（单位球 × sourceRadius）；
//   * 光团亮度 energyA ← 总能量 P（非 LFE 通道 RMS² 之和）的 -60…0 dB → 0…1；
//   * 扩散度 diffusion ← D = 1 - |E|/P；
//   * 扬声器射线 speakerEnergy / LFE 光池 lfeEnergy ← 12 槽位 RMS 电平；
//   * 相关系数 correlation ← 所有有信号通道对中的最小 r（仅用于高相关时球簇轻微收缩；不再驱动房间红闪）。
// 球簇（31 子带）仍由原 Luminous AudioAnalyzer 的频段分析驱动；这里只覆盖
// 整体声场与逐通道电平，不伪造 ISA 不提供的子带信息。
//
// 本头文件保持纯函数、零 GL / JUCE 依赖，便于在 lp_unit_tests 里直接断言。

#include "ic/meter_frame.h"

#include "RenderCoreGl.h"
#include "VolumeParams.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string_view>

namespace lp {

inline constexpr int kIsaVizSlots = 12;
inline constexpr int kIsaVizLfeSlot = 3;
inline constexpr float kIsaVizSourceRadiusM = 1.35f;

/// Luminous 的 BS.2127 声道名 / ic 声道名 → 12 槽位索引（L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr）。
/// 未知名称返回 -1（该扬声器不会得到 ISA 电平）。
inline int isaSlotForVizChannel(std::string_view name) noexcept {
  if (name == "M+030" || name == "L") return 0;
  if (name == "M-030" || name == "R") return 1;
  if (name == "M+000" || name == "C") return 2;
  if (name == "LFE1" || name == "LFE") return 3;
  if (name == "M+090" || name == "Ls") return 4;
  if (name == "M-090" || name == "Rs") return 5;
  if (name == "M+150" || name == "Lb") return 6;
  if (name == "M-150" || name == "Rb") return 7;
  if (name == "U+045" || name == "Ltf") return 8;
  if (name == "U-045" || name == "Rtf") return 9;
  if (name == "U+135" || name == "Ltr") return 10;
  if (name == "U-135" || name == "Rtr") return 11;
  return -1;
}

struct IsaVizStats {
  bool valid = false;
  float totalPower = 0.0f;        ///< P = Σ 非 LFE RMS²（线性功率）
  float energy01 = 0.0f;          ///< -60…0 dB → 0…1
  float energyVectorMag = 0.0f;   ///< |E|
  float worstCorrelation = 0.0f;  ///< 有信号通道对的最小 r；无通道对时为 0
  int activeSpeakerCount = 0;     ///< RMS > -90 dBFS 的方向通道数（不含 LFE）
};

namespace detail {

inline float rmsDbToEnergy01(float db) noexcept {
  if (!std::isfinite(db) || db <= -120.0f) return 0.0f;
  return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
}

inline float rmsDbToPower(float db) noexcept {
  if (!std::isfinite(db) || db <= -120.0f) return 0.0f;
  return std::pow(10.0f, std::clamp(db, -120.0f, 30.0f) / 10.0f);
}

}  // namespace detail

/// 把 ISA MeterFrame 映射并覆盖到 VolumeParams 的“整体声场 + 逐通道”字段。
/// 返回 false 时表示没有有效帧（未打开会话 / 帧为空），params 保持原样。
inline IsaVizStats applyIsaViz(
    const ic::MeterFrame& meter,
    const std::array<int, luminous::render::kMaxSpeakers>& speakerIsaSlot,
    luminous::render::VolumeParams& params) noexcept {
  IsaVizStats out;
  const int n = std::clamp(static_cast<int>(meter.channels), 0, kIsaVizSlots);
  if (n <= 0 || static_cast<int>(meter.rmsDb.size()) < n) return out;
  out.valid = true;

  std::array<float, kIsaVizSlots> slotEnergy{};
  std::array<bool, kIsaVizSlots> active{};
  float totalPower = 0.0f;
  int activeSpeakers = 0;
  for (int i = 0; i < kIsaVizSlots; ++i) {
    if (i >= n) continue;
    const float db = meter.rmsDb[static_cast<std::size_t>(i)];
    slotEnergy[static_cast<std::size_t>(i)] = detail::rmsDbToEnergy01(db);
    active[static_cast<std::size_t>(i)] =
        std::isfinite(db) && db > -90.0f;
    if (i != kIsaVizLfeSlot) {
      totalPower += detail::rmsDbToPower(db);
      if (active[static_cast<std::size_t>(i)]) ++activeSpeakers;
    }
  }
  out.totalPower = totalPower;
  out.activeSpeakerCount = activeSpeakers;

  // 总能量 P → -60…0 dB → 0…1（静音时为 0）。
  if (totalPower > 1e-12f) {
    const float pDb = 10.0f * std::log10(totalPower);
    out.energy01 = std::clamp((pDb + 60.0f) / 60.0f, 0.0f, 1.0f);
  }

  // 能量重心方向 E：归一化后放到 sourceRadius 球面上；近零向量退回原点。
  const float ex = std::isfinite(meter.energy[0]) ? meter.energy[0] : 0.0f;
  const float ey = std::isfinite(meter.energy[1]) ? meter.energy[1] : 0.0f;
  const float ez = std::isfinite(meter.energy[2]) ? meter.energy[2] : 0.0f;
  const float emag = std::sqrt(ex * ex + ey * ey + ez * ez);
  out.energyVectorMag = emag;
  luminous::render::GlVec3 posA{};
  if (emag > 1e-9f) {
    const float s = kIsaVizSourceRadiusM / emag;
    posA = luminous::render::toGlSpace(luminous::Vec3{
        static_cast<double>(ex * s), static_cast<double>(ey * s),
        static_cast<double>(ez * s)});
  }

  // 相关系数：只统计双方都有信号（RMS > -90 dBFS）的通道对，取最小 r。
  float worst = 1.0f;
  bool anyPair = false;
  for (int i = 0; i < n; ++i) {
    if (!active[static_cast<std::size_t>(i)]) continue;
    for (int j = i + 1; j < n; ++j) {
      if (!active[static_cast<std::size_t>(j)]) continue;
      const float r = meter.correlation(i, j);
      if (!std::isfinite(r)) continue;
      anyPair = true;
      if (r < worst) worst = r;
    }
  }
  out.worstCorrelation = anyPair ? std::clamp(worst, -1.0f, 1.0f) : 0.0f;

  params.posA = posA;
  params.energyA = out.energy01;
  params.diffusion = std::clamp(std::isfinite(meter.diffuseness) ? meter.diffuseness : 0.0f,
                                0.0f, 1.0f);
  params.correlation = out.worstCorrelation;
  params.lfeEnergy = slotEnergy[static_cast<std::size_t>(kIsaVizLfeSlot)];

  const int spCount = std::clamp(params.speakerCount, 0, luminous::render::kMaxSpeakers);
  for (int i = 0; i < spCount; ++i) {
    const int slot = speakerIsaSlot[static_cast<std::size_t>(i)];
    params.speakerEnergy[static_cast<std::size_t>(i)] =
        (slot >= 0 && slot < kIsaVizSlots) ? slotEnergy[static_cast<std::size_t>(slot)] : 0.0f;
  }
  return out;
}

}  // namespace lp