#pragma once
// BS.1770-4 True Peak：4× 过采样后取绝对值峰值。
// 采用窗函数 sinc 多相插值（Kaiser 窗），系数在构造时生成；非查表常数，便于任意采样率复用。
#include <cstdint>
#include <vector>

namespace ic::analysis {

class TruePeakUpsampler4x {
public:
  static constexpr int kTaps = 16; // 每相抽头数
  static constexpr int kPhases = 3; // 额外 3 个分数相位（0 相即原始采样）

  explicit TruePeakUpsampler4x(int channels);

  void reset() noexcept;
  // 处理 planar 输入；把本次块内各通道 4× 过采样峰值（线性幅度）写入 outPeak[0..channels)，
  // outPeak 由调用方初始化为 0；函数内部取 max 累积。同时更新各通道历史状态。
  void process(const float* const* planar, int frames, float* outPeak) noexcept;

private:
  int channels_ = 0;
  std::vector<float> coef_;       // [kPhases][kTaps]
  std::vector<float> history_;    // [channels_][kTaps]（环形：最旧 -> 最新）
  int writePos_ = 0;
};

} // namespace ic::analysis