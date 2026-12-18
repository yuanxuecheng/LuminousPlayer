#include <luminous/Fft.h>

#include <luminous/Geometry.h>

#include <algorithm>
#include <cmath>

namespace luminous {
namespace {

bool isPowerOfTwo(int v) noexcept { return v > 0 && (v & (v - 1)) == 0; }

int log2i(int v) noexcept {
    int r = 0;
    while ((1 << r) < v) ++r;
    return r;
}

} // namespace

RealFft::RealFft(int size) {
    if (!isPowerOfTwo(size) || size < 8) return;

    size_ = size;
    half_ = size / 2;
    levels_ = log2i(half_);

    // N/2 点复数 FFT 的旋转因子：W_{N/2}^k = e^{-2πik/(N/2)}
    fftTwRe_.resize(static_cast<std::size_t>(half_));
    fftTwIm_.resize(static_cast<std::size_t>(half_));
    for (int k = 0; k < half_; ++k) {
        const double angle = -2.0 * kPi * static_cast<double>(k) / static_cast<double>(half_);
        fftTwRe_[static_cast<std::size_t>(k)] = static_cast<float>(std::cos(angle));
        fftTwIm_[static_cast<std::size_t>(k)] = static_cast<float>(std::sin(angle));
    }

    // 位反转置换
    bitRev_.resize(static_cast<std::size_t>(half_));
    for (int i = 0; i < half_; ++i) {
        int r = 0;
        int v = i;
        for (int b = 0; b < levels_; ++b) {
            r = (r << 1) | (v & 1);
            v >>= 1;
        }
        bitRev_[static_cast<std::size_t>(i)] = r;
    }

    // 实数重组合旋转因子：W_N^k = e^{-2πik/N}，k = 0..N/2
    realTwRe_.resize(static_cast<std::size_t>(half_) + 1);
    realTwIm_.resize(static_cast<std::size_t>(half_) + 1);
    for (int k = 0; k <= half_; ++k) {
        const double angle = -2.0 * kPi * static_cast<double>(k) / static_cast<double>(size_);
        realTwRe_[static_cast<std::size_t>(k)] = static_cast<float>(std::cos(angle));
        realTwIm_[static_cast<std::size_t>(k)] = static_cast<float>(std::sin(angle));
    }

    zr_.resize(static_cast<std::size_t>(half_));
    zi_.resize(static_cast<std::size_t>(half_));
    re_.resize(static_cast<std::size_t>(half_) + 1);
    im_.resize(static_cast<std::size_t>(half_) + 1);
}

void RealFft::transform(const float* input) noexcept {
    const int n = half_;

    // 偶数样本 → 实部，奇数样本 → 虚部，构成 N/2 点复数序列
    for (int k = 0; k < n; ++k) {
        zr_[static_cast<std::size_t>(k)] = input[2 * k];
        zi_[static_cast<std::size_t>(k)] = input[2 * k + 1];
    }

    for (int i = 0; i < n; ++i) {
        const int j = bitRev_[static_cast<std::size_t>(i)];
        if (i < j) {
            std::swap(zr_[static_cast<std::size_t>(i)], zr_[static_cast<std::size_t>(j)]);
            std::swap(zi_[static_cast<std::size_t>(i)], zi_[static_cast<std::size_t>(j)]);
        }
    }

    // 迭代 radix-2 蝶形
    for (int len = 2; len <= n; len <<= 1) {
        const int halfLen = len >> 1;
        const int step = n / len;
        for (int i = 0; i < n; i += len) {
            int tw = 0;
            for (int j = 0; j < halfLen; ++j, tw += step) {
                const float wr = fftTwRe_[static_cast<std::size_t>(tw)];
                const float wi = fftTwIm_[static_cast<std::size_t>(tw)];
                const int a = i + j;
                const int b = a + halfLen;

                const float br = zr_[static_cast<std::size_t>(b)];
                const float bi = zi_[static_cast<std::size_t>(b)];
                const float tr = br * wr - bi * wi;
                const float ti = br * wi + bi * wr;

                zr_[static_cast<std::size_t>(b)] = zr_[static_cast<std::size_t>(a)] - tr;
                zi_[static_cast<std::size_t>(b)] = zi_[static_cast<std::size_t>(a)] - ti;
                zr_[static_cast<std::size_t>(a)] += tr;
                zi_[static_cast<std::size_t>(a)] += ti;
            }
        }
    }

    // 实数重组合：X[k] = E[k] + W_N^k · O[k]
    //   E = (Z[k] + conj(Z[N/2-k])) / 2
    //   O = (Z[k] - conj(Z[N/2-k])) / (2i)
    for (int k = 0; k < half_; ++k) {
        const int j = (half_ - k) & (half_ - 1);  // half_ 是 2 的幂
        const float ar = zr_[static_cast<std::size_t>(k)];
        const float ai = zi_[static_cast<std::size_t>(k)];
        const float br = zr_[static_cast<std::size_t>(j)];
        const float bi = -zi_[static_cast<std::size_t>(j)];  // conj

        const float er = 0.5f * (ar + br);
        const float ei = 0.5f * (ai + bi);

        // (A - B) / (2i) = (dr + i·di) · (-i/2) = di/2 - i·dr/2
        const float dr = ar - br;
        const float di = ai - bi;
        const float orr = 0.5f * di;
        const float oi = -0.5f * dr;

        const float wr = realTwRe_[static_cast<std::size_t>(k)];
        const float wi = realTwIm_[static_cast<std::size_t>(k)];

        re_[static_cast<std::size_t>(k)] = er + wr * orr - wi * oi;
        im_[static_cast<std::size_t>(k)] = ei + wr * oi + wi * orr;
    }

    // k = N/2：X = 偶数和 - 奇数和，恒为实数
    re_[static_cast<std::size_t>(half_)] =
        zr_[0] - zi_[0];
    im_[static_cast<std::size_t>(half_)] = 0.0f;
}

void RealFft::power(const float* windowedInput, float* outPower) noexcept {
    if (size_ == 0) return;
    transform(windowedInput);
    const int bins = numBins();
    for (int k = 0; k < bins; ++k) {
        const float r = re_[static_cast<std::size_t>(k)];
        const float i = im_[static_cast<std::size_t>(k)];
        outPower[k] = r * r + i * i;
    }
}

void RealFft::magnitude(const float* windowedInput, float* outMag) noexcept {
    if (size_ == 0) return;
    transform(windowedInput);
    const int bins = numBins();
    for (int k = 0; k < bins; ++k) {
        const float r = re_[static_cast<std::size_t>(k)];
        const float i = im_[static_cast<std::size_t>(k)];
        outMag[k] = std::sqrt(r * r + i * i);
    }
}

void RealFft::complex(const float* windowedInput, float* outRe, float* outIm) noexcept {
    if (size_ == 0) return;
    transform(windowedInput);
    const int bins = numBins();
    for (int k = 0; k < bins; ++k) {
        outRe[k] = re_[static_cast<std::size_t>(k)];
        outIm[k] = im_[static_cast<std::size_t>(k)];
    }
}

} // namespace luminous
