#pragma once
// ============================================================================
// Luminous/Core/Fft.h — 定长实数 FFT
//
// 为什么自己写：核心层禁止引入第三方依赖，而 STFT 只需要一种变换——
// 定长、2 的幂、单精度足够（输出最终都会归一化到 0..1）。
//
// 约束：
//   * 构造时一次性分配（消息线程）；process() 不分配、不加锁，可上音频线程。
//   * 输入必须是**已加窗**的 size() 个实数样本。
//   * 输出为单边谱（bin 0..size()/2）。
//
// 实现：N 点实数变换走 N/2 点复数 FFT（radix-2，迭代，原地），
// 再做实数重组合。见 Fft.cpp 的推导注释。
// ============================================================================

#include <vector>

namespace luminous {

class RealFft {
public:
    /// size 必须是 2 的幂且 >= 8；不满足时对象处于无效状态（size() == 0）。
    explicit RealFft(int size);

    bool isValid() const noexcept { return size_ > 0; }
    int size() const noexcept { return size_; }
    int numBins() const noexcept { return half_ + 1; }

    /// 功率谱：outPower[k] = |X[k]|²，长度 numBins()。
    void power(const float* windowedInput, float* outPower) noexcept;

    /// 幅度谱：outMag[k] = |X[k]|，长度 numBins()。
    void magnitude(const float* windowedInput, float* outMag) noexcept;

    /// 复数谱：outRe[k] / outIm[k]，长度 numBins()。
    /// 子带能量与跨声道频谱相关（NCC 的频域形式）需要保留相位。
    void complex(const float* windowedInput, float* outRe, float* outIm) noexcept;

private:
    /// 计算 re_[0..half_] / im_[0..half_]。
    void transform(const float* input) noexcept;

    int size_ = 0;
    int half_ = 0;
    int levels_ = 0;

    std::vector<float> fftTwRe_, fftTwIm_;  // N/2 点复数 FFT 的旋转因子
    std::vector<int> bitRev_;               // 位反转置换表
    std::vector<float> zr_, zi_;            // 复数工作区（N/2）
    std::vector<float> realTwRe_, realTwIm_; // 实数重组合旋转因子（N/2+1）
    std::vector<float> re_, im_;             // 输出谱（N/2+1）
};

} // namespace luminous
