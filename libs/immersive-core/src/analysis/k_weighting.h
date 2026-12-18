#pragma once
// ITU-R BS.1770-4 K 加权（两级 biquad）。
// 48 kHz 下与 PRD §6.8.1 给出的标准系数一致（单测断言误差 < 1e-6）。
#include "biquad.h"

namespace ic::analysis {

struct KWeightingCoeffs {
  double s1b0, s1b1, s1b2, s1a1, s1a2;
  double s2b0, s2b1, s2b2, s2a1, s2a2;
};

// 由 ITU 模拟原型参数重新推导任意采样率下的系数（libebur128 同源公式）。
KWeightingCoeffs makeKWeightingCoeffs(double sampleRate);

struct KWeightingState {
  Biquad stage1;
  Biquad stage2;

  void configure(const KWeightingCoeffs& c) noexcept {
    stage1.b0 = c.s1b0; stage1.b1 = c.s1b1; stage1.b2 = c.s1b2; stage1.a1 = c.s1a1; stage1.a2 = c.s1a2;
    stage2.b0 = c.s2b0; stage2.b1 = c.s2b1; stage2.b2 = c.s2b2; stage2.a1 = c.s2a1; stage2.a2 = c.s2a2;
    reset();
  }
  void reset() noexcept { stage1.reset(); stage2.reset(); }
  inline double process(double x) noexcept { return stage2.process(stage1.process(x)); }
};

} // namespace ic::analysis