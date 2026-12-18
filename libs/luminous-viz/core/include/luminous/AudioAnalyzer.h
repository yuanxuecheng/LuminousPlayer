#pragma once
// ============================================================================
// Luminous/Core/AudioAnalyzer.h — 多声道 PCM → AudioVisualData
//
// 这是全工程唯一把音频变成可视化数据的入口。插件壳与 SDK 共用，
// 不依赖 JUCE，不碰 GL，不做任何 UI 假设。
//
// 线程模型（与 docs/contract.md §6 一致）：
//   prepare() / reset()   → 消息线程（会分配）
//   processPlanar()       → 音频线程（零分配、不加锁）
//   latest()              → UI 线程（三缓冲，永远拿到完整帧）
//
// 所有位置使用核心空间（+X 右 / +Y 前 / +Z 上，方位角逆时针为正），
// 渲染空间转换只在 render 层发生，见 docs/contract.md。
//
// 能量口径：每个频带的 energy 取「所有有方向声道的功率平均」再映射 dBFS，
// 这样同一素材在 2.0 与 9.1.6 下亮度一致（总和口径会让多声道系统偏亮）。
// ============================================================================

#include <luminous/AudioVisualData.h>
#include <luminous/Biquad.h>
#include <luminous/Fft.h>
#include <luminous/SpeakerLayout.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace luminous {

struct AnalyzerConfig {
    double sampleRate = 48000.0;
    int fftSize = 2048;
    int hopSize = 512;

    /// 三段分频点（Hz）。low = < lowCrossover，mid = 中间，high = > highCrossover。
    /// 见 docs/adr/0002-band-split-iir.md。
    double lowCrossoverHz = 200.0;
    double highCrossoverHz = 2000.0;

    /// 虚拟声源半径（米）。rE 是单位矢量，乘上它才落到「听音位前方 1.35m」
    /// 这种有物理含义的位置上。
    double sourceRadiusMeters = 1.35;

    /// 子带范围（Hz）。31 个频段在对数坐标上等分；上限会被钳到 0.45·sr。
    /// 子带只服务球簇，不改变 3 段能量口径。
    double subBandLowHz = 40.0;
    double subBandHighHz = 16000.0;

    /// 子带功率的平滑时间（毫秒）。FFT 每跳更新一次，避免球簇闪烁。
    double subBandSmoothMs = 60.0;

    /// 能量释放时间（毫秒）。上升仍用 powerSmoothMs / subBandSmoothMs，
    /// 下降用这个更慢的时间常数：声音停止后能量体保持约 100ms 的余辉，
    /// 而不是在下一帧直接消失。全频带 / 逐声道 / LFE 共用。
    double energyReleaseMs = 100.0;

    /// 子带能量释放时间（毫秒）。球簇是体素，比射线更「重」：收尾明显慢一档，
    /// 让小球先变暗、再缩小，最后在低能量区平滑淡出，而不是在门限处硬切。
    /// 语音等多变信号下，长一点的释放还能把相邻音节的球连成连续的运动，
    /// 避免频段一亮一灭造成的「闪」。
    double subBandReleaseMs = 320.0;

    /// 声道布局。决定 rE 的方向权重与 NCC 的声道对。
    SpeakerLayout layout;

    /// NCC 用左右还是前后关键声道对（false = 左右，true = 前后）。
    bool useFrontBackPair = false;

    // ---- 平滑时间常数（毫秒）。默认值来自 WORKPLAN M3。----
    double powerSmoothMs = 50.0;        ///< 逐声道频带功率（逐样本，供能量/rE 用）

    /// 扩散度的上升 / 回落时间常数。上升必须比回落慢得多：
    /// 一次短暂的去相关瞬态（几毫秒的 |rE| 塌陷）不应该让房间瞬间充满雾；
    /// 真正的弥漫段会持续存在，260ms 内逐渐铺开仍然跟得上听感。
    double diffusionAttackMs = 260.0;   ///< 扩散度上升（|rE| 变小）
    double diffusionReleaseMs = 90.0;   ///< 扩散度回落（|rE| 变大）
    double correlationSmoothMs = 50.0;

    /// 子带同源判定阈值：同一子带内，两声道频域互谱的归一化相干
    /// |corr| >= 该值时视为「同一个信号」，渲染层把它们合成一颗幻像球。
    /// 默认 0.85 只合并真正同相的副本（L/R 单声道、同源高度声道等）；
    /// 独立声源即使方向靠得很近也不会被并掉。设为 1.0 可关闭合并。
    double sameSignalCorrelation = 0.85;
    double wetFastMs = 10.0;
    double wetSlowMs = 800.0;

    /// Onset 最小间隔（秒）。低于它的重复触发会被丢弃。
    double minOnsetIntervalSeconds = 0.08;

    /// 事件寿命（秒）。超过后从活跃表移除。
    double eventLifetimeSeconds = 0.3;
};

class AudioAnalyzer {
public:
    /// 状态槽位：3 个频带 + 1 个全频带。
    static constexpr int kStateSlots = kNumBands + 1;
    static constexpr int kFullBandSlot = kNumBands;

    /// 单块最多支持的声道数（固定栈缓冲，避免音频线程分配）。
    static constexpr int kMaxChannels = luminous::kMaxChannels;

    /// 发布缓冲数量。见 docs/contract.md §6。
    static constexpr int kPublishSlots = 3;

    AudioAnalyzer();
    ~AudioAnalyzer();

    /// 分配缓冲、预计算窗函数与布局方向。参数非法时 isPrepared() 为 false，
    /// 原因写在 lastError()（仅调试用，无分配）。
    void prepare(const AnalyzerConfig& config);

    bool isPrepared() const noexcept { return prepared_; }
    const AnalyzerConfig& config() const noexcept { return config_; }
    const char* lastError() const noexcept { return lastError_; }

    /// 处理一块非交织音频。channelData[i] 指向第 i 声道的 frames 个样本。
    /// 音频线程调用：不分配、不加锁。声道数少于布局时按静音补齐。
    void processPlanar(const float* const* channelData, int numChannels, int frames,
                       double timestampSeconds);

    /// 处理一块交织音频（帧优先：[L,R,...][L,R,...]）。
    void processInterleaved(const float* interleaved, int numChannels, int frames,
                            double timestampSeconds);

    /// 最近一帧的一致快照。UI 线程调用。
    AudioVisualData latest() const;

    /// 清空滤波器状态、事件与历史，保留分配。
    void reset();

private:
    struct ChannelState {
        ThreeBandSplitter splitter;
        std::array<double, kNumBands> bandPower{};     ///< 50ms 平滑，供能量/rE
        std::array<double, kNumBands> hopBandPower{};  ///< 本跳原始功率和，供干湿
        double fullPower = 0.0;
        double hopFullPower = 0.0;
        bool directional = false;
    };

    struct SubBandRange {
        int loBin = 0;
        int hiBin = 0;
        float centerHz = 0.0f;
    };

    struct AdjacentPair {
        int a = -1;
        int b = -1;
    };

    void pushSample(const float* frameSamples, double timestampSeconds) noexcept;
    void analyzeHop(double timestampSeconds);
    void fillBand(BandFeatures& out, int slot, float centroid, double rawMeanPower);
    void updateEvents(double timestampSeconds, float flux, float brightness, bool rising,
                      const Vec3& position);
    void clearNccSlot(int sampleIndex) noexcept;

    /// 按布局几何建立「相邻声道」图：基础层按方位角成环，高度层连到最近的基础层。
    void buildChannelPairs();

    /// 31 个子带的逐声道 FFT 能量、rE、相邻 NCC。
    void computeSubBands(AudioVisualData& out);

    /// 逐声道最近约 20ms 的波形（16 点）。只服务波形体喷射。
    void fillChannelWaveforms(AudioVisualData& out);

    float computeCentroid();
    float computeFlux();
    float nccForSlot(int slot) const;
    double nccForChannelPair(int a, int b) const;

    AnalyzerConfig config_;
    bool prepared_ = false;
    const char* lastError_ = "";

    int numChannels_ = 0;
    std::vector<ChannelState> channels_;
    std::vector<Vec3> directions_;  // 每声道单位方向（核心空间）

    int pairA_ = -1;
    int pairB_ = -1;

    // ---- 逐声道功率平滑 ----
    double powerSmoothCoef_ = 0.0;

    // ---- STFT ----
    RealFft fft_;
    std::vector<float> window_;
    std::vector<float> monoRing_;
    std::vector<float> stftScratch_;
    std::vector<float> magnitudeSpec_;
    std::vector<float> previousMagnitude_;
    int monoWrite_ = 0;
    int samplesSinceHop_ = 0;

    // ---- 频谱质心 ----
    double binHz_ = 1.0;
    int centroidLowBin_ = 0;
    int centroidHighBin_ = 0;
    double centroidLogLow_ = 0.0;
    double centroidLogSpan_ = 1.0;
    float lastCentroid_ = 0.5f;  ///< 全静音时保持上一有效值

    // ---- 逐槽平滑状态 ----
    std::array<double, kStateSlots> diffusionState_{};
    std::array<double, kStateSlots> correlationState_{};
    std::array<double, kStateSlots> wetFast_{};
    std::array<double, kStateSlots> wetSlow_{};
    std::array<Vec3, kStateSlots> lastPosition_{};  ///< 全静音时保持上一有效位置
    double diffusionAttack_ = 0.0;
    double diffusionRelease_ = 0.0;
    double correlationCoef_ = 0.0;
    double wetFastCoef_ = 0.0;
    double wetSlowCoef_ = 0.0;

    // ---- NCC（每个槽位一对声道；全频带用未分频信号）----
    int nccWindow_ = 0;
    int nccWrite_ = 0;
    std::array<std::vector<float>, kStateSlots> nccA_;
    std::array<std::vector<float>, kStateSlots> nccB_;

    // ---- 子带分析 ----
    // 每声道保留最近 fftSize 个原始样本；同一份环形缓冲同时供逐声道 FFT
    // 与相邻声道时域 NCC 使用，避免为两件事各存一份历史。
    std::vector<float> channelRing_;  ///< numChannels_ × fftSize
    std::vector<float> subScratch_;   ///< fftSize
    std::vector<float> specRe_;       ///< numChannels_ × numBins
    std::vector<float> specIm_;       ///< numChannels_ × numBins
    std::vector<double> subBandPower_;  ///< numChannels_ × kNumSubBands，平滑功率

    /// 上一帧的逐带同源分组。释放尾巴（本跳原始功率已低于门限）沿用，
    /// 避免同一个单声道信号的尾音被拆成左右两颗独立小球。
    std::array<std::array<int, kMaxChannels>, kNumSubBands> lastSubBandGroup_{};

    std::vector<SubBandRange> subBandRanges_;
    std::vector<float> binWeight_;  ///< 单边谱权重：DC / Nyquist 为 1，其余为 2
    double subBandBinNorm_ = 1.0;   ///< FFT 功率 → 时域均方
    double subBandSmoothCoef_ = 0.0;
    /// 能量（0..1）的下降沿：上升立即，下降用 energyReleaseMs。
    /// 子带另有更慢的 subBandReleaseMs，让小球比射线收得更柔和。
    double releaseCoef_ = 0.0;
    double subBandReleaseCoef_ = 0.0;
    std::array<double, kStateSlots> bandEnergyHeld_{};
    std::array<double, kNumSubBands> subBandEnergyHeld_{};
    std::array<double, kMaxChannels> channelEnergyHeld_{};
    double lfeEnergyHeld_ = 0.0;

    // ---- LFE 瞬态（水波纹）----
    // 50ms 平滑的 LFE 功率再喂一个慢包络（约 350ms）；快包络明显高于慢包络
    // 时视为一次低音冲击。脉冲只保留固定数量，按 age 淘汰。
    double lfeSlowPower_ = 0.0;
    double lfeSlowCoef_ = 0.0;
    double lastLfePulseSeconds_ = -1.0;
    std::array<double, kMaxLfePulses> lfePulseBorn_{};
    std::array<float, kMaxLfePulses> lfePulseStrength_{};
    int lfePulseActiveCount_ = 0;

    std::array<Vec3, kNumSubBands> lastSubPosition_{};
    std::array<double, kNumSubBands> subBandCorrState_{};

    // ---- 相邻声道对 ----
    std::array<AdjacentPair, kMaxChannelPairs> pairStates_{};
    std::array<double, kMaxChannelPairs> pairCorrState_{};
    int pairCount_ = 0;

    // ---- Onset ----
    std::vector<float> fluxHistory_;  // 最近 1 秒
    std::vector<float> fluxScratch_;  // 求中位数用的副本（预分配）
    int fluxWrite_ = 0;
    int fluxCount_ = 0;
    double lastOnsetSeconds_ = -1.0;
    std::uint32_t nextEventId_ = 1;
    std::array<EventSource, kMaxEvents> activeEvents_{};
    int activeEventCount_ = 0;

    // ---- 峰值 ----
    float blockPeak_ = 0.0f;

    // ---- 上升沿判定（onset 门限）----
    double previousHopPower_ = 0.0;

    // ---- 发布（三缓冲；写入槽永远不等于已发布槽）----
    AudioVisualData frames_[kPublishSlots];
    std::atomic<int> publishedSlot_{-1};
    int writeSlot_ = 0;
    std::uint64_t sequence_ = 0;
};

} // namespace luminous
