#pragma once
// 二阶 IIR（转置直接 II 型），双精度状态，用于 BS.1770 K 加权。
namespace ic::analysis {

struct Biquad {
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  double z1 = 0.0, z2 = 0.0;

  inline double process(double x) noexcept {
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void reset() noexcept { z1 = z2 = 0.0; }
};

} // namespace ic::analysis