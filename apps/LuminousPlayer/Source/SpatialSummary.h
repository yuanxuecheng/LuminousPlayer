#pragma once
// M8 无障碍：把核心层的真实声场能量重心 E（x=右, y=前, z=上）与扩散度 D 转成一句中文描述。
// 纯函数，供主界面「声场一句话」卡片、VoiceOver 摘要与单元测试共用（PRD §7.9 示例：
// “能量集中在左前方，扩散度 0.42”）。

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace lp::ui {

struct SpatialSummaryInput {
  bool hasSession = false;
  bool playing = false;
  bool ended = false;
  float energy[3] = {0.0f, 0.0f, 0.0f}; // x=右, y=前, z=上（未归一化，与 ic::MeterFrame::energy 一致）
  float diffuseness = 0.0f;              // 平滑后的扩散度 D ∈ [0,1]
  std::string sourcesUtf8;               // 可选：主要贡献声道（如 "L、Ltf"）；空则不追加
};

inline std::string spatialDirectionUtf8(float x, float y, float z) {
  const float mag = std::sqrt(x * x + y * y + z * z);
  if (mag < 1e-6f) return {};
  const float horiz = std::sqrt(x * x + y * y);
  if (horiz < mag * 0.35f) return z >= 0.0f ? "正上方" : "下方";
  constexpr float kPiF = 3.14159265358979f;
  const float az = std::atan2(x, y) * 180.0f / kPiF; // 正前=0，正右=+90
  const float el = std::atan2(z, std::max(horiz, 1e-6f)) * 180.0f / kPiF;
  const bool right = az > 0.0f;
  const float a = std::fabs(az);
  std::string azl;
  if (a <= 22.5f) azl = "正前";
  else if (a <= 67.5f) azl = right ? "右前" : "左前";
  else if (a <= 112.5f) azl = right ? "右侧" : "左侧";
  else if (a <= 157.5f) azl = right ? "右后" : "左后";
  else azl = "正后";
  if (el > 30.0f) {
    if (a <= 22.5f) return "前上方";
    if (a >= 157.5f) return "后上方";
    return azl + "上方";
  }
  if (el < -20.0f) {
    if (a <= 22.5f) return "前下方";
    if (a >= 157.5f) return "后下方";
    return azl + "下方";
  }
  if (a <= 22.5f) return "正前方";
  if (a >= 157.5f) return "正后方";
  if (a <= 67.5f || a > 112.5f) return azl + "方";
  return azl;
}

inline std::string buildSpatialSummaryUtf8(const SpatialSummaryInput& in) {
  if (!in.hasSession) return "打开文件后，这里会用一句话描述声场能量方向与扩散度。";
  const float x = in.energy[0], y = in.energy[1], z = in.energy[2];
  const float mag = std::sqrt(x * x + y * y + z * z);
  std::string base;
  if (mag < 1e-5f) {
    base = "当前几乎没有声场能量";
  } else {
    const std::string dir = spatialDirectionUtf8(x, y, z);
    const float d = std::clamp(in.diffuseness, 0.0f, 1.0f);
    char num[16];
    std::snprintf(num, sizeof num, "%.2f", static_cast<double>(d));
    if (d >= 0.85f) base = std::string("声场能量分布较均匀，扩散度 ") + num;
    else if (d >= 0.60f) base = "声场能量偏向" + dir + "，扩散度 " + num;
    else base = "能量集中在" + dir + "，扩散度 " + num;
  }
  if (!in.sourcesUtf8.empty()) base += "；主要来自 " + in.sourcesUtf8 + " 声道";
  if (!in.playing) return (in.ended ? "播放完毕 · " : "已暂停 · ") + base;
  return base;
}

} // namespace lp::ui