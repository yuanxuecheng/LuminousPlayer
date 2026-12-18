#pragma once
// ============================================================================
// Luminous/Core/AudioVisualData.h — 插件形态与嵌入形态之间的稳定数据契约
//
// 冻结于 M1。字段只增不改；改动需走 docs/adr。
//
// 全部位置使用核心空间（+X 右 / +Y 前 / +Z 上，方位角逆时针为正），
// 详见 Geometry.h 与 docs/contract.md。渲染空间转换只在 render 层发生。
// ============================================================================

#include <luminous/Geometry.h>

#include <cstdint>

namespace luminous {

/// 频带数量：低 / 中 / 高。
inline constexpr int kNumBands = 3;

/// 频带编号。
enum class Band : int { Low = 0, Mid = 1, High = 2 };

/// 同时活跃的独立事件上限。
inline constexpr int kMaxEvents = 4;

/// 单块最多支持的声道数（固定栈缓冲，避免音频线程分配）。
inline constexpr int kMaxChannels = 32;

/// 可视化子带数量。3 段（低/中/高）继续服务既有能量口径；子带只服务
/// 「每颗球 = 一个频段分量」的球簇，数量取 31（约 1/3 倍频程）。
inline constexpr int kNumSubBands = 31;

/// 逐声道波形采样点数。渲染层把「扬声器 → 声像」的喷射画成半透明波形体时
/// 使用；16 点在一条线段上做线性插值已经足够，且 16 只扬声器 × 16 点 =
/// 256 个 float，能安全放进 fragment uniform 预算。
inline constexpr int kWaveformPoints = 16;

/// 相邻声道对上上限（环形相邻 + 高度层相邻）。
inline constexpr int kMaxChannelPairs = 40;

/// 单频带的声学特征。所有取值范围已在注释中冻结。
struct BandFeatures {
    float energy = 0.0f;       ///< 0..1，由 RMS 电平映射：E = clamp((dBFS+60)/60)
    float diffusion = 0.0f;    ///< 0..1，= 1 - |rE|。0 极窄，1 全扩散
    float correlation = 0.0f;  ///< -1..1，关键声道对 NCC。+1 同相，0 无关，-1 反相
    float centroid = 0.0f;     ///< 0..1，谱质心，按 log 频率 50Hz..16kHz 归一
    float wet = 0.0f;          ///< 0..1，干湿比（晚期能量占比）
    Vec3 position;             ///< 虚拟声源位置（核心空间，含半径，单位与房间一致）
    Vec3 energyVector;         ///< 原始 Gerzon 矢量 rE（声像标记用）
    float energyVectorMagnitude = 0.0f;  ///< |rE|，恒 ∈ [0,1]
};

/// 单个可视化子带的声学特征。
///
/// 与 BandFeatures 的区别：BandFeatures 是 3 段（低/中/高）的稳定口径；
/// SubBandFeatures 是 31 个频段，专门回答「这一频段的声音从哪来、聚不聚得起来」。
struct SubBandFeatures {
    float energy = 0.0f;       ///< 0..1，该子带所有有方向声道的平均功率
    float diffusion = 0.0f;    ///< 0..1，= 1 - |rE|
    float correlation = 0.0f;  ///< -1..1，有方向声道对 NCC 的能量加权平均（全部声道对，非仅相邻）
    Vec3 position;             ///< rE × sourceRadius（核心空间，米）
    Vec3 energyVector;         ///< 原始 Gerzon 矢量 rE
    float energyVectorMagnitude = 0.0f;  ///< |rE|，恒 ∈ [0,1]
    float centerHz = 0.0f;     ///< 子带中心频率（Hz），颜色 / 尺寸用
};

/// 相邻声道对的互相关（渲染层用它在相邻扬声器之间融合 / 分裂球体）。
struct ChannelPairCorrelation {
    int a = -1;                ///< 输入声道索引
    int b = -1;                ///< 输入声道索引
    float correlation = 0.0f;  ///< -1..1，全频带 NCC（50ms 平滑）
    float energy = 0.0f;       ///< 0..1，两端联合电平；太低时不必画连接
};

/// 独立事件（瞬态声源，如鸟叫、敲击）。
struct EventSource {
    Vec3 position;              ///< 核心空间位置
    float energy = 0.0f;        ///< 0..1
    float brightness = 0.0f;    ///< 0..1，事件频段特征
    std::uint32_t id = 0;       ///< 单调递增 ID，用于渲染层去重/追踪
    double bornAtSeconds = 0.0; ///< 触发时刻（AudioVisualData::timestampSeconds 同一时基）
    float ageSeconds = 0.0f;    ///< 已存活时长，渲染层据此做衰减
};

/// 同时保留的 LFE 瞬态脉冲上限。每个脉冲对应一次低音冲击，
/// 渲染层据此从低音音箱脚下向外发射一圈有寿命的水波。
inline constexpr int kMaxLfePulses = 8;

/// 一次 LFE 瞬态（低音冲击）。LFE 本身没有方向，脉冲只服务地面水波纹。
struct LfePulse {
    float ageSeconds = 0.0f;  ///< 从触发到当前帧的时长（秒），单调增长
    float strength = 0.0f;    ///< 0..1，触发时的 LFE 电平
};

/// 一帧可视化数据。音频线程产出，UI 线程消费。
struct AudioVisualData {
    BandFeatures bands[kNumBands];  ///< 低 / 中 / 高
    BandFeatures fullBand;          ///< 全频带（v1 渲染主用）

    EventSource events[kMaxEvents];
    int eventCount = 0;

    float peak = 0.0f;          ///< 0..1，峰值电平（电平表用）
    float sampleRate = 48000.0f;
    int numChannels = 0;

    /// 逐声道电平（0..1，E = clamp((dBFS+60)/60)），索引与输入声道一致。
    /// 渲染层据此判断哪些扬声器"正在发声"：只给发声的扬声器画射线。
    /// LFE 无方向、不参与可视化，其槽位恒为 0。
    float channelEnergy[kMaxChannels] = {};

    /// LFE 声道电平（0..1，与 channelEnergy 同一 dBFS 口径、同样 100ms 释放）。
    /// LFE 不参与任何方向计算，但渲染层用它驱动前墙低音音箱与地面水波纹。
    float lfeEnergy = 0.0f;

    /// LFE 瞬态脉冲（按触发时间先后排列，旧的在前）。由 LFE 快速包络的
    /// 上升沿触发，按 age 自动淘汰；LFE 为 0 时数组为空。
    /// 水波纹用「脉冲到达时间」而不是持续电平画扩散环，因此每一下低音都是
    /// 一圈独立的波，而不是一条永远滚动的正弦纹理。
    LfePulse lfePulses[kMaxLfePulses];
    int lfePulseCount = 0;

    /// 逐声道最近约 20ms 的波形（-1..1，16 个点，按时间从旧到新）。
    /// 只服务「波形体」喷射：渲染层把扬声器 → 声像的连线画成一条由真实
    /// PCM 波形撑开的半透明带。LFE 与不存在的声道恒为 0。
    float channelWaveform[kMaxChannels][kWaveformPoints] = {};

    /// 逐声道子带能量占比（0..1，每个子带内所有有方向声道之和为 1）。
    /// 渲染层用它决定「这一频段由哪些扬声器发出」——即球的位置与分裂方式。
    /// LFE 与不存在的声道恒为 0。
    float subBandChannelShare[kNumSubBands][kMaxChannels] = {};

    /// 逐声道子带同源分组（31 × 声道）：同一子带内，频域相干达到
    /// `AnalyzerConfig::sameSignalCorrelation` 的声道共享同一个组号
    /// （0..subBandChannelGroupCount[b]-1）。静音 / 非方向声道为 -1。
    /// 渲染层把同组声道合成**一颗**幻像球：位置取组内扬声器实际位置的
    /// 电平加权平均，而不是每个声道各出一颗球。L/R 同相的单声道内容
    /// 因此只出现一颗位于中间的球，而不是左右两颗。
    /// `subBandChannelGroupCount[b] == 0` 表示本帧没有分组信息（旧数据或
    /// 手工构造），渲染层回退到相邻声道对的融合规则。
    int subBandChannelGroup[kNumSubBands][kMaxChannels] = {};
    int subBandChannelGroupCount[kNumSubBands] = {};

    /// 31 个子带的特征。频段是球簇的第一维：一个子带至少贡献一颗球。
    SubBandFeatures subBands[kNumSubBands];

    /// 相邻声道对及其全频带 NCC。相邻关系由布局几何在 prepare() 时确定。
    ChannelPairCorrelation channelPairs[kMaxChannelPairs];
    int channelPairCount = 0;

    /// 虚拟声源半径（米）。渲染层把「扬声器方向」乘上它，得到球的实际位置。
    float sourceRadiusMeters = 1.35f;

    double timestampSeconds = 0.0;  ///< 产出时刻，单调递增
    std::uint64_t sequence = 0;     ///< 帧序号，用于丢弃过期帧
};

} // namespace luminous
