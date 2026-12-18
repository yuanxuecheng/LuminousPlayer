#include "true_peak.h"

#include <algorithm>
#include <cmath>

namespace ic::analysis {
namespace {
constexpr double kPi = 3.1415926535897932384626433832795;

// 0 阶修正贝塞尔函数
double besselI0(double x) {
  double sum = 1.0, term = 1.0;
  const double half = x / 2.0;
  for (int k = 1; k < 40; ++k) {
    term *= (half / k) * (half / k);
    sum += term;
    if (term < 1e-15 * sum) break;
  }
  return sum;
}

double sinc(double x) {
  if (std::fabs(x) < 1e-12) return 1.0;
  return std::sin(kPi * x) / (kPi * x);
}
} // namespace

TruePeakUpsampler4x::TruePeakUpsampler4x(int channels)
    : channels_(std::max(0, channels)), coef_(kPhases * kTaps, 0.0f),
      history_(static_cast<size_t>(std::max(0, channels)) * kTaps, 0.0f) {
  const double beta = 8.0;
  const double i0beta = besselI0(beta);
  const int half = (kTaps - 1) / 2; // 7
  // 数组下标 m：0 = 最旧采样（m' = kTaps-1），kTaps-1 = 最新采样（m' = 0）。
  // 理想分数延迟插值：y(n+frac) = Σ_{m'=0..} x[n-m'] · sinc(m' + frac) · w(m')
  for (int p = 0; p < kPhases; ++p) {
    const double frac = static_cast<double>(p + 1) / 4.0; // 0.25 / 0.5 / 0.75
    for (int m = 0; m < kTaps; ++m) {
      const int mp = kTaps - 1 - m; // 距最新采样的延迟（采样数）
      // 理想分数延迟插值（整组延迟 half 采样）：sinc((mp + frac) - half) · Kaiser(mp)
      const double t = static_cast<double>(mp) - half + frac;
      const double wArg = (static_cast<double>(mp) - half) / half; // [-1,1]
      const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - wArg * wArg))) / i0beta;
      coef_[static_cast<size_t>(p) * kTaps + static_cast<size_t>(m)] = static_cast<float>(sinc(t) * w);
    }
  }
}

void TruePeakUpsampler4x::reset() noexcept {
  std::fill(history_.begin(), history_.end(), 0.0f);
  writePos_ = 0;
}

void TruePeakUpsampler4x::process(const float* const* planar, int frames, float* outPeak) noexcept {
  for (int c = 0; c < channels_; ++c) {
    const float* x = planar ? planar[c] : nullptr;
    if (!x) continue;
    float peak = outPeak ? outPeak[c] : 0.0f;
    float* h = history_.data() + static_cast<size_t>(c) * kTaps;
    int wp = writePos_;
    for (int n = 0; n < frames; ++n) {
      // 写入最新采样
      h[wp] = x[n];
      wp = (wp + 1) % kTaps;
      float v = std::fabs(x[n]);
      if (v > peak) peak = v;
      // 对 3 个分数相位做 FIR
      for (int p = 0; p < kPhases; ++p) {
        const float* co = coef_.data() + static_cast<size_t>(p) * kTaps;
        float acc = 0.0f;
        // 抽头 m=0（最旧）..kTaps-1（最新）：h[(wp + m) % kTaps]
        int idx = wp;
        for (int m = 0; m < kTaps; ++m) {
          acc += co[m] * h[idx];
          idx = (idx + 1) % kTaps;
        }
        v = std::fabs(acc);
        if (v > peak) peak = v;
      }
    }
    if (outPeak) outPeak[c] = peak;
  }
  writePos_ = (writePos_ + frames) % kTaps;
}

} // namespace ic::analysis