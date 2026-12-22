#include <luminous/AudioAnalyzer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

namespace luminous {
namespace {

/// 一阶低通系数：给定时间常数（毫秒）与跳长（秒），返回每跳步进量。
double frameCoef(double hopSeconds, double timeMs) noexcept {
    if (timeMs <= 0.0) return 1.0;
    const double tau = 0.001 * timeMs;
    return 1.0 - std::exp(-hopSeconds / tau);
}

/// 一阶低通系数（每样本）。
double onePoleCoef(double timeMs, double sampleRate) noexcept {
    if (timeMs <= 0.0 || sampleRate <= 0.0) return 1.0;
    const double tauSamples = 0.001 * timeMs * sampleRate;
    if (tauSamples <= 1.0) return 1.0;
    return 1.0 - std::exp(-1.0 / tauSamples);
}

/// 功率 → 0..1 能量。契约：E = clamp((dBFS + 60) / 60)，dBFS 为 RMS 电平。
/// 注意 10·log10(mean square) 就等于 20·log10(rms)，所以这里直接吃功率。
float energyFromPower(double power) noexcept {
    const double dbfs = 10.0 * std::log10(power + 1e-12);
    const double e = (dbfs + 60.0) / 60.0;
    if (e <= 0.0) return 0.0f;
    if (e >= 1.0) return 1.0f;
    return static_cast<float>(e);
}

/// 能量（0..1）的保持 / 释放：上升立即跟上，下降按一阶释放。
/// 与功率平滑分开，避免 dB 映射把 100ms 的功率尾巴拉成 1 秒的视觉余辉。
double releaseEnergy(double& held, double target, double coef) noexcept {
    if (target >= held) {
        held = target;
    } else {
        held += coef * (target - held);
    }
    return held;
}

/// LFE 水波脉冲寿命（秒）与最小触发间隔（秒）。寿命决定波纹能扩散多远，
/// 间隔避免持续低音被切成每帧一圈的密集纹理。
constexpr double kLfePulseLifetimeSeconds = 2.4;
constexpr double kLfePulseMinIntervalSeconds = 0.12;
constexpr double kLfePulseRiseRatio = 2.5;  // ≈ +8 dB，高于慢包络才算冲击
constexpr double kLfePulseFloor = 0.12;     // 低于该能量视为噪声底

/// 中位数（会打乱前 count 个元素）。count <= 0 返回 0。
double medianOf(float* values, int count) noexcept {
    if (count <= 0) return 0.0;
    const int mid = count / 2;
    std::nth_element(values, values + mid, values + count);
    return static_cast<double>(values[mid]);
}

} // namespace

AudioAnalyzer::AudioAnalyzer() : fft_(0) {}

AudioAnalyzer::~AudioAnalyzer() = default;

void AudioAnalyzer::prepare(const AnalyzerConfig& config) {
    config_ = config;
    prepared_ = false;
    lastError_ = "";

    if (config_.sampleRate <= 0.0) {
        lastError_ = "sampleRate must be > 0";
        return;
    }
    if (config_.layout.empty()) {
        lastError_ = "layout is empty";
        return;
    }
    if (config_.layout.numChannels() > kMaxChannels) {
        lastError_ = "layout has more channels than kMaxChannels";
        return;
    }
    if (config_.fftSize < 32 || (config_.fftSize & (config_.fftSize - 1)) != 0) {
        lastError_ = "fftSize must be a power of two >= 32";
        return;
    }
    if (config_.hopSize <= 0 || config_.hopSize > config_.fftSize) {
        lastError_ = "hopSize must be in (0, fftSize]";
        return;
    }
    if (config_.lowCrossoverHz <= 0.0 || config_.lowCrossoverHz >= config_.highCrossoverHz ||
        config_.highCrossoverHz >= 0.5 * config_.sampleRate) {
        lastError_ = "invalid crossover frequencies";
        return;
    }
    if (config_.subBandLowHz <= 0.0 || config_.subBandHighHz <= config_.subBandLowHz) {
        lastError_ = "invalid sub-band frequency range";
        return;
    }

    const int fftSize = config_.fftSize;
    fft_ = RealFft(fftSize);
    if (!fft_.isValid()) {
        lastError_ = "RealFft construction failed";
        return;
    }

    numChannels_ = config_.layout.numChannels();

    // ---- 声道方向与分频器 ----
    channels_.assign(static_cast<std::size_t>(numChannels_), ChannelState{});
    directions_.assign(static_cast<std::size_t>(numChannels_), Vec3{0.0, 1.0, 0.0});

    for (int c = 0; c < numChannels_; ++c) {
        const auto& ch = config_.layout.channels()[static_cast<std::size_t>(c)];
        auto& st = channels_[static_cast<std::size_t>(c)];
        st.directional = !ch.isLfe;
        // LFE 无方向：给一个占位方向，但永不参与 rE / NCC / 单声道下混。
        directions_[static_cast<std::size_t>(c)] =
            ch.isLfe ? Vec3{0.0, 1.0, 0.0} : normalized(ch.direction());
        st.splitter.prepare(config_.sampleRate, config_.lowCrossoverHz,
                            config_.highCrossoverHz);
    }

    // ---- NCC 声道对 ----
    const ChannelPair& pair = config_.useFrontBackPair ? config_.layout.frontBackPair()
                                                       : config_.layout.leftRightPair();
    if (pair.valid() && pair.a < numChannels_ && pair.b < numChannels_) {
        pairA_ = pair.a;
        pairB_ = pair.b;
    } else {
        pairA_ = pairB_ = -1;
    }

    nccWindow_ = fftSize;
    for (auto& v : nccA_) v.assign(static_cast<std::size_t>(nccWindow_), 0.0f);
    for (auto& v : nccB_) v.assign(static_cast<std::size_t>(nccWindow_), 0.0f);
    nccWrite_ = 0;

    // ---- 窗函数（Hann）----
    window_.resize(static_cast<std::size_t>(fftSize));
    for (int n = 0; n < fftSize; ++n) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(n) /
                                              static_cast<double>(fftSize));
        window_[static_cast<std::size_t>(n)] = static_cast<float>(w);
    }

    monoRing_.assign(static_cast<std::size_t>(fftSize), 0.0f);
    stftScratch_.assign(static_cast<std::size_t>(fftSize), 0.0f);
    magnitudeSpec_.assign(static_cast<std::size_t>(fft_.numBins()), 0.0f);
    previousMagnitude_.assign(static_cast<std::size_t>(fft_.numBins()), 0.0f);
    monoWrite_ = 0;
    samplesSinceHop_ = 0;

    // ---- 频谱质心归一化：log 50Hz..16kHz ----
    binHz_ = config_.sampleRate / static_cast<double>(fftSize);
    centroidLowBin_ = std::max(1, static_cast<int>(std::ceil(50.0 / binHz_)));
    centroidHighBin_ = std::min(fft_.numBins() - 1,
                                static_cast<int>(std::floor(16000.0 / binHz_)));
    centroidLogLow_ = std::log2(50.0);
    centroidLogSpan_ = std::log2(16000.0) - centroidLogLow_;
    if (centroidLogSpan_ <= 0.0) centroidLogSpan_ = 1.0;

    // ---- 子带范围：31 段在对数坐标上等分 ----
    // 低端 40Hz、高端 min(16kHz, 0.45·sr)。每段至少覆盖一个 FFT bin；
    // 低频若窄于一个 bin，会与相邻段共用 bin，视觉上表现为低频球簇更密，
    // 这比人为拉宽低频段更符合「低频能量本来就集中」的听感。
    const int numBins = fft_.numBins();
    const double fLow = std::max(10.0, config_.subBandLowHz);
    const double fHigh = std::min(config_.subBandHighHz, 0.45 * config_.sampleRate);
    const double logSpan = std::log(fHigh / fLow);
    subBandRanges_.assign(static_cast<std::size_t>(kNumSubBands), SubBandRange{});
    for (int b = 0; b < kNumSubBands; ++b) {
        const double t0 = static_cast<double>(b) / static_cast<double>(kNumSubBands);
        const double t1 = static_cast<double>(b + 1) / static_cast<double>(kNumSubBands);
        const double loHz = fLow * std::exp(logSpan * t0);
        const double hiHz = fLow * std::exp(logSpan * t1);
        auto& range = subBandRanges_[static_cast<std::size_t>(b)];
        range.loBin = std::clamp(static_cast<int>(std::ceil(loHz / binHz_)), 1, numBins - 1);
        range.hiBin =
            std::clamp(static_cast<int>(std::floor(hiHz / binHz_)), range.loBin, numBins - 1);
        range.centerHz = static_cast<float>(std::sqrt(loHz * hiHz));
    }

    binWeight_.assign(static_cast<std::size_t>(numBins), 2.0f);
    binWeight_[0] = 1.0f;
    binWeight_[static_cast<std::size_t>(numBins - 1)] = 1.0f;

    // Parseval：Σx² = (1/N)·Σ|X|²。Hann 窗把均方压到 3/8，需要补回来，
    // 这样 31 段的 energy 与 3 段/全频带使用同一套 dBFS 口径。
    double windowMeanSquare = 0.0;
    for (float w : window_) windowMeanSquare += static_cast<double>(w) * static_cast<double>(w);
    windowMeanSquare /= static_cast<double>(fftSize);
    subBandBinNorm_ = 1.0 / (static_cast<double>(fftSize) * static_cast<double>(fftSize) *
                             std::max(1e-9, windowMeanSquare));

    channelRing_.assign(static_cast<std::size_t>(numChannels_) * static_cast<std::size_t>(fftSize),
                        0.0f);
    subScratch_.assign(static_cast<std::size_t>(fftSize), 0.0f);
    specRe_.assign(static_cast<std::size_t>(numChannels_) * static_cast<std::size_t>(numBins),
                   0.0f);
    specIm_.assign(static_cast<std::size_t>(numChannels_) * static_cast<std::size_t>(numBins),
                   0.0f);
    subBandPower_.assign(
        static_cast<std::size_t>(numChannels_) * static_cast<std::size_t>(kNumSubBands), 0.0);

    // ---- 平滑系数 ----
    powerSmoothCoef_ = onePoleCoef(config_.powerSmoothMs, config_.sampleRate);

    const double hopSeconds = static_cast<double>(config_.hopSize) / config_.sampleRate;
    diffusionAttack_ = frameCoef(hopSeconds, config_.diffusionAttackMs);
    diffusionRelease_ = frameCoef(hopSeconds, config_.diffusionReleaseMs);
    correlationCoef_ = frameCoef(hopSeconds, config_.correlationSmoothMs);
    wetFastCoef_ = frameCoef(hopSeconds, config_.wetFastMs);
    wetSlowCoef_ = frameCoef(hopSeconds, config_.wetSlowMs);
    subBandSmoothCoef_ = frameCoef(hopSeconds, config_.subBandSmoothMs);
    releaseCoef_ = frameCoef(hopSeconds, config_.energyReleaseMs);
    subBandReleaseCoef_ = frameCoef(hopSeconds, config_.subBandReleaseMs);
    // LFE 慢包络：约 350ms。快包络（50ms 平滑）比它高 8dB 以上即视为冲击。
    lfeSlowCoef_ = frameCoef(hopSeconds, 350.0);

    // ---- 相邻声道对 ----
    buildChannelPairs();

    // ---- Onset 历史：1 秒 ----
    const int historySize = std::max(8, static_cast<int>(std::ceil(1.0 / hopSeconds)));
    fluxHistory_.assign(static_cast<std::size_t>(historySize), 0.0f);
    fluxScratch_.assign(static_cast<std::size_t>(historySize), 0.0f);
    fluxWrite_ = 0;
    fluxCount_ = 0;

    reset();
    prepared_ = true;
}

void AudioAnalyzer::reset() {
    // 先撤销发布：UI 线程可能在 prepare()/reset() 期间调用 latest()，
    // 让它立刻看不到旧槽，避免读到正在被清零的帧。
    publishedSlot_.store(-1, std::memory_order_relaxed);

    for (auto& st : channels_) {
        st.splitter.reset();
        st.bandPower.fill(0.0);
        st.hopBandPower.fill(0.0);
        st.fullPower = 0.0;
        st.hopFullPower = 0.0;
    }

    for (auto& v : nccA_) std::fill(v.begin(), v.end(), 0.0f);
    for (auto& v : nccB_) std::fill(v.begin(), v.end(), 0.0f);
    nccWrite_ = 0;

    std::fill(channelRing_.begin(), channelRing_.end(), 0.0f);
    std::fill(subBandPower_.begin(), subBandPower_.end(), 0.0);
    lastSubPosition_.fill(Vec3{});
    subBandCorrState_.fill(0.0);
    pairCorrState_.fill(0.0);
    for (auto& ids : lastSubBandGroup_) ids.fill(-1);

    std::fill(monoRing_.begin(), monoRing_.end(), 0.0f);
    std::fill(previousMagnitude_.begin(), previousMagnitude_.end(), 0.0f);
    monoWrite_ = 0;
    samplesSinceHop_ = 0;

    diffusionState_.fill(0.0);
    correlationState_.fill(0.0);
    wetFast_.fill(0.0);
    wetSlow_.fill(0.0);
    lastPosition_.fill(Vec3{});
    bandEnergyHeld_.fill(0.0);
    subBandEnergyHeld_.fill(0.0);
    channelEnergyHeld_.fill(0.0);
    lfeEnergyHeld_ = 0.0;
    lfeSlowPower_ = 0.0;
    lastLfePulseSeconds_ = -1.0;
    lfePulseBorn_.fill(0.0);
    lfePulseStrength_.fill(0.0f);
    lfePulseActiveCount_ = 0;
    lastCentroid_ = 0.5f;

    std::fill(fluxHistory_.begin(), fluxHistory_.end(), 0.0f);
    fluxWrite_ = 0;
    fluxCount_ = 0;
    lastOnsetSeconds_ = -1.0;
    activeEventCount_ = 0;
    nextEventId_ = 1;

    blockPeak_ = 0.0f;
    previousHopPower_ = 0.0;

    for (auto& f : frames_) f = AudioVisualData{};
    writeSlot_ = 0;
    sequence_ = 0;
}

void AudioAnalyzer::processPlanar(const float* const* channelData, int numChannels,
                                  int frames, double timestampSeconds) {
    if (!prepared_ || channelData == nullptr || frames <= 0) return;
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))) || defined(__x86_64__) || defined(__i386__)
    // 每线程一次：关闭非规格化数（静音段分频器 IIR 状态衰减到 subnormal 时会慢 10 倍以上）。
    static thread_local bool ftzSet = false;
    if (!ftzSet) { _mm_setcsr(_mm_getcsr() | 0x8040u); ftzSet = true; }
#elif defined(__aarch64__) && defined(__GNUC__)
    // Apple Silicon / ARMv8：FPCR FZ + DN，效果同 x86 MXCSR FTZ/DAZ。
    static thread_local bool ftzSetArm = false;
    if (!ftzSetArm) {
        std::uint64_t fpcr = 0;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
        fpcr |= (1ull << 24) | (1ull << 25);
        __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
        ftzSetArm = true;
    }
#endif

    const int nch = std::min(numChannels, numChannels_);
    if (nch <= 0) return;

    const double dt = 1.0 / config_.sampleRate;
    const bool pad = nch < numChannels_;
    float frame[kMaxChannels] = {};

    for (int n = 0; n < frames; ++n) {
        for (int c = 0; c < nch; ++c) {
            frame[c] = channelData[c] != nullptr ? channelData[c][n] : 0.0f;
        }
        if (pad) {
            for (int c = nch; c < numChannels_; ++c) frame[c] = 0.0f;
        }
        pushSample(frame, timestampSeconds + static_cast<double>(n) * dt);
    }
}

void AudioAnalyzer::processInterleaved(const float* interleaved, int numChannels, int frames,
                                       double timestampSeconds) {
    if (!prepared_ || interleaved == nullptr || frames <= 0) return;

    const int nch = std::min(numChannels, numChannels_);
    if (nch <= 0) return;

    const int stride = std::max(numChannels, nch);
    const double dt = 1.0 / config_.sampleRate;
    float frame[kMaxChannels] = {};

    for (int n = 0; n < frames; ++n) {
        const float* src = interleaved + static_cast<std::size_t>(n) * stride;
        for (int c = 0; c < nch; ++c) frame[c] = src[c];
        for (int c = nch; c < numChannels_; ++c) frame[c] = 0.0f;
        pushSample(frame, timestampSeconds + static_cast<double>(n) * dt);
    }
}

void AudioAnalyzer::clearNccSlot(int sampleIndex) noexcept {
    for (int s = 0; s < kStateSlots; ++s) {
        nccA_[static_cast<std::size_t>(s)][static_cast<std::size_t>(sampleIndex)] = 0.0f;
        nccB_[static_cast<std::size_t>(s)][static_cast<std::size_t>(sampleIndex)] = 0.0f;
    }
}

void AudioAnalyzer::pushSample(const float* frameSamples, double timestampSeconds) noexcept {
    clearNccSlot(nccWrite_);

    double monoSum = 0.0;
    int monoCount = 0;
    float blockMax = 0.0f;

    for (int c = 0; c < numChannels_; ++c) {
        const float s = frameSamples[c];
        auto& st = channels_[static_cast<std::size_t>(c)];

        const float a = std::abs(s);
        if (a > blockMax) blockMax = a;

        // LFE 无方向：峰值仍计入电平表，但完全不参与频带/方向/下混统计。
        if (st.directional) {
            channelRing_[static_cast<std::size_t>(c) * static_cast<std::size_t>(config_.fftSize) +
                         static_cast<std::size_t>(nccWrite_)] = s;
        } else {
            channelRing_[static_cast<std::size_t>(c) * static_cast<std::size_t>(config_.fftSize) +
                         static_cast<std::size_t>(nccWrite_)] = 0.0f;
            // LFE 不参与频带 / 方向，但仍跟踪电平：渲染层用它驱动
            // 前墙低音音箱与地面水波纹（channelEnergy 槽位保持 0）。
            const double lfeSamplePower = static_cast<double>(s) * static_cast<double>(s);
            st.fullPower += powerSmoothCoef_ * (lfeSamplePower - st.fullPower);
            continue;
        }

        float band[3];
        st.splitter.process(s, band);

        const double samplePower = static_cast<double>(s) * static_cast<double>(s);
        st.fullPower += powerSmoothCoef_ * (samplePower - st.fullPower);
        st.hopFullPower += samplePower;

        for (int b = 0; b < kNumBands; ++b) {
            const double bp = static_cast<double>(band[b]) * static_cast<double>(band[b]);
            st.bandPower[static_cast<std::size_t>(b)] +=
                powerSmoothCoef_ * (bp - st.bandPower[static_cast<std::size_t>(b)]);
            st.hopBandPower[static_cast<std::size_t>(b)] += bp;
        }

        monoSum += static_cast<double>(s);
        ++monoCount;

        if (c == pairA_) {
            for (int b = 0; b < kNumBands; ++b) {
                nccA_[static_cast<std::size_t>(b)][static_cast<std::size_t>(nccWrite_)] =
                    band[b];
            }
            nccA_[static_cast<std::size_t>(kFullBandSlot)]
                 [static_cast<std::size_t>(nccWrite_)] = s;
        } else if (c == pairB_) {
            for (int b = 0; b < kNumBands; ++b) {
                nccB_[static_cast<std::size_t>(b)][static_cast<std::size_t>(nccWrite_)] =
                    band[b];
            }
            nccB_[static_cast<std::size_t>(kFullBandSlot)]
                 [static_cast<std::size_t>(nccWrite_)] = s;
        }
    }

    const float mono =
        monoCount > 0 ? static_cast<float>(monoSum / static_cast<double>(monoCount)) : 0.0f;
    monoRing_[static_cast<std::size_t>(monoWrite_)] = mono;

    monoWrite_ = (monoWrite_ + 1) % config_.fftSize;
    nccWrite_ = (nccWrite_ + 1) % nccWindow_;
    if (blockMax > blockPeak_) blockPeak_ = blockMax;

    if (++samplesSinceHop_ >= config_.hopSize) {
        samplesSinceHop_ = 0;
        analyzeHop(timestampSeconds);
    }
}

void AudioAnalyzer::analyzeHop(double timestampSeconds) {
    AudioVisualData& dst = frames_[static_cast<std::size_t>(writeSlot_)];

    // ---- 本跳原始功率（未平滑），干湿包络专用 ----
    const double hopSamples = static_cast<double>(config_.hopSize);
    std::array<double, kStateSlots> rawMean{};
    for (int s = 0; s < kStateSlots; ++s) {
        double sum = 0.0;
        int count = 0;
        for (int c = 0; c < numChannels_; ++c) {
            const auto& st = channels_[static_cast<std::size_t>(c)];
            if (!st.directional) continue;
            ++count;
            sum += (s == kFullBandSlot) ? st.hopFullPower
                                        : st.hopBandPower[static_cast<std::size_t>(s)];
        }
        rawMean[static_cast<std::size_t>(s)] =
            count > 0 ? sum / (static_cast<double>(count) * hopSamples) : 0.0;
    }
    for (auto& st : channels_) {
        st.hopFullPower = 0.0;
        st.hopBandPower.fill(0.0);
    }

    // ---- STFT：取最近 fftSize 个单声道样本（按时间顺序加窗）----
    const int fftSize = config_.fftSize;
    for (int i = 0; i < fftSize; ++i) {
        const int idx = (monoWrite_ + i) % fftSize;
        stftScratch_[static_cast<std::size_t>(i)] =
            monoRing_[static_cast<std::size_t>(idx)] * window_[static_cast<std::size_t>(i)];
    }
    fft_.magnitude(stftScratch_.data(), magnitudeSpec_.data());

    const float centroid = computeCentroid();
    const float flux = computeFlux();

    // ---- 峰值：本跳采样绝对值最大，不做平滑 ----
    dst.peak = std::min(1.0f, blockPeak_);
    blockPeak_ = 0.0f;

    // ---- 逐带特征（质心每跳只算一次，四个槽位共用）----
    for (int b = 0; b < kNumBands; ++b) {
        fillBand(dst.bands[b], b, centroid, rawMean[static_cast<std::size_t>(b)]);
    }
    fillBand(dst.fullBand, kFullBandSlot, centroid,
             rawMean[static_cast<std::size_t>(kFullBandSlot)]);

    // ---- 31 子带：球簇的「频段 × 相邻相关性」数据 ----
    computeSubBands(dst);
    fillChannelWaveforms(dst);
    dst.sourceRadiusMeters = static_cast<float>(config_.sourceRadiusMeters);

    // ---- 高频能量占比：事件亮度用原始功率，偏差最小 ----
    const double bandSum = rawMean[0] + rawMean[1] + rawMean[2];
    const float highShare =
        bandSum > 1e-20 ? static_cast<float>(rawMean[2] / bandSum) : 0.0f;

    // ---- 只有能量在上升时才允许触发事件，避免脉冲结束处的谱截断误判 ----
    // 不用 wet 判：fast 包络在尾部还来不及下降，会误判成上升。
    const double fullRaw = rawMean[static_cast<std::size_t>(kFullBandSlot)];
    const bool rising = fullRaw > previousHopPower_ * 1.1 + 1e-9;
    previousHopPower_ = fullRaw;

    updateEvents(timestampSeconds, flux, highShare, rising,
                 dst.fullBand.energyVector * config_.sourceRadiusMeters);

    // ---- 事件写入发布帧，latest() 只读一处 ----
    dst.eventCount = activeEventCount_;
    for (int i = 0; i < activeEventCount_; ++i) {
        dst.events[i] = activeEvents_[static_cast<std::size_t>(i)];
    }

    // ---- 逐声道电平（0..1）----
    // 供渲染层判断哪些扬声器"正在发声"：没出声的扬声器不画射线。
    for (int c = 0; c < numChannels_; ++c) {
        if (!channels_[static_cast<std::size_t>(c)].directional) {
            dst.channelEnergy[c] = 0.0f;  // LFE 无方向，不进扬声器槽位
            continue;
        }
        dst.channelEnergy[c] = static_cast<float>(
            releaseEnergy(channelEnergyHeld_[static_cast<std::size_t>(c)],
                          energyFromPower(channels_[static_cast<std::size_t>(c)].fullPower),
                          releaseCoef_));
    }

    // ---- LFE 电平：无方向，单独发布 ----
    double lfePower = 0.0;
    for (int c = 0; c < numChannels_; ++c)
        if (!channels_[static_cast<std::size_t>(c)].directional)
            lfePower = std::max(lfePower, channels_[static_cast<std::size_t>(c)].fullPower);
    const float lfeLevel = static_cast<float>(
        releaseEnergy(lfeEnergyHeld_, energyFromPower(lfePower), releaseCoef_));
    dst.lfeEnergy = lfeLevel;

    // ---- LFE 瞬态：快包络（50ms 平滑 + 释放）明显高于慢包络 → 一次冲击 ----
    // 慢包络在检测之后再更新，保证第一次低音（慢包络仍为 0）也能触发。
    const bool lfeRising = lfePower > lfeSlowPower_ * kLfePulseRiseRatio + 1e-9;
    const bool lfeIntervalOk =
        lastLfePulseSeconds_ < 0.0 ||
        timestampSeconds - lastLfePulseSeconds_ >= kLfePulseMinIntervalSeconds;
    if (lfeRising && lfeIntervalOk && lfeLevel > kLfePulseFloor) {
        // 表满时丢掉最旧的一条，保证新的低音永远能画出来。
        if (lfePulseActiveCount_ >= kMaxLfePulses) {
            for (int i = 1; i < kMaxLfePulses; ++i) {
                lfePulseBorn_[static_cast<std::size_t>(i - 1)] =
                    lfePulseBorn_[static_cast<std::size_t>(i)];
                lfePulseStrength_[static_cast<std::size_t>(i - 1)] =
                    lfePulseStrength_[static_cast<std::size_t>(i)];
            }
            --lfePulseActiveCount_;
        }
        const auto slot = static_cast<std::size_t>(lfePulseActiveCount_++);
        lfePulseBorn_[slot] = timestampSeconds;
        lfePulseStrength_[slot] = std::min(1.0f, lfeLevel * 1.25f);
        lastLfePulseSeconds_ = timestampSeconds;
    }
    lfeSlowPower_ += lfeSlowCoef_ * (lfePower - lfeSlowPower_);

    // 淘汰过旧的脉冲，并按触发顺序发布剩余项。
    int keptPulses = 0;
    for (int i = 0; i < lfePulseActiveCount_; ++i) {
        const double age = timestampSeconds - lfePulseBorn_[static_cast<std::size_t>(i)];
        if (age < 0.0 || age > kLfePulseLifetimeSeconds) continue;
        lfePulseBorn_[static_cast<std::size_t>(keptPulses)] =
            lfePulseBorn_[static_cast<std::size_t>(i)];
        lfePulseStrength_[static_cast<std::size_t>(keptPulses)] =
            lfePulseStrength_[static_cast<std::size_t>(i)];
        ++keptPulses;
    }
    lfePulseActiveCount_ = keptPulses;
    dst.lfePulseCount = keptPulses;
    for (int i = 0; i < keptPulses; ++i) {
        dst.lfePulses[i].ageSeconds = static_cast<float>(
            timestampSeconds - lfePulseBorn_[static_cast<std::size_t>(i)]);
        dst.lfePulses[i].strength = lfePulseStrength_[static_cast<std::size_t>(i)];
    }

    // ---- 元信息 ----
    dst.sampleRate = static_cast<float>(config_.sampleRate);
    dst.numChannels = numChannels_;
    dst.timestampSeconds = timestampSeconds;
    dst.sequence = ++sequence_;

    // ---- 发布：写完后才把槽位标为可读 ----
    publishedSlot_.store(writeSlot_, std::memory_order_release);
    writeSlot_ = (writeSlot_ + 1) % kPublishSlots;
}

float AudioAnalyzer::computeCentroid() {
    double weighted = 0.0;
    double total = 0.0;
    for (int k = centroidLowBin_; k <= centroidHighBin_; ++k) {
        const double p = static_cast<double>(magnitudeSpec_[static_cast<std::size_t>(k)]);
        const double power = p * p;
        weighted += power * (static_cast<double>(k) * binHz_);
        total += power;
    }
    if (total <= 1e-20) return lastCentroid_;  // 全静音保持上一值

    const double fc = weighted / total;
    if (fc <= 50.0) return lastCentroid_;
    const double norm = (std::log2(fc) - centroidLogLow_) / centroidLogSpan_;
    lastCentroid_ = static_cast<float>(std::clamp(norm, 0.0, 1.0));
    return lastCentroid_;
}

float AudioAnalyzer::computeFlux() {
    const int bins = fft_.numBins();
    double flux = 0.0;
    double energy = 0.0;
    for (int k = 0; k < bins; ++k) {
        const float mag = magnitudeSpec_[static_cast<std::size_t>(k)];
        const float prev = previousMagnitude_[static_cast<std::size_t>(k)];
        if (mag > prev) flux += static_cast<double>(mag - prev);
        energy += static_cast<double>(mag);
        previousMagnitude_[static_cast<std::size_t>(k)] = mag;
    }
    if (energy <= 1e-20) return 0.0f;
    return static_cast<float>(std::clamp(flux / energy, 0.0, 1.0));
}

float AudioAnalyzer::nccForSlot(int slot) const {
    if (pairA_ < 0 || pairB_ < 0 || nccWindow_ <= 0) return 0.0f;

    const auto& a = nccA_[static_cast<std::size_t>(slot)];
    const auto& b = nccB_[static_cast<std::size_t>(slot)];

    double sumA = 0.0;
    double sumB = 0.0;
    double sumAB = 0.0;
    double sumAA = 0.0;
    double sumBB = 0.0;
    for (int i = 0; i < nccWindow_; ++i) {
        const double x = static_cast<double>(a[static_cast<std::size_t>(i)]);
        const double y = static_cast<double>(b[static_cast<std::size_t>(i)]);
        sumA += x;
        sumB += y;
        sumAB += x * y;
        sumAA += x * x;
        sumBB += y * y;
    }

    // 去直流后再算相关系数（契约 §5.1）。
    const double n = static_cast<double>(nccWindow_);
    const double meanA = sumA / n;
    const double meanB = sumB / n;
    const double cov = sumAB - n * meanA * meanB;
    const double varA = std::max(0.0, sumAA - n * meanA * meanA);
    const double varB = std::max(0.0, sumBB - n * meanB * meanB);

    // 交流分量 RMS 低于 -50dBFS 视为无有效信号，保持上一帧的相关性。
    constexpr double kMinRms = 3.16227766016838e-3;  // 10^(-50/20)
    if (std::sqrt(varA / n) < kMinRms || std::sqrt(varB / n) < kMinRms) {
        return static_cast<float>(correlationState_[static_cast<std::size_t>(slot)]);
    }

    const double denom = std::sqrt(varA * varB);
    if (denom <= 1e-20) return 0.0f;
    return static_cast<float>(std::clamp(cov / denom, -1.0, 1.0));
}

void AudioAnalyzer::buildChannelPairs() {
    pairCount_ = 0;
    pairCorrState_.fill(0.0);

    auto angularDeg = [this](int a, int b) {
        const double d = std::clamp(dot(directions_[static_cast<std::size_t>(a)],
                                        directions_[static_cast<std::size_t>(b)]),
                                    -1.0, 1.0);
        return std::acos(d) * 180.0 / kPi;
    };

    std::vector<int> base;
    std::vector<int> elevated;
    for (int c = 0; c < numChannels_; ++c) {
        if (!channels_[static_cast<std::size_t>(c)].directional) continue;
        const double el =
            config_.layout.channels()[static_cast<std::size_t>(c)].elevationDeg;
        // 负仰角是「地面层」（含角落拉伸后的 -23°），不是高度层。
        // 只有明确高于水平面（仰角 > 20°）的声道才归入 elevated。
        if (el <= 20.0) {
            base.push_back(c);
        } else {
            elevated.push_back(c);
        }
    }

    std::sort(base.begin(), base.end(), [this](int a, int b) {
        return config_.layout.channels()[static_cast<std::size_t>(a)].azimuthDeg <
               config_.layout.channels()[static_cast<std::size_t>(b)].azimuthDeg;
    });

    auto addPair = [this](int a, int b) {
        if (a == b || a < 0 || b < 0) return;
        if (a > b) std::swap(a, b);
        for (int i = 0; i < pairCount_; ++i) {
            const auto& p = pairStates_[static_cast<std::size_t>(i)];
            if (p.a == a && p.b == b) return;
        }
        if (pairCount_ >= kMaxChannelPairs) return;
        pairStates_[static_cast<std::size_t>(pairCount_++)] = AdjacentPair{a, b};
    };

    // 基础层：按方位角排成一条弧，相邻成对。5.1 的 Ls↔Rs 跨 140°，
    // 仍是后方的两只扬声器，所以 wrap 放宽到 150°；立体声 300° 的 wrap 不连。
    if (base.size() >= 2) {
        for (std::size_t i = 0; i + 1 < base.size(); ++i) {
            if (angularDeg(base[i], base[i + 1]) <= 90.0)
                addPair(base[i], base[i + 1]);
        }
        if (angularDeg(base.back(), base.front()) <= 150.0)
            addPair(base.back(), base.front());
    }

    // 高度层：连到最近的基础层声道，再连到最近的其他高度层声道。
    for (int e : elevated) {
        int bestBase = -1;
        double bestBaseAngle = 1e9;
        for (int b : base) {
            const double angle = angularDeg(e, b);
            if (angle < bestBaseAngle) {
                bestBaseAngle = angle;
                bestBase = b;
            }
        }
        if (bestBase >= 0 && bestBaseAngle <= 80.0) addPair(e, bestBase);

        int bestElevated = -1;
        double bestElevatedAngle = 1e9;
        for (int o : elevated) {
            if (o == e) continue;
            const double angle = angularDeg(e, o);
            if (angle < bestElevatedAngle) {
                bestElevatedAngle = angle;
                bestElevated = o;
            }
        }
        if (bestElevated >= 0 && bestElevatedAngle <= 80.0) addPair(e, bestElevated);
    }
}

void AudioAnalyzer::computeSubBands(AudioVisualData& out) {
    const int fftSize = config_.fftSize;
    const int bins = fft_.numBins();
    const int dirCount = config_.layout.directionalChannelCount();
    const double sameSignalThreshold = std::clamp(config_.sameSignalCorrelation, 0.0, 1.0);

    // ---- 逐声道复数谱（同一份环形缓冲也供上面的时域 NCC 使用）----
    for (int c = 0; c < numChannels_; ++c) {
        float* re = specRe_.data() + static_cast<std::size_t>(c) * static_cast<std::size_t>(bins);
        float* im = specIm_.data() + static_cast<std::size_t>(c) * static_cast<std::size_t>(bins);
        const auto& st = channels_[static_cast<std::size_t>(c)];
        if (!st.directional) {
            std::fill(re, re + bins, 0.0f);
            std::fill(im, im + bins, 0.0f);
            continue;
        }

        const float* ring =
            channelRing_.data() + static_cast<std::size_t>(c) * static_cast<std::size_t>(fftSize);
        for (int i = 0; i < fftSize; ++i) {
            const int idx = (nccWrite_ + i) % fftSize;
            subScratch_[static_cast<std::size_t>(i)] =
                ring[static_cast<std::size_t>(idx)] * window_[static_cast<std::size_t>(i)];
        }
        fft_.complex(subScratch_.data(), re, im);
    }

    // 布局变小时，多余的声道槽位不能残留上一帧的占比。
    std::memset(out.subBandChannelShare, 0, sizeof(out.subBandChannelShare));

    // 同源分组：每组的结果都从 -1（无组）开始，只有本跳真正有信号的
    // 方向声道才会被分到 0..count-1。分组信息缺失时渲染层回退到旧规则。
    for (int b = 0; b < kNumSubBands; ++b) {
        out.subBandChannelGroupCount[static_cast<std::size_t>(b)] = 0;
        std::fill(out.subBandChannelGroup[static_cast<std::size_t>(b)],
                  out.subBandChannelGroup[static_cast<std::size_t>(b)] + kMaxChannels, -1);
    }

    std::array<double, kMaxChannels> bandRawPower{};
    std::array<int, kMaxChannels> groupParent{};

    for (int b = 0; b < kNumSubBands; ++b) {
        const auto& range = subBandRanges_[static_cast<std::size_t>(b)];
        double bandPowerSum = 0.0;
        Vec3 weighted{};
        double weightSum = 0.0;
        double corrWeighted = 0.0;
        double corrWeightSum = 0.0;
        bandRawPower.fill(0.0);

        for (int c = 0; c < numChannels_; ++c) {
            const auto& st = channels_[static_cast<std::size_t>(c)];
            if (!st.directional) continue;

            const float* re =
                specRe_.data() + static_cast<std::size_t>(c) * static_cast<std::size_t>(bins);
            const float* im =
                specIm_.data() + static_cast<std::size_t>(c) * static_cast<std::size_t>(bins);
            double power = 0.0;
            for (int k = range.loBin; k <= range.hiBin; ++k) {
                const double r = re[static_cast<std::size_t>(k)];
                const double i = im[static_cast<std::size_t>(k)];
                power += (r * r + i * i) * binWeight_[static_cast<std::size_t>(k)];
            }
            power *= subBandBinNorm_;
            bandRawPower[static_cast<std::size_t>(c)] = power;

            double& smooth = subBandPower_[static_cast<std::size_t>(c) *
                                                static_cast<std::size_t>(kNumSubBands) +
                                            static_cast<std::size_t>(b)];
            smooth += subBandSmoothCoef_ * (power - smooth);
            bandPowerSum += smooth;
            if (smooth > 0.0) {
                weighted += directions_[static_cast<std::size_t>(c)] * smooth;
                weightSum += smooth;
            }
        }

        // ---- 本子带的声道对相干：频域互谱的实部 ----
        // 与时域 NCC 不同，它按子带分别计算；Cauchy-Schwarz 保证 |corr| <= 1。
        // 这里遍历**所有**有方向声道对而不只是几何相邻对：L/R、Ls/Rs、左右
        // 高度声道往往隔着中置 / 其他声道，并不是相邻对，但同一个单声道信号
        // 会同时出现在它们上面，必须能被识别为同源。
        //
        // 同时用并查集把 |corr| >= sameSignalCorrelation 的声道并成一组，
        // 组号写进 out.subBandChannelGroup，供渲染层合成一颗幻像球。
        constexpr double minPower = 1e-5;  // 归一化功率，同旧实现的 -50dBFS 门限

        std::array<int, kMaxChannels> activeChannels{};
        int activeCount = 0;
        for (int c = 0; c < numChannels_; ++c) {
            if (!channels_[static_cast<std::size_t>(c)].directional) continue;
            if (bandRawPower[static_cast<std::size_t>(c)] < minPower) continue;
            groupParent[static_cast<std::size_t>(c)] = c;
            activeChannels[static_cast<std::size_t>(activeCount++)] = c;
        }

        auto findRoot = [&groupParent](int i) {
            while (groupParent[static_cast<std::size_t>(i)] != i) {
                groupParent[static_cast<std::size_t>(i)] = groupParent[static_cast<std::size_t>(
                    groupParent[static_cast<std::size_t>(i)])];
                i = groupParent[static_cast<std::size_t>(i)];
            }
            return i;
        };
        auto unite = [&findRoot, &groupParent](int i, int j) {
            const int ri = findRoot(i);
            const int rj = findRoot(j);
            if (ri != rj) groupParent[static_cast<std::size_t>(rj)] = ri;
        };

        for (int ii = 0; ii < activeCount; ++ii) {
            const int a = activeChannels[static_cast<std::size_t>(ii)];
            const float* reA =
                specRe_.data() + static_cast<std::size_t>(a) * static_cast<std::size_t>(bins);
            const float* imA =
                specIm_.data() + static_cast<std::size_t>(a) * static_cast<std::size_t>(bins);
            for (int jj = ii + 1; jj < activeCount; ++jj) {
                const int bb = activeChannels[static_cast<std::size_t>(jj)];
                const float* reB =
                    specRe_.data() + static_cast<std::size_t>(bb) * static_cast<std::size_t>(bins);
                const float* imB =
                    specIm_.data() + static_cast<std::size_t>(bb) * static_cast<std::size_t>(bins);

                // pa/pb 已在上面逐声道算好（bandRawPower = Σ|X|²·w·subBandBinNorm_），
                // 这里只需一次互谱累加；权值对子带内部 bin 恒为 2（DC/Nyquist 不在子带内），
                // 用 float 连续累加让编译器自动向量化（旧实现每对声道做 3 遍 double 循环，
                // 全声道/全子带活跃时是分析线程跟不上实时的主因）。
                float crossSum = 0.0f;
                const float* ra = reA + range.loBin;
                const float* ia = imA + range.loBin;
                const float* rb = reB + range.loBin;
                const float* ib = imB + range.loBin;
                const int nBins = range.hiBin - range.loBin + 1;
                for (int k = 0; k < nBins; ++k) crossSum += ra[k] * rb[k] + ia[k] * ib[k];

                const double pa = bandRawPower[static_cast<std::size_t>(a)] / subBandBinNorm_;
                const double pb = bandRawPower[static_cast<std::size_t>(bb)] / subBandBinNorm_;
                const double denom = std::sqrt(pa * pb);
                if (denom <= 1e-20) continue;

                const double cross = static_cast<double>(crossSum) * 2.0;
                const double corr = std::clamp(cross / denom, -1.0, 1.0);
                const double weight = std::sqrt(bandRawPower[static_cast<std::size_t>(a)] *
                                                bandRawPower[static_cast<std::size_t>(bb)]);
                corrWeighted += corr * weight;
                corrWeightSum += weight;

                // |corr| 接近 1 = 同一个波形（允许整体增益差 / 极性反转）。
                // 只合并真正同源的声道；独立声源的分频段相关接近 0。
                if (std::abs(corr) >= sameSignalThreshold) unite(a, bb);
            }
        }

        // 组号按「首次出现的声道序号」编号，保证同一输入得到同一组号。
        // 释放尾巴（本跳原始功率已低于门限、但平滑功率还没归零）沿用上一帧
        // 的组号：否则一个正在衰减的单声道信号会在尾段被拆成左右两颗小球。
        int groupCount = 0;
        std::array<int, kMaxChannels> rootToGroup{};
        rootToGroup.fill(-1);
        for (int c = 0; c < numChannels_; ++c) {
            if (!channels_[static_cast<std::size_t>(c)].directional) continue;
            int g = -1;
            if (bandRawPower[static_cast<std::size_t>(c)] >= minPower) {
                const int root = findRoot(c);
                if (rootToGroup[static_cast<std::size_t>(root)] < 0)
                    rootToGroup[static_cast<std::size_t>(root)] = groupCount++;
                g = rootToGroup[static_cast<std::size_t>(root)];
            } else if (subBandPower_[static_cast<std::size_t>(c) *
                                        static_cast<std::size_t>(kNumSubBands) +
                                    static_cast<std::size_t>(b)] > 1e-6) {
                g = lastSubBandGroup_[static_cast<std::size_t>(b)]
                                     [static_cast<std::size_t>(c)];
                if (g >= 0) groupCount = std::max(groupCount, g + 1);
            }
            out.subBandChannelGroup[static_cast<std::size_t>(b)]
                                   [static_cast<std::size_t>(c)] = g;
        }
        out.subBandChannelGroupCount[static_cast<std::size_t>(b)] = groupCount;
        std::copy(out.subBandChannelGroup[static_cast<std::size_t>(b)],
                  out.subBandChannelGroup[static_cast<std::size_t>(b)] + kMaxChannels,
                  lastSubBandGroup_[static_cast<std::size_t>(b)].begin());

        auto& sb = out.subBands[static_cast<std::size_t>(b)];
        const double meanPower = dirCount > 0 ? bandPowerSum / static_cast<double>(dirCount) : 0.0;
        sb.energy = static_cast<float>(
            releaseEnergy(subBandEnergyHeld_[static_cast<std::size_t>(b)],
                          energyFromPower(meanPower), subBandReleaseCoef_));
        sb.centerHz = range.centerHz;

        if (weightSum > 1e-18) {
            Vec3 rE = weighted * (1.0 / weightSum);
            double magnitude = length(rE);
            if (magnitude > 1.0) {
                rE = rE * (1.0 / magnitude);
                magnitude = 1.0;
            }
            sb.energyVector = rE;
            sb.energyVectorMagnitude = static_cast<float>(magnitude);
            sb.position = rE * config_.sourceRadiusMeters;
            lastSubPosition_[static_cast<std::size_t>(b)] = sb.position;
            sb.diffusion = static_cast<float>(1.0 - magnitude);

            for (int c = 0; c < numChannels_; ++c) {
                if (!channels_[static_cast<std::size_t>(c)].directional) continue;
                const double power = subBandPower_[static_cast<std::size_t>(c) *
                                                       static_cast<std::size_t>(kNumSubBands) +
                                                   static_cast<std::size_t>(b)];
                out.subBandChannelShare[static_cast<std::size_t>(b)]
                                       [static_cast<std::size_t>(c)] =
                    static_cast<float>(std::clamp(power / weightSum, 0.0, 1.0));
            }
        } else {
            sb.energyVector = Vec3{0.0, 1.0, 0.0};
            sb.energyVectorMagnitude = 0.0f;
            sb.position = lastSubPosition_[static_cast<std::size_t>(b)];
            // 没有方向能量不等于全扩散；静音/空频段按 0 处理。
            sb.diffusion = 0.0f;
        }

        const double rawCorr = corrWeightSum > 1e-18 ? corrWeighted / corrWeightSum : 0.0;
        double& corrState = subBandCorrState_[static_cast<std::size_t>(b)];
        corrState += correlationCoef_ * (rawCorr - corrState);
        sb.correlation = static_cast<float>(std::clamp(corrState, -1.0, 1.0));
    }

    // ---- 全频带相邻声道 NCC：渲染层据此决定哪些扬声器融合成一颗球 ----
    out.channelPairCount = 0;
    for (int p = 0; p < pairCount_ && out.channelPairCount < kMaxChannelPairs; ++p) {
        const int a = pairStates_[static_cast<std::size_t>(p)].a;
        const int bb = pairStates_[static_cast<std::size_t>(p)].b;
        const double raw = nccForChannelPair(a, bb);
        double& state = pairCorrState_[static_cast<std::size_t>(p)];
        state += correlationCoef_ * (raw - state);

        auto& link = out.channelPairs[static_cast<std::size_t>(out.channelPairCount++)];
        link.a = a;
        link.b = bb;
        link.correlation = static_cast<float>(std::clamp(state, -1.0, 1.0));
        const float ea = energyFromPower(channels_[static_cast<std::size_t>(a)].fullPower);
        const float eb = energyFromPower(channels_[static_cast<std::size_t>(bb)].fullPower);
        link.energy = std::min(ea, eb);
    }
}

void AudioAnalyzer::fillChannelWaveforms(AudioVisualData& out) {
    // 约 20ms 的窗口：48kHz / 1024 点。太长会把整段历史压成几个包络，
    // 太短则看不出低频的起伏；16 点在一条喷射线上已经够读。
    const int window = std::min(config_.fftSize, 1024);
    const int segment = std::max(1, window / kWaveformPoints);
    const int base = config_.fftSize - window;

    for (int c = 0; c < kMaxChannels; ++c) {
        auto& wave = out.channelWaveform[static_cast<std::size_t>(c)];
        if (c >= numChannels_ || !channels_[static_cast<std::size_t>(c)].directional) {
            std::fill(wave, wave + kWaveformPoints, 0.0f);
            continue;
        }

        const float* ring = channelRing_.data() +
                            static_cast<std::size_t>(c) * static_cast<std::size_t>(config_.fftSize);

        for (int p = 0; p < kWaveformPoints; ++p) {
            const int start = base + p * segment;
            float peak = 0.0f;
            float peakAbs = -1.0f;
            for (int j = 0; j < segment; ++j) {
                const int idx = (nccWrite_ + start + j) % config_.fftSize;
                const float v = ring[static_cast<std::size_t>(idx)];
                const float a = std::abs(v);
                if (a > peakAbs) {
                    peakAbs = a;
                    peak = v;
                }
            }
            wave[static_cast<std::size_t>(p)] = peak;
        }
    }
}

double AudioAnalyzer::nccForChannelPair(int a, int b) const {
    if (a < 0 || b < 0 || a >= numChannels_ || b >= numChannels_) return 0.0;
    const int n = std::min(nccWindow_, config_.fftSize);
    if (n <= 0) return 0.0;

    const float* ra =
        channelRing_.data() + static_cast<std::size_t>(a) * static_cast<std::size_t>(config_.fftSize);
    const float* rb =
        channelRing_.data() + static_cast<std::size_t>(b) * static_cast<std::size_t>(config_.fftSize);

    float sA0 = 0.0f, sA1 = 0.0f, sB0 = 0.0f, sB1 = 0.0f;
    float sAB0 = 0.0f, sAB1 = 0.0f, sAA0 = 0.0f, sAA1 = 0.0f, sBB0 = 0.0f, sBB1 = 0.0f;
    for (int i = 0; i < n; i += 2) {
        const float x0 = ra[static_cast<std::size_t>(i)];
        const float y0 = rb[static_cast<std::size_t>(i)];
        sA0 += x0; sB0 += y0; sAB0 += x0 * y0; sAA0 += x0 * x0; sBB0 += y0 * y0;
        if (i + 1 < n) {
            const float x1 = ra[static_cast<std::size_t>(i + 1)];
            const float y1 = rb[static_cast<std::size_t>(i + 1)];
            sA1 += x1; sB1 += y1; sAB1 += x1 * y1; sAA1 += x1 * x1; sBB1 += y1 * y1;
        }
    }
    const double sumA = static_cast<double>(sA0) + static_cast<double>(sA1);
    const double sumB = static_cast<double>(sB0) + static_cast<double>(sB1);
    const double sumAB = static_cast<double>(sAB0) + static_cast<double>(sAB1);
    const double sumAA = static_cast<double>(sAA0) + static_cast<double>(sAA1);
    const double sumBB = static_cast<double>(sBB0) + static_cast<double>(sBB1);

    const double count = static_cast<double>(n);
    const double meanA = sumA / count;
    const double meanB = sumB / count;
    const double cov = sumAB - count * meanA * meanB;
    const double varA = std::max(0.0, sumAA - count * meanA * meanA);
    const double varB = std::max(0.0, sumBB - count * meanB * meanB);

    constexpr double kMinRms = 3.16227766016838e-3;  // 10^(-50/20)
    if (std::sqrt(varA / count) < kMinRms || std::sqrt(varB / count) < kMinRms) return 0.0;

    const double denom = std::sqrt(varA * varB);
    if (denom <= 1e-20) return 0.0;
    return std::clamp(cov / denom, -1.0, 1.0);
}

void AudioAnalyzer::fillBand(BandFeatures& out, int slot, float centroid,
                             double rawMeanPower) {
    const bool full = (slot == kFullBandSlot);

    double powerSum = 0.0;
    int count = 0;
    Vec3 weighted{};
    double weightSum = 0.0;

    for (int c = 0; c < numChannels_; ++c) {
        const auto& st = channels_[static_cast<std::size_t>(c)];
        if (!st.directional) continue;

        ++count;
        const double g = full ? st.fullPower : st.bandPower[static_cast<std::size_t>(slot)];
        powerSum += g;

        if (g > 0.0) {
            weighted += directions_[static_cast<std::size_t>(c)] * g;
            weightSum += g;
        }
    }

    // 能量用「声道平均功率」而不是总和，避免多声道系统天然偏亮。
    const double meanPower = count > 0 ? powerSum / static_cast<double>(count) : 0.0;
    out.energy = static_cast<float>(
        releaseEnergy(bandEnergyHeld_[static_cast<std::size_t>(slot)],
                      energyFromPower(meanPower), releaseCoef_));

    double magnitude = 0.0;
    if (weightSum > 1e-15) {
        // Gerzon 能量矢量：单位方向的凸组合，|rE| <= 1 恒成立。
        Vec3 rE = weighted * (1.0 / weightSum);
        magnitude = length(rE);
        if (magnitude > 1.0) {  // 只做数值兜底，不做布局归一化
            rE = rE * (1.0 / magnitude);
            magnitude = 1.0;
        }
        out.energyVector = rE;
        out.energyVectorMagnitude = static_cast<float>(magnitude);
        out.position = rE * config_.sourceRadiusMeters;
        lastPosition_[static_cast<std::size_t>(slot)] = out.position;
    } else {
        // 该频带没有能量：方向回到正前，幅度归零，位置保持上一有效值。
        out.energyVector = Vec3{0.0, 1.0, 0.0};
        out.energyVectorMagnitude = 0.0f;
        out.position = lastPosition_[static_cast<std::size_t>(slot)];
    }

    // 扩散度 = 1 - |rE|。上升慢、回落快：短暂的去相关瞬态（例如一次
    // 宽声像打击、一次前后相消）只能让雾轻轻抬头，不会一帧填满房间；
    // 真正持续的弥漫段仍会在几百毫秒内铺开。
    //
    // 没有方向能量时，target 必须是 0 而不是 1：静音不是「全扩散」。
    // 旧口径把 weightSum == 0 当成 |rE| == 0，于是数字静音的边缘会把
    // 扩散度推到 1，恰好此时能量还在释放尾巴上，整屋橙色烟雾就是这么来的。
    const double targetDiffusion = weightSum > 1e-15 ? 1.0 - magnitude : 0.0;
    double& diff = diffusionState_[static_cast<std::size_t>(slot)];
    const double diffCoef = targetDiffusion > diff ? diffusionAttack_ : diffusionRelease_;
    diff += diffCoef * (targetDiffusion - diff);
    out.diffusion = static_cast<float>(diff);

    // 相关性 = NCC + 50ms 平滑。
    const double rawCorr = static_cast<double>(nccForSlot(slot));
    double& corr = correlationState_[static_cast<std::size_t>(slot)];
    corr += correlationCoef_ * (rawCorr - corr);
    out.correlation = static_cast<float>(std::clamp(corr, -1.0, 1.0));

    out.centroid = centroid;

    // 干湿 = 1 - fast/slow，用本跳原始功率（平滑功率会把衰减抹掉）。
    double& fast = wetFast_[static_cast<std::size_t>(slot)];
    double& slow = wetSlow_[static_cast<std::size_t>(slot)];
    fast += wetFastCoef_ * (rawMeanPower - fast);
    slow += wetSlowCoef_ * (rawMeanPower - slow);
    out.wet = slow > 1e-12
                  ? static_cast<float>(std::clamp(1.0 - fast / slow, 0.0, 1.0))
                  : 0.0f;
}

void AudioAnalyzer::updateEvents(double timestampSeconds, float flux, float brightness,
                                 bool rising, const Vec3& position) {
    // ---- 记录通量历史 ----
    const int historySize = static_cast<int>(fluxHistory_.size());
    fluxHistory_[static_cast<std::size_t>(fluxWrite_)] = flux;
    fluxWrite_ = (fluxWrite_ + 1) % historySize;
    if (fluxCount_ < historySize) ++fluxCount_;

    // ---- 事件老化与淘汰 ----
    int kept = 0;
    for (int i = 0; i < activeEventCount_; ++i) {
        EventSource ev = activeEvents_[static_cast<std::size_t>(i)];
        const double age = timestampSeconds - ev.bornAtSeconds;
        if (age < 0.0 || age > config_.eventLifetimeSeconds) continue;
        ev.ageSeconds = static_cast<float>(age);
        activeEvents_[static_cast<std::size_t>(kept++)] = ev;
    }
    activeEventCount_ = kept;

    // ---- 自适应阈值：中位数 + 2·MAD ----
    bool onset = false;
    if (fluxCount_ >= 8) {
        std::memcpy(fluxScratch_.data(), fluxHistory_.data(),
                    static_cast<std::size_t>(fluxCount_) * sizeof(float));
        const double med = medianOf(fluxScratch_.data(), fluxCount_);
        for (int i = 0; i < fluxCount_; ++i) {
            fluxScratch_[static_cast<std::size_t>(i)] = static_cast<float>(std::abs(
                static_cast<double>(fluxHistory_[static_cast<std::size_t>(i)]) - med));
        }
        const double mad = medianOf(fluxScratch_.data(), fluxCount_);
        const double threshold = med + 2.0 * mad;

        if (rising && flux > threshold && flux > 0.004f &&
            (lastOnsetSeconds_ < 0.0 ||
             timestampSeconds - lastOnsetSeconds_ >= config_.minOnsetIntervalSeconds)) {
            onset = true;
        }
    }

    if (!onset) return;

    lastOnsetSeconds_ = timestampSeconds;

    EventSource ev;
    ev.position = position;
    ev.energy = std::clamp(flux * 6.0f, 0.15f, 1.0f);
    ev.brightness = std::clamp(brightness, 0.0f, 1.0f);
    ev.id = nextEventId_++;
    ev.bornAtSeconds = timestampSeconds;
    ev.ageSeconds = 0.0f;

    if (activeEventCount_ >= kMaxEvents) {
        // 丢弃能量最小的那个，绝不丢弃最新的（契约 §5.3）。
        int minIdx = 0;
        for (int i = 1; i < activeEventCount_; ++i) {
            if (activeEvents_[static_cast<std::size_t>(i)].energy <
                activeEvents_[static_cast<std::size_t>(minIdx)].energy) {
                minIdx = i;
            }
        }
        for (int i = minIdx + 1; i < activeEventCount_; ++i) {
            activeEvents_[static_cast<std::size_t>(i - 1)] =
                activeEvents_[static_cast<std::size_t>(i)];
        }
        --activeEventCount_;
    }
    activeEvents_[static_cast<std::size_t>(activeEventCount_++)] = ev;
}

AudioVisualData AudioAnalyzer::latest() const {
    const int slot = publishedSlot_.load(std::memory_order_acquire);
    if (slot < 0) return AudioVisualData{};
    return frames_[slot];
}

} // namespace luminous
