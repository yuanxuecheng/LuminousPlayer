#pragma once
#include "export.h"

#include <string>
#include <vector>

namespace ic {

// 扬声器坐标约定（全项目统一，写入代码注释）：
//   azimuth   0° = 正前；正值向右（+90° = 正右，±180° = 正后）
//   elevation 正值在上（+45° = 顶部扬声器）
//   distance  归一化距离，默认 1.0
// 直角坐标（右手系）：x = 右, y = 前, z = 上
//   x = sin(az)·cos(el), y = cos(az)·cos(el), z = sin(el)
struct Speaker {
  std::string name;        // 规范通道名：L R C LFE Ls Rs Lb Rb Lw Rw Ltf Rtf Ltm Rtm Ltr Rtr …
  float azimuthDeg = 0.0f;
  float elevationDeg = 0.0f;
  float distance = 1.0f;
  bool isLfe = false;      // LFE 不参与能量向量 / LUFS 权重 / HOA（PRD §6.8.1 / §6.8.3）
};

struct LayoutTarget {
  std::string name;                  // "7.1.4" / "5.1" / "custom"
  std::vector<Speaker> speakers;

  bool empty() const noexcept { return speakers.empty(); }
  int channelCount() const noexcept { return static_cast<int>(speakers.size()); }
  // 找不到返回 -1。大小写不敏感。
  int indexOf(const std::string& speakerName) const noexcept;
  // 归一化单位方向向量；LFE 也给出位置（用于光点摆放），但能量计算时被排除。
  static void direction(const Speaker& s, float out[3]) noexcept;
};

// 内置布局：{"2.0","5.1","7.1","5.1.4","7.1.4","9.1.6"}（PRD §6.4.2）
ICORE_API const std::vector<std::string>& builtinLayoutNames();
// 未知名称返回空布局（channelCount()==0），不抛异常。
ICORE_API LayoutTarget makeBuiltinLayout(const std::string& presetName);

} // namespace ic