#include "k_weighting.h"

#include <cmath>

namespace ic::analysis {

KWeightingCoeffs makeKWeightingCoeffs(double sampleRate) {
  KWeightingCoeffs c{};
  constexpr double kPi = 3.1415926535897932384626433832795;

  // Stage 1 · 高架（高频提升 +4 dB 近似）
  {
    const double f0 = 1681.974450955533;
    const double G = 3.999843853973347;
    const double Q = 0.7071752369554196;
    const double K = std::tan(kPi * f0 / sampleRate);
    const double Vh = std::pow(10.0, G / 20.0);
    const double Vb = std::pow(Vh, 0.4996667741545416);
    const double a0 = 1.0 + K / Q + K * K;
    c.s1b0 = (Vh + Vb * K / Q + K * K) / a0;
    c.s1b1 = 2.0 * (K * K - Vh) / a0;
    c.s1b2 = (Vh - Vb * K / Q + K * K) / a0;
    c.s1a1 = 2.0 * (K * K - 1.0) / a0;
    c.s1a2 = (1.0 - K / Q + K * K) / a0;
  }
  // Stage 2 · 高通（RLB 加权）
  {
    const double f0 = 38.13547087602444;
    const double Q = 0.5003270373238773;
    const double K = std::tan(kPi * f0 / sampleRate);
    const double a0 = 1.0 + K / Q + K * K;
    c.s2b0 = 1.0;
    c.s2b1 = -2.0;
    c.s2b2 = 1.0;
    c.s2a1 = 2.0 * (K * K - 1.0) / a0;
    c.s2a2 = (1.0 - K / Q + K * K) / a0;
  }
  return c;
}

} // namespace ic::analysis