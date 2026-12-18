#pragma once
// ============================================================================
// Luminous/Core/Biquad.h — 二阶 IIR 与分频器
//
// 用途：把每个声道的信号切成低/中/高三段，再按频带分别算 Gerzon 矢量。
// 为什么不在频域做：每声道各跑一次 FFT 在 16 声道下太贵，而分析只需要
// 频带功率，IIR 分频的 CPU 成本可以忽略。见 docs/adr/0002-band-split-iir.md。
//
// 滤波特性：4 阶 Linkwitz-Riley（两级 Butterworth 级联），
// 在分频点附近两带功率相加近似平坦。
//
// 数值类型：系数在 double 下计算后存为 float，状态用 float。
// 分析型滤波器（非音频通路）不需要 double 的余量，float 状态让
// 16 声道的分频开销减半。
// ============================================================================

#include <cmath>

#include <luminous/Geometry.h>

namespace luminous {

/// 二阶 IIR（RBJ cookbook，转置直接 II 型）。
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;

    void reset() noexcept { z1 = z2 = 0.0f; }

    float process(float x) noexcept {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    static Biquad lowpass(double sampleRate, double freq, double q = kButterworthQ) noexcept;
    static Biquad highpass(double sampleRate, double freq, double q = kButterworthQ) noexcept;

    static constexpr double kButterworthQ = 0.70710678118654752440;
};

inline Biquad Biquad::lowpass(double sampleRate, double freq, double q) noexcept {
    Biquad f;
    const double w0 = 2.0 * kPi * freq / sampleRate;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    const double alpha = sw / (2.0 * q);

    const double a0 = 1.0 + alpha;
    const double b0 = (1.0 - cw) * 0.5;
    const double b1 = 1.0 - cw;

    f.b0 = static_cast<float>(b0 / a0);
    f.b1 = static_cast<float>(b1 / a0);
    f.b2 = f.b0;
    f.a1 = static_cast<float>((-2.0 * cw) / a0);
    f.a2 = static_cast<float>((1.0 - alpha) / a0);
    return f;
}

inline Biquad Biquad::highpass(double sampleRate, double freq, double q) noexcept {
    Biquad f;
    const double w0 = 2.0 * kPi * freq / sampleRate;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    const double alpha = sw / (2.0 * q);

    const double a0 = 1.0 + alpha;
    const double b0 = (1.0 + cw) * 0.5;
    const double b1 = -(1.0 + cw);

    f.b0 = static_cast<float>(b0 / a0);
    f.b1 = static_cast<float>(b1 / a0);
    f.b2 = f.b0;
    f.a1 = static_cast<float>((-2.0 * cw) / a0);
    f.a2 = static_cast<float>((1.0 - alpha) / a0);
    return f;
}

/// 两级级联 = 4 阶 Linkwitz-Riley。
struct LinkwitzRiley4 {
    Biquad stage1;
    Biquad stage2;

    void reset() noexcept {
        stage1.reset();
        stage2.reset();
    }

    float process(float x) noexcept { return stage2.process(stage1.process(x)); }
};

/// 三段分频器：low / mid / high。
///
/// 结构：low  ← LP(fc1)
///       hp1  ← HP(fc1)          （mid 与 high 共用，只算一次）
///       mid  ← LP(fc2)
///       high ← HP(fc2)
struct ThreeBandSplitter {
    LinkwitzRiley4 lowPass;
    LinkwitzRiley4 highPass1;
    LinkwitzRiley4 midLowPass;
    LinkwitzRiley4 highPass2;

    void prepare(double sampleRate, double lowCrossoverHz, double highCrossoverHz) noexcept {
        lowPass.stage1 = Biquad::lowpass(sampleRate, lowCrossoverHz);
        lowPass.stage2 = lowPass.stage1;
        highPass1.stage1 = Biquad::highpass(sampleRate, lowCrossoverHz);
        highPass1.stage2 = highPass1.stage1;
        midLowPass.stage1 = Biquad::lowpass(sampleRate, highCrossoverHz);
        midLowPass.stage2 = midLowPass.stage1;
        highPass2.stage1 = Biquad::highpass(sampleRate, highCrossoverHz);
        highPass2.stage2 = highPass2.stage1;
        reset();
    }

    void reset() noexcept {
        lowPass.reset();
        highPass1.reset();
        midLowPass.reset();
        highPass2.reset();
    }

    /// out[0] = low, out[1] = mid, out[2] = high
    void process(float x, float* out) noexcept {
        const float hp1 = highPass1.process(x);
        out[0] = lowPass.process(x);
        out[1] = midLowPass.process(hp1);
        out[2] = highPass2.process(hp1);
    }
};

} // namespace luminous
