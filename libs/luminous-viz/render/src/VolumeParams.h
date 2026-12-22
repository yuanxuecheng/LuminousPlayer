#pragma once
// ============================================================================
// Luminous/Render/VolumeParams.h — 体积渲染参数（不含任何 GL / JUCE 类型）
//
// 这一层是"核心层的声学数据"与"GPU uniform"之间的唯一转换点：
//   * 位置一律用 GlVec3（渲染空间），由调用方通过 toGlSpace() 转换；
//   * 标量已归一化到 shader 期望的范围；
//   * 这里出现的任何位置都已经是渲染空间，shader 内不再做轴向变换。
//
// 之所以单独抽一个 struct：M3 的 AudioAnalyzer 输出的是 AudioVisualData，
// 将来由一层 Mapper 把 AudioVisualData → VolumeParams。渲染层不直接认识
// 核心契约，便于单独测试映射规则。
// ============================================================================

#include <luminous/AudioVisualData.h>
#include <luminous/SpeakerLayout.h>

#include "RenderCoreGl.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace luminous::render {

/// shader 中 uSpeakers 数组的容量，必须与 volume.frag 的 MAX_SPEAKERS 一致。
inline constexpr int kMaxSpeakers = 16;

/// 信号驱动球簇的容量：31 个子带 × 2 个分裂槽位 = 62，虚拟填充到 64。
/// 必须与 volume.frag 的 MAX_BEADS 一致。
inline constexpr int kMaxBeads = 64;

/// 相邻声道对上上限，必须 >= core 的 kMaxChannelPairs。
inline constexpr int kMaxPairLinks = 40;

/// 一颗由音频信号决定的球。位置 / 半径 / 亮度 / 频率全部来自分析结果，
/// shader 不再程序化撒点——球的个数因此与「有多少活跃频段、每频段分裂成几颗」
/// 直接相关。
struct Bead {
    GlVec3 pos{};
    float radius = 0.0f;  ///< 高斯核半径（米）
    float energy = 0.0f;  ///< 0..1，该球分到的能量
    float freq = 0.0f;    ///< 0..1，子带在 40Hz..16kHz 对数轴上的位置（明度）
    float seed = 0.0f;    ///< 0..1，稳定的呼吸相位
    float family = 0.0f;  ///< 0 = 前置，1 = 环绕，2 = 顶置（决定色系）
    float focus = 0.0f;   ///< 0..1，主体显著度。相对当前帧最响分量归一，
                          ///< 由映射层计算；渲染层据此放大 / 提亮 / 加柔光。
};

/// 相邻声道对（渲染层只需要声道索引与相关性，位置由 speakerChannel 反查）。
struct ChannelLink {
    int a = -1;
    int b = -1;
    float correlation = 0.0f;  ///< -1..1
    float energy = 0.0f;       ///< 0..1
};

/// 扬声器 → 声像的喷射物。粒子束是默认值；波形体把同一路线画成由
/// 真实 PCM 波形撑开的半透明带。两者共用同一套电平 / 方向口径。
/// 喷射物样式。以后新增样式只追加枚举值，面板与 SDK 都按同一序号使用。
///   Off = 不画扬声器 → 声像的连线（房间 / 图标 / 十字仍保留）
///   Particles = 粒子束
///   Waveform = 真实 PCM 波形撑开的半透明带
enum class JetStyle : int { Off = 0, Particles = 1, Waveform = 2 };

/// 可视化风格（顶栏按钮 / V 键循环）。
///   Volume = 体积多球（原 Luminous 多球，默认）
///   Analysis = 声场分析（真实声道能量、31 子带、俯视位置与整体定位；由 2D 叠加仪表盘绘制）
/// 说明：Strings / Aurora 枚举仅保留给底层旧的未启用几何 pass 代码，不再从界面或启动参数进入。
enum class VizStyle : int { Volume = 0, Analysis = 1, Strings = 2, Aurora = 3 };

/// 声波池使用的逐扬声器电平历史（按 12 Hz 重采样，覆盖约 2.58 s，足够 4~6 m 的
/// 慢动作声波传播延迟；渲染层只读，不反向依赖分析线程）。
inline constexpr int kSpeakerHistorySamples = 32;

/// 金丝声弦的屏幕线段上限：最多 16 只扬声器 × 每根 16 段 = 256 段。
/// （M21 改为独立几何 pass 后不再占 fragment uniform，曲线可以足够平滑。）
inline constexpr int kMaxStringSegments = 256;

/// 一帧体积渲染所需的全部输入。
struct VolumeParams {
    // ---- 主体声源 A ----
    GlVec3 posA{};
    float energyA = 0.0f;      ///< 0..1
    float diffusion = 0.0f;    ///< 0..1
    float correlation = 1.0f;  ///< -1..1
    float freq = 0.5f;         ///< 0..1，谱质心归一值
    float wet = 0.0f;          ///< 0..1

    // ---- 独立事件 B ----
    // 数据仍由映射层输出；当前 shader 不再画事件雾（会形成中央橙色亮核），
    // 保留字段是为了接口稳定与后续可选的轻量事件标记。
    GlVec3 posB{};
    float energyB = 0.0f;  ///< 0..1

    // ---- 渲染 ----
    float exposure = 1.0f;
    JetStyle jetStyle = JetStyle::Particles;
    /// 内部 3D 渲染缩放（0.25..1.0；1 = 全分辨率）。降低它只减少体积 pass 的像素数，
    /// 最终 tonemap 仍线性放大到完整视口、叠加层仍按全分辨率合成，降低核显/CPU 占用。
    float renderScale = 1.0f;

    // ---- 相机（绕房间中心的球坐标，弧度 / 米）----
    // yaw = 0 在房间正前方（-Z），pitch 向上为正。默认值与原固定机位一致。
    float cameraYaw = 0.0f;
    float cameraPitch = 0.0364f;      // asin(0.2 / 5.5036)
    float cameraDistance = 5.5036f;

    // ---- 扬声器位置（渲染空间）----
    std::array<GlVec3, kMaxSpeakers> speakers{};
    int speakerCount = 0;

    /// 每个扬声器对应的输入声道索引（-1 = 无效）。由 fillSpeakersFromLayout 填，
    /// 保持静态；applyAudioFrame 用它把逐声道电平搬到 speakerEnergy。
    std::array<int, kMaxSpeakers> speakerChannel{};

    /// 扬声器活动度（0..1）：只有正在发声的扬声器才画射线。
    std::array<float, kMaxSpeakers> speakerEnergy{};

    /// LFE 电平（0..1，100ms 释放）。驱动前墙左 1/3 的低音音箱与脚下低频光池；
    /// LFE 无方向，不进入任何扬声器槽位。
    float lfeEnergy = 0.0f;

    /// LFE 瞬态脉冲（旧的在前）。只给低频光池提供平滑的增亮包络，
    /// 不再画扩散波圈：范围与亮度都由真实 LFE 电平决定。
    std::array<luminous::LfePulse, luminous::kMaxLfePulses> lfePulses{};
    int lfePulseCount = 0;

    /// 逐扬声器的最近波形（16 点，-1..1）。波形体喷射用；索引与扬声器槽位
    /// 一致，未对应到有效声道时恒为 0。
    std::array<std::array<float, kWaveformPoints>, kMaxSpeakers> speakerWaveform{};

    // ---- 信号驱动球簇（31 子带 × 相关性融合/分裂）----
    std::array<Bead, kMaxBeads> beads{};
    int beadCount = 0;

    /// 当前帧「主体」的全局显著度 0..1：0 = 没有明确主体（频谱平坦或静音），
    /// 1 = 有一个明显压过其余分量的主体。渲染层用它压暗次要球，突出主体。
    float subjectFocus = 0.0f;

    /// 相邻声道对；applyAudioFrame 从 AudioVisualData 搬运。
    std::array<ChannelLink, kMaxPairLinks> channelLinks{};
    int channelLinkCount = 0;

    // ---- M20：前墙视频画面（FRONT 墙面上的 3D 透视“屏幕”）----
    // 关闭或无有效纹理时前墙保持原样（含居中 FRONT 字样）；启用时由体积 shader 对前墙平面做
    // 光线求交并按墙面坐标采样视频纹理，随相机 yaw/pitch/distance 自动保持透视关系。
    bool videoWallEnabled = false;
    unsigned int videoTexture = 0; ///< GL_TEXTURE_2D 名称（0 = 无）
    int videoWidth = 0;
    int videoHeight = 0;

    // ---- M21：新可视化路由与数据 ----
    VizStyle vizStyle = VizStyle::Volume;

    /// 逐扬声器谱质心（0..1，由 31 子带能量 × 逐声道占比推得；无效槽位回退全局 freq）。
    std::array<float, kMaxSpeakers> speakerFreq{};

    /// 声波池：逐扬声器历史电平（每个槽位 32 点，索引 0 最旧 → 31 最新）。
    std::array<std::array<float, kSpeakerHistorySamples>, kMaxSpeakers> speakerHistory{};
    float historyWindowSec = 31.0f / 12.0f;

    /// 金丝声弦：在 CPU 端按当前相机投影好的屏幕空间线段（x0,y0,x1,y1 为 0..1 的 vUv）。
    struct StringSegment {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        float speaker = 0.0f;  ///< 扬声器槽位（0..15）
        float u = 0.0f;        ///< 线段中点沿声弦的参数 0..1（0=音箱，1=听音珠）
        float u0 = 0.0f;       ///< 线段起点 u
        float u1 = 0.0f;       ///< 线段终点 u
        float family = 0.0f;   ///< 分区（0 前置 / 1 环绕 / 2 顶置）
    };
    std::array<StringSegment, kMaxStringSegments> stringSegments{};
    int stringSegCount = 0;
};

/// 扬声器相对墙面 / 天花板的统一内缩（米）。
/// fillSpeakersFromLayout 与角落位置拓展都用它，保证扬声器恰好落在同一个盒子角上。
inline constexpr double kSpeakerInset = 0.15;

/// 布局名是否带 `" corners"` 后缀。角落只是渲染层的**位置拓展**：
/// SpeakerLayout 的方位角 / 仰角保持原值，rE 与 NCC 仍按原方向计算。
inline bool isCornerVariant(const SpeakerLayout& layout) {
    return layout.name().find(" corners") != std::string::npos;
}

/// 角落变体下，把 L/R、后环绕与四个高度声道画到内缩盒的墙角。
/// 返回 false 表示该声道不参与位置拓展（中置、宽声道、侧环绕等保持射线投影）。
///
/// 只覆盖**渲染位置**，不修改 ch 的方位角 / 仰角。地面层保持中层高度
/// （GL y = 0），高度层去天花板墙角（GL y = +hy）。
inline bool cornerSpeakerPosition(const SpeakerLayout& layout, std::string_view name,
                                  double hx, double hy, double hz, GlVec3& out) {
    if (name == "M+030") { out = GlVec3{-static_cast<float>(hx), 0.0f, static_cast<float>(hz)}; return true; }
    if (name == "M-030") { out = GlVec3{ static_cast<float>(hx), 0.0f, static_cast<float>(hz)}; return true; }

    // 后环绕优先 150°，其次 110°，最后 90°；这样 7.1.4 / 9.1.6 的
    // 侧环绕留在侧墙，不会被挤到同一个后角。
    std::string_view rearLeft;
    std::string_view rearRight;
    if (layout.hasChannel("M+150")) { rearLeft = "M+150"; rearRight = "M-150"; }
    else if (layout.hasChannel("M+110")) { rearLeft = "M+110"; rearRight = "M-110"; }
    else if (layout.hasChannel("M+090")) { rearLeft = "M+090"; rearRight = "M-090"; }

    if (name == rearLeft) { out = GlVec3{-static_cast<float>(hx), 0.0f, -static_cast<float>(hz)}; return true; }
    if (name == rearRight) { out = GlVec3{ static_cast<float>(hx), 0.0f, -static_cast<float>(hz)}; return true; }

    if (name == "U+045") { out = GlVec3{-static_cast<float>(hx), static_cast<float>(hy), static_cast<float>(hz)}; return true; }
    if (name == "U-045") { out = GlVec3{ static_cast<float>(hx), static_cast<float>(hy), static_cast<float>(hz)}; return true; }
    if (name == "U+135") { out = GlVec3{-static_cast<float>(hx), static_cast<float>(hy), -static_cast<float>(hz)}; return true; }
    if (name == "U-135") { out = GlVec3{ static_cast<float>(hx), static_cast<float>(hy), -static_cast<float>(hz)}; return true; }

    return false;
}

/// 把扬声器布局映射到房间边界上。
///
/// 房间是 5×3×5 的长方体，扬声器应该落在**墙面 / 天花板**上，而不是浮在半空：
/// 沿声道方向发一条从房间中心出发的射线，取它与盒子的交点。逐轴乘半尺寸
/// 只会落在内接球面上（侧方扬声器离墙还有一段距离），所以这里按
/// `t = 1 / max(|dx|/hx, |dy|/hz, |dz|/hy)` 求交。
///
/// LFE 被跳过——它没有方向，参与位置计算会污染扬声器连线。
/// 角落变体（布局名带 `" corners"`）只覆盖上墙声道的**渲染位置**，
/// SpeakerLayout 的角度保持原值。
inline void fillSpeakersFromLayout(const SpeakerLayout& layout, VolumeParams& out,
                                   double insetMeters = kSpeakerInset) {
    const double hx = std::max(1e-6, Theme::roomHalfRight - insetMeters);
    const double hy = std::max(1e-6, Theme::roomHalfUp - insetMeters);
    const double hz = std::max(1e-6, Theme::roomHalfFront - insetMeters);
    const bool corners = isCornerVariant(layout);

    out.speakerCount = 0;
    out.speakerChannel.fill(-1);
    out.speakerEnergy.fill(0.0f);

    int channelIndex = -1;
    for (const auto& ch : layout.channels()) {
        ++channelIndex;  // 声道索引与布局顺序一致（分析器按同样顺序处理）
        if (ch.isLfe) continue;
        if (out.speakerCount >= kMaxSpeakers) break;

        GlVec3 g{};
        if (!corners || !cornerSpeakerPosition(layout, ch.name, hx, hy, hz, g)) {
            const Vec3 dir = ch.direction();
            const double t = 1.0 / std::max({std::abs(dir.x) / hx,
                                             std::abs(dir.y) / hz,
                                             std::abs(dir.z) / hy});
            g = toGlSpace({dir.x * t, dir.y * t, dir.z * t});
        }

        const auto slot = static_cast<std::size_t>(out.speakerCount++);
        out.speakers[slot] = g;
        out.speakerChannel[slot] = channelIndex;
    }
}

/// 给布局名追加 `" corners"` 后缀，标记为角落变体。
/// 它**不修改**任何声道的方位角 / 仰角——角落只是渲染层的位置覆盖。
inline SpeakerLayout cornerVariantLayout(const SpeakerLayout& base) {
    if (isCornerVariant(base)) return base;
    return SpeakerLayout(base.name() + " corners", base.channels());
}

/// 核心空间位置 → 渲染空间，同时按房间半尺寸缩放到"贴墙"。
/// 用于把 `BandFeatures::position`（单位与房间一致，米）直接送进 shader。
inline GlVec3 positionToGl(const Vec3& corePosition) {
    return toGlSpace(corePosition);
}

} // namespace luminous::render
