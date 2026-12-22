#pragma once
// ============================================================================
// Luminous/Render/FeatureMapper.h — AudioVisualData → VolumeParams
//
// 这是「声学数据」与「GPU 参数」之间唯一的映射点。刻意做成纯函数：
//   * 不碰 GL、不碰 JUCE、不持有状态；
//   * 只覆盖音频驱动的字段，扬声器位置 / 曝光 / 喷射方式等静态字段保持不变；
//   * 可以在没有 GL 上下文的测试里逐条断言（见 render/tests）。
//
// 位置：BandFeatures::position 已经是「核心空间 + 米」，这里只做一次
// 核心空间 → 渲染空间的重排（RenderCoreGl.h 的 toGlSpace）。
// ============================================================================

#include <luminous/AudioVisualData.h>

#include "VolumeParams.h"

#include <algorithm>
#include <cmath>

namespace luminous::render {

/// 显示层增益。1.0 = 完全采用分析结果。
/// 这些是渲染侧的审美参数，不改变 core 的声学口径。
struct VisualGains {
    float energy = 1.0f;              ///< 能量增益，0..2
    float diffusion = 1.0f;           ///< 扩散增益，0..1.5
    float correlation = 1.0f;         ///< 相关权重，0 = 忽略（按中性处理），1 = 完全采用
    float event = 1.0f;               ///< 事件亮度增益
    float eventLifetimeSeconds = 0.3f;  ///< 与 AnalyzerConfig::eventLifetimeSeconds 一致
};

inline float clampUnit(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }

namespace detail {

inline GlVec3 normalizeGl(const GlVec3& v) noexcept {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1e-6f) return GlVec3{0.0f, 0.0f, 1.0f};
    return {v.x / len, v.y / len, v.z / len};
}

inline float bandNorm(int band) noexcept {
    return static_cast<float>(band) / static_cast<float>(kNumSubBands - 1);
}

/// 从听音位沿 dir 到「扬声器所在的内缩盒」的距离（米）。
/// 与 fillSpeakersFromLayout 使用同一个 0.15m inset，因此 far 锚点就是
/// 实际扬声器位置再往听音位方向 0.5m。
inline float roomWallDistance(const GlVec3& dir) noexcept {
    constexpr float inset = 0.15f;
    const float hx = std::max(1e-6f, static_cast<float>(Theme::roomHalfRight) - inset);
    const float hy = std::max(1e-6f, static_cast<float>(Theme::roomHalfUp) - inset);
    const float hz = std::max(1e-6f, static_cast<float>(Theme::roomHalfFront) - inset);
    return 1.0f /
           std::max({std::abs(dir.x) / hx, std::abs(dir.y) / hy, std::abs(dir.z) / hz});
}

/// 球心到听音位的距离：按子带电平做三段线性映射（能量与 dBFS 线性对应，
/// 见 AudioAnalyzer 的 energyFromPower）。
///   energy = 1.0  (0 dBFS)   → 0.20 m（贴脸）
///   energy = 2/3  (-20 dBFS) → 0.75 m
///   energy = 1/3  (-40 dBFS) → 扬声器前方 0.5 m（很远）
/// 低于 -40 dBFS 钳在 far，高于 0 dBFS 钳在 near。融合球与分裂球共用。
inline float beadDistanceForEnergy(float energy, float wallDistance) noexcept {
    constexpr float kNear = 0.20f;
    constexpr float kMid = 0.75f;
    constexpr float kMidE = 2.0f / 3.0f;
    constexpr float kFarE = 1.0f / 3.0f;
    const float far = std::max(kMid, wallDistance - 0.5f);
    const float e = std::clamp(energy, kFarE, 1.0f);
    if (e >= kMidE) {
        // 上半段做缓动：越响越快贴近听音位。锚点不变（2/3 → 0.75m，
        // 1 → 0.20m），但 -6 dBFS 左右的大球会明显更靠前，而不是和
        // 中等电平一起挤在 0.5–0.7m 处。
        const float t = (e - kMidE) / (1.0f - kMidE);
        return kMid + (kNear - kMid) * std::pow(t, 0.62f);
    }
    const float t = (e - kFarE) / (kMidE - kFarE);
    return far + (kMid - far) * t;
}

/// 稳定但互不相同的 0..1 种子：频段与槽位决定呼吸相位，避免整簇同步闪。
inline float beadSeed(int band, int slot) noexcept {
    const float v = 0.61803398875f * static_cast<float>(band * 2 + slot + 1);
    return v - std::floor(v);
}

/// 与沙盒 JS 同源的确定性哈希。球心散布只依赖频带种子，逐帧稳定，不抖动。
inline float hash01(float x) noexcept {
    const float v = std::sin(x) * 43758.5453f;
    return v - std::floor(v);
}

inline GlVec3 crossGl(const GlVec3& a, const GlVec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

/// 同一只扬声器的所有频段共享一条射线：距离只由电平决定，低电平频段又
/// 全部钳在音箱前的 far 锚点，于是叠成一条「隐形的信号线」。这里按频带
/// 种子给球心一点确定性的散布，**方向（声像指向）保持不变，只把共线的
/// 子带球拆成一簇可分辨的球**：当声像正对听音位（L/R 等电平居中）时，
/// 相机视线与射线几乎重合，旧实现只有 0.4%–1.4% 的横向偏移，31 颗球
/// 会叠成一颗死白球；现改为约 10%–14% 的横向散布（约为单颗球直径的
/// 2–3 倍，仍远小于房间/前墙尺度，不会让声像看起来偏离扬声器），并保留
/// 沿射线的纵深错开，侧射与正对都能看清多球。
///   * 电平越低横向散布越多（越轻的声音定位越模糊）；大电平球仍收得更紧；
///   * 入射方向为 0（对称抵消）时不散，保持原点。
inline GlVec3 scatterBead(const GlVec3& p, float level, float seed) noexcept {
    const float dist = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (dist < 0.02f) return p;
    const GlVec3 dir{p.x / dist, p.y / dist, p.z / dist};
    const GlVec3 ref = std::abs(dir.y) < 0.85f ? GlVec3{0.0f, 1.0f, 0.0f}
                                               : GlVec3{1.0f, 0.0f, 0.0f};
    const GlVec3 u = normalizeGl(crossGl(ref, dir));
    const GlVec3 v = crossGl(dir, u);

    const float h1 = hash01(seed * 127.1f + 3.7f);
    const float h2 = hash01(seed * 269.5f + 1.3f);
    const float h3 = hash01(seed * 419.2f + 12.9f);

    const float quiet = 1.0f - clampUnit(level);
    const float ang = 6.2831853f * h1;
    // 横向散布：1.2m 远处约 12–17cm，足以让共线的 31 颗子带球展开成
    // 一簇可逐颗辨认的球（屏幕投影上约 30–45px），又不会偏离声像方向。
    // 响段球心距离听音位只有 0.2–0.5m，按比例算出的散布会缩到 2–6cm，
    // 31 颗球又叠回一团亮斑；因此给一个 8.5cm 的绝对下限，安静段按距离放大。
    const float spread =
        std::max(0.085f, (0.075f + 0.065f * (0.35f + 0.65f * quiet)) * dist);
    // 纵深抖动只改变到听音位的距离；这里改成由 h3 独立取相位，避免和横向
    // 散布用同一个种子导致所有球落在同一条圆环上。
    const float depth = (h2 - 0.5f) * (0.12f + 0.30f * quiet) * dist;
    const float rad = spread * std::sqrt(h3);
    return GlVec3{p.x + (u.x * std::cos(ang) + v.x * std::sin(ang)) * rad + dir.x * depth,
                  p.y + (u.y * std::cos(ang) + v.y * std::sin(ang)) * rad + dir.y * depth,
                  p.z + (u.z * std::cos(ang) + v.z * std::sin(ang)) * rad + dir.z * depth};
}

/// GLSL 风格 smoothstep，供主体显著度使用。
inline float smoothstepUnit(float edge0, float edge1, float x) noexcept {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    const float t = clampUnit((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

/// 方向 → 分区：2 = 顶置，0 = 前置，1 = 环绕。
/// 顶置优先按仰角判定（高度声道的方向明显离地）；其余按 +Z 前后分：
/// 只有明显靠前（+Z 分量 > 0.20）才算前置，±90° 的侧环绕（Lss/Rss）
/// 归入环绕组。与 volume.frag 的 familyOf 保持同一 threshold。
inline int familyFromDir(const GlVec3& dir) noexcept {
    const GlVec3 d = normalizeGl(dir);
    if (d.y > 0.30f) return 2;
    return d.z > 0.20f ? 0 : 1;
}

/// 把 31 个子带变成球列表。规则（与沙盒同一套）：
///   1. 子带能量低于门限 → 不发光；
///   2. 同源分组：分析器按频域相干把「同一个子带信号」的声道分到同一组，
///      每组只出 1 颗幻像球（L/R 同时出现同一单声道信号 → 中间一颗）；
///   3. 没有分组信息（旧帧 / 手工构造）时回退：单声道或相关 / |rE| 很高 →
///      融合成 1 颗；否则按声道占比分裂，相邻且相关的声道先并成一组；
///   4. 每频段最多 2 颗（按占比取前二），总表固定 62 个槽位，静音槽能量为 0。
///
/// 位置口径：球的方向只由**该子带**在各声道的电平占比决定——把候选扬声器
/// 的实际渲染位置按占比加权，再从听音位原点沿该方向放置。全频带声像十字 /
/// 喷射射线只描述整体声像，不参与单颗球的位置：多声道内容下小球不会跟着
/// 射线改变投射方向；单声道时加权方向就是该扬声器方向。
/// 同一只扬声器发出的各频率基调共线，随后由 scatterBead() 只沿射线做
/// 一点纵深错开（方向不变），避免叠成一条完全重合的隐形直线；不同频段
/// 只有在各声道电平占比不同时才会真正分开。
inline void buildBeads(const AudioVisualData& frame, const VisualGains& gains,
                       VolumeParams& params) {
    params.beads.fill(Bead{});
    params.beadCount = kNumSubBands * 2;

    // 声道 → 扬声器方向与槽位。位置取实际渲染位置（角落布局下就是墙角）。
    // 球的水平方向 = 该子带在所有方向声道上的电平加权落点，从听音位看出去；
    // 它只由本频段的声道电平差决定，不跟随全频带声像十字 / 射线晃动。
    std::array<GlVec3, kMaxChannels> dirByChannel{};
    std::array<int, kMaxChannels> slotByChannel{};
    std::array<bool, kMaxChannels> hasDir{};
    slotByChannel.fill(-1);
    for (int i = 0; i < params.speakerCount; ++i) {
        const int ch = params.speakerChannel[static_cast<std::size_t>(i)];
        if (ch < 0 || ch >= kMaxChannels) continue;
        dirByChannel[static_cast<std::size_t>(ch)] =
            normalizeGl(params.speakers[static_cast<std::size_t>(i)]);
        slotByChannel[static_cast<std::size_t>(ch)] = i;
        hasDir[static_cast<std::size_t>(ch)] = true;
    }

    struct Candidate {
        int ch = -1;
        int slot = -1;
        float share = 0.0f;
        GlVec3 dir{};
    };

    for (int band = 0; band < kNumSubBands; ++band) {
        const auto& sb = frame.subBands[static_cast<std::size_t>(band)];
        const float energy = clampUnit(sb.energy * gains.energy);
        // 门限压到 0.025：衰减尾部仍留在表里，由 shader 在低能量区平滑淡出。
        // 早期 0.085 的硬门限会让仍有亮度的球在一帧内突然消失。
        if (energy < 0.025f) continue;
        // 距离用未经显示增益的原始子带电平：用户给的锚点是真实 dBFS
        // （-20 dBFS = 0.75m，0 dBFS 贴脸，-40 dBFS 到音箱前）。
        const float level = clampUnit(sb.energy);

        std::array<Candidate, kMaxChannels> candidates{};
        std::array<int, kMaxChannels> candidateOfChannel{};
        candidateOfChannel.fill(-1);
        int candidateCount = 0;
        float shareSum = 0.0f;

        const int channelLimit = std::clamp(frame.numChannels, 0, kMaxChannels);
        for (int c = 0; c < channelLimit; ++c) {
            if (!hasDir[static_cast<std::size_t>(c)]) continue;
            const float share =
                frame.subBandChannelShare[static_cast<std::size_t>(band)]
                                         [static_cast<std::size_t>(c)];
            if (share < 0.04f) continue;
            if (frame.channelEnergy[static_cast<std::size_t>(c)] < 0.02f) continue;

            candidateOfChannel[static_cast<std::size_t>(c)] = candidateCount;
            candidates[static_cast<std::size_t>(candidateCount)] =
                Candidate{c, slotByChannel[static_cast<std::size_t>(c)], share,
                          dirByChannel[static_cast<std::size_t>(c)]};
            shareSum += share;
            ++candidateCount;
        }

        const float magnitude = clampUnit(sb.energyVectorMagnitude);
        // 没有可归属的声道就不造球：宁可少一颗，也不把球放到没有射线的
        // 旧 rE 方向上（那正是「球不在射线上」的来源）。
        if (candidateCount == 0) continue;
        const float correlation = std::clamp(sb.correlation, -1.0f, 1.0f);
        const float fuse = 0.55f * clampUnit(correlation) + 0.45f * magnitude;
        // 分析器为本子带给出了同源分组：同组声道（例如同一个单声道信号
        // 同时出现在 L/R）必须合成一颗幻像球，而不是每个声道各一颗。
        // 旧数据 / 手工构造的帧没有分组信息，继续走下面的相邻对规则。
        const bool hasGroups = frame.subBandChannelGroupCount[band] > 0;
        const float bn = bandNorm(band);
        // 单颗球是「频段颗粒」而不是整团能量，但最大体积要足以让基频 /
        // 主音明显压过泛音：低频基础半径 4.0cm、高频 1.6cm，再乘上
        // 电平对比（0.70–1.45 倍）。31 颗叠加时仍远小于房间。
        const float baseRadius = 0.040f + (0.016f - 0.040f) * bn;

        const auto seed0 = beadSeed(band, 0);

        // ---- 融合（无分组信息时的回退）：一颗幻像球放在候选扬声器的
        // 能量加权方向上 ----
        // 方向只由本子带在各声道的电平占比决定：按占比加权实际渲染扬声器
        // 位置，再从听音位原点沿该方向放置。全频带声像十字 / 射线描述的是
        // 整体声像，多声道时小球不跟随它改变投射方向。
        if (!hasGroups && (candidateCount <= 1 || fuse >= 0.55f)) {
            GlVec3 end{};
            float endWeight = 0.0f;
            for (int i = 0; i < candidateCount; ++i) {
                const auto& cand = candidates[static_cast<std::size_t>(i)];
                const auto& sp = params.speakers[static_cast<std::size_t>(cand.slot)];
                end.x += sp.x * cand.share;
                end.y += sp.y * cand.share;
                end.z += sp.z * cand.share;
                endWeight += cand.share;
            }

            GlVec3 dir = candidates[0].dir;
            GlVec3 pos{};
            if (endWeight > 1e-6f) {
                end.x /= endWeight;
                end.y /= endWeight;
                end.z /= endWeight;
                const float len =
                    std::sqrt(end.x * end.x + end.y * end.y + end.z * end.z);
                // 对称抵消（如等电平左右环绕）时加权落点几乎回到原点，
                // 方向没有定义：球心留在原点，不对近零向量做归一化。
                if (len > 0.05f) {
                    dir = GlVec3{end.x / len, end.y / len, end.z / len};
                    const float distance =
                        beadDistanceForEnergy(level, roomWallDistance(dir));
                    pos = GlVec3{dir.x * distance, dir.y * distance, dir.z * distance};
                }
            }

            auto& bead = params.beads[static_cast<std::size_t>(band * 2)];
            bead.pos = scatterBead(pos, level, seed0);
            bead.radius = baseRadius * (0.70f + 0.75f * energy) * (1.0f + 0.18f * fuse);
            bead.energy = energy;
            bead.freq = bn;
            bead.seed = seed0;
            bead.family = static_cast<float>(familyFromDir(dir));
            continue;
        }

        // ---- 并组：同源声道合成一颗，再按占比取前二 ----
        std::array<int, kMaxChannels> parent{};
        for (int i = 0; i < candidateCount; ++i)
            parent[static_cast<std::size_t>(i)] = i;

        auto findRoot = [&parent](int i) {
            while (parent[static_cast<std::size_t>(i)] != i) {
                parent[static_cast<std::size_t>(i)] =
                    parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(i)])];
                i = parent[static_cast<std::size_t>(i)];
            }
            return i;
        };
        auto unite = [&findRoot, &parent](int i, int j) {
            const int ri = findRoot(i);
            const int rj = findRoot(j);
            if (ri != rj) parent[static_cast<std::size_t>(rj)] = ri;
        };

        if (hasGroups) {
            // 分析器按频域相干把「同一个子带信号」的声道分到同一组。
            // 组号与声道索引一一对应，和几何是否相邻无关：L/R 中间隔着
            // 中置时仍属同一组，只出一颗位于中间的球。
            std::array<int, kMaxChannels> firstOfGroup{};
            firstOfGroup.fill(-1);
            for (int i = 0; i < candidateCount; ++i) {
                const int ch = candidates[static_cast<std::size_t>(i)].ch;
                if (ch < 0 || ch >= kMaxChannels) continue;
                const int g = frame.subBandChannelGroup[band][ch];
                if (g < 0) continue;  // 释放尾巴 / 无信号：按独立声道处理
                if (firstOfGroup[static_cast<std::size_t>(g)] < 0)
                    firstOfGroup[static_cast<std::size_t>(g)] = i;
                else
                    unite(firstOfGroup[static_cast<std::size_t>(g)], i);
            }
        } else {
            // 回退：相邻且相关的声道先并组（旧口径）。
            for (int p = 0; p < params.channelLinkCount; ++p) {
                const auto& link = params.channelLinks[static_cast<std::size_t>(p)];
                if (link.correlation < 0.35f) continue;
                if (link.a < 0 || link.b < 0 || link.a >= kMaxChannels ||
                    link.b >= kMaxChannels)
                    continue;
                const int i = candidateOfChannel[static_cast<std::size_t>(link.a)];
                const int j = candidateOfChannel[static_cast<std::size_t>(link.b)];
                if (i >= 0 && j >= 0) unite(i, j);
            }
        }

        struct Group {
            float weight = 0.0f;
            GlVec3 dir{};
            GlVec3 point{};  ///< 组内扬声器实际渲染位置的加权平均（墙上的落点）
            int count = 0;
        };
        std::array<Group, kMaxChannels> groups{};
        std::array<int, kMaxChannels> groupOfRoot{};
        groupOfRoot.fill(-1);
        int groupCount = 0;

        for (int i = 0; i < candidateCount; ++i) {
            const int root = findRoot(i);
            int g = groupOfRoot[static_cast<std::size_t>(root)];
            if (g < 0) {
                g = groupCount++;
                groupOfRoot[static_cast<std::size_t>(root)] = g;
            }
            const auto& cand = candidates[static_cast<std::size_t>(i)];
            auto& group = groups[static_cast<std::size_t>(g)];
            group.weight += cand.share;
            group.dir.x += cand.dir.x * cand.share;
            group.dir.y += cand.dir.y * cand.share;
            group.dir.z += cand.dir.z * cand.share;
            const auto& sp = params.speakers[static_cast<std::size_t>(cand.slot)];
            group.point.x += sp.x * cand.share;
            group.point.y += sp.y * cand.share;
            group.point.z += sp.z * cand.share;
            ++group.count;
        }

        std::array<int, kMaxChannels> order{};
        for (int i = 0; i < groupCount; ++i) order[static_cast<std::size_t>(i)] = i;
        std::sort(order.begin(), order.begin() + groupCount, [&groups](int a, int b) {
            return groups[static_cast<std::size_t>(a)].weight >
                   groups[static_cast<std::size_t>(b)].weight;
        });

        const int take = std::min(2, groupCount);
        float selectedWeight = 0.0f;
        for (int i = 0; i < take; ++i)
            selectedWeight += groups[static_cast<std::size_t>(order[static_cast<std::size_t>(i)])]
                                  .weight;

        for (int slot = 0; slot < take; ++slot) {
            const auto& group =
                groups[static_cast<std::size_t>(order[static_cast<std::size_t>(slot)])];
            const float share =
                selectedWeight > 1e-6f ? group.weight / selectedWeight
                                       : 1.0f / static_cast<float>(take);

            GlVec3 dir = normalizeGl(group.dir);
            GlVec3 pos{};
            if (group.weight > 1e-6f) {
                // 组的落点 = 组内扬声器实际位置的加权平均；方向从听音位
                // 原点看出去，因此只由该组各声道的电平占比决定。
                const GlVec3 end{group.point.x / group.weight,
                                 group.point.y / group.weight,
                                 group.point.z / group.weight};
                const float len =
                    std::sqrt(end.x * end.x + end.y * end.y + end.z * end.z);
                if (len > 0.05f) {
                    dir = GlVec3{end.x / len, end.y / len, end.z / len};
                    const float distance =
                        beadDistanceForEnergy(level, roomWallDistance(dir));
                    pos = GlVec3{dir.x * distance, dir.y * distance, dir.z * distance};
                }
            }

            auto& bead =
                params.beads[static_cast<std::size_t>(band * 2 + slot)];
            const float slotSeed = beadSeed(band, slot);
            bead.pos = scatterBead(pos, level, slotSeed);
            bead.radius = baseRadius * (0.70f + 0.75f * energy) *
                          (0.90f + 0.16f * static_cast<float>(group.count)) *
                          (1.0f + 0.18f * (1.0f - fuse));
            bead.energy = energy * share;
            bead.freq = bn;
            bead.seed = slotSeed;
            bead.family = static_cast<float>(familyFromDir(dir));
        }
    }
}

/// 每帧比较所有活跃球，找出「主体」并给每颗球一个显著度。
///
/// 口径：
///   * 分数 = 该球实际分到的能量（融合球 = 子带能量，分裂球 = 子带能量 × 占比）；
///   * 主体显著性 = 最大分数相对平均分数的领先量。频谱平坦（所有球一样响）时
///     没有主体，显著度为 0——不会把整簇球一起放大；
///   * 单颗球本身就是主体，显著度为 1；
///   * 每颗球的 focus = subject × (score / best)^4，只有最靠前的分量能拿到高值。
/// 放大只改渲染表现：shader 放大核、提亮并加柔光；逐帧平滑由 BeadSmoother 负责。
inline void assignSubjectFocus(VolumeParams& params) {
    params.subjectFocus = 0.0f;

    float best = 0.0f;
    float sum = 0.0f;
    int count = 0;
    for (int i = 0; i < params.beadCount; ++i) {
        const float e = params.beads[static_cast<std::size_t>(i)].energy;
        if (e <= 0.002f) continue;
        best = std::max(best, e);
        sum += e;
        ++count;
    }
    if (count == 0 || best <= 1e-6f) return;

    const float mean = sum / static_cast<float>(count);
    const float contrast = 1.0f - mean / best;  // 0 = 完全平坦，→1 = 一枝独秀
    const float subject =
        count == 1 ? 1.0f : smoothstepUnit(0.10f, 0.42f, contrast);
    params.subjectFocus = subject;
    if (subject <= 1e-4f) return;

    for (int i = 0; i < params.beadCount; ++i) {
        auto& bead = params.beads[static_cast<std::size_t>(i)];
        if (bead.energy <= 0.002f) continue;
        const float ratio = clampUnit(bead.energy / best);
        bead.focus = subject * std::pow(ratio, 4.0f);
    }
}

} // namespace detail

/// 相邻两帧之间对球簇输出做时间平滑。只影响显示，不改变声学口径：
///   * 能量：起音约 55ms、收尾约 160ms，消除「一亮一灭」的颗粒感；
///     核心层已有更长的子带释放，这里只补最后一小段；
///   * 位置：约 220ms 低通，声像微动 / 频段切换时球心不会逐帧抖动；
///   * 半径 / 主体显著度：约 180ms / 300ms，主体切换时不再突然放大缩小；
///   * 新出现的球直接落到原始位置，避免从上一处旧坐标滑过来；
///   * 正在消失的球保留上一位置和颜色，在原地淡出（不会跳回原点）。
struct BeadSmoother {
    double lastTimeSeconds = -1.0;
    std::array<Bead, kMaxBeads> beads{};
    float subjectFocus = 0.0f;
};

namespace detail {

inline float approach(float current, float target, double dt, double tau) noexcept {
    if (dt <= 0.0 || tau <= 0.0) return current;
    const float a = static_cast<float>(1.0 - std::exp(-dt / tau));
    return current + (target - current) * a;
}

inline GlVec3 approachVec(const GlVec3& current, const GlVec3& target,
                          double dt, double tau) noexcept {
    if (dt <= 0.0 || tau <= 0.0) return current;
    const float a = static_cast<float>(1.0 - std::exp(-dt / tau));
    return GlVec3{current.x + (target.x - current.x) * a,
                  current.y + (target.y - current.y) * a,
                  current.z + (target.z - current.z) * a};
}

inline void smoothBeads(VolumeParams& params, BeadSmoother& state, double timestamp) {
    const bool first = state.lastTimeSeconds < 0.0;
    const double rawDt = first ? 0.0 : timestamp - state.lastTimeSeconds;
    state.lastTimeSeconds = timestamp;

    // 时间戳倒退（换文件 / 分析器重置）：不要用旧状态做插值，直接重新起步。
    if (!first && rawDt < -0.05) {
        for (int i = 0; i < params.beadCount; ++i)
            state.beads[static_cast<std::size_t>(i)] =
                params.beads[static_cast<std::size_t>(i)];
        state.subjectFocus = params.subjectFocus;
        return;
    }

    if (first) {
        for (int i = 0; i < params.beadCount; ++i)
            state.beads[static_cast<std::size_t>(i)] =
                params.beads[static_cast<std::size_t>(i)];
        state.subjectFocus = params.subjectFocus;
        return;
    }

    const double dt = std::clamp(rawDt, 0.0, 0.10);

    for (int i = 0; i < params.beadCount; ++i) {
        const auto o = static_cast<std::size_t>(i);
        const Bead raw = params.beads[o];
        Bead& s = state.beads[o];

        if (dt <= 0.0) {  // 没有新的分析帧：原样复用上一帧的平滑结果
            params.beads[o] = s;
            continue;
        }

        if (raw.energy > 0.002f) {
            const bool wasAlive = s.energy > 0.004f;
            const double tauE = raw.energy >= s.energy ? 0.120 : 0.320;
            s.energy = approach(s.energy, raw.energy, dt, tauE);
            s.radius = approach(s.radius, raw.radius, dt, 0.350);
            s.focus = approach(s.focus, raw.focus, dt, 0.650);
            s.freq = raw.freq;
            s.family = raw.family;
            s.seed = raw.seed;
            s.pos = wasAlive ? approachVec(s.pos, raw.pos, dt, 0.280) : raw.pos;
        } else {
            // 频段已经退出：保留位置 / 颜色，在原地把亮度和体积收掉。
            s.energy = approach(s.energy, 0.0f, dt, 0.320);
            s.focus = approach(s.focus, 0.0f, dt, 0.650);
            s.radius = approach(s.radius, 0.0f, dt, 0.400);
        }

        params.beads[o] = s;
    }

    state.subjectFocus = approach(state.subjectFocus, params.subjectFocus, dt, 0.900);
    params.subjectFocus = state.subjectFocus;
}

} // namespace detail

/// 用一帧分析结果覆盖 params 中由音频驱动的字段。
/// 传入 smoother 时，球簇的位置 / 能量 / 半径 / 主体显著度会在相邻帧之间
/// 做时间平滑；不传则输出原始映射值（测试与无状态调用方保持原样）。
///
/// `renderTimeSeconds` 是 GL 线程的单调时钟。分析帧以 hop（默认约 93.75Hz）
/// 更新，显示器通常 60/120Hz：如果平滑仍以分析帧时间戳为步长，就会出现
/// 「有的渲染帧数值不变、下一帧一次跳两跳」的节拍（judder）。传入渲染
/// 时钟后，平滑在每个渲染帧都推进一小步，画面连续；分析目标仍然是离散的。
/// 传负数表示沿用分析帧时间戳（测试 / 无渲染循环的调用方）。
inline void applyAudioFrame(const AudioVisualData& frame, const VisualGains& gains,
                            VolumeParams& params, BeadSmoother* smoother = nullptr,
                            double renderTimeSeconds = -1.0) {
    const BandFeatures& f = frame.fullBand;

    params.posA = positionToGl(f.position);

    // 角落布局把扬声器画到墙角，但 fullBand.position 仍按原始角度计算。
    // 只有一个方向声道发声时，让声像十字 / 喷射射线终点跟随该扬声器的
    // 实际渲染方向（保持原半径）：子带球的方向就是该声道的电平加权方向，
    // 三者因此共线，球落在射线上。
    {
        int dominant = -1;
        float dominantEnergy = 0.0f;
        int audible = 0;
        for (int i = 0; i < params.speakerCount; ++i) {
            const int ch = params.speakerChannel[static_cast<std::size_t>(i)];
            if (ch < 0 || ch >= frame.numChannels || ch >= kMaxChannels) continue;
            const float e =
                clampUnit(frame.channelEnergy[static_cast<std::size_t>(ch)]);
            if (e <= 0.04f) continue;
            ++audible;
            if (e > dominantEnergy) {
                dominantEnergy = e;
                dominant = i;
            }
        }
        if (audible == 1 && dominant >= 0) {
            const float len = std::sqrt(params.posA.x * params.posA.x +
                                        params.posA.y * params.posA.y +
                                        params.posA.z * params.posA.z);
            if (len > 1e-4f) {
                const GlVec3 dir = detail::normalizeGl(
                    params.speakers[static_cast<std::size_t>(dominant)]);
                params.posA = GlVec3{dir.x * len, dir.y * len, dir.z * len};
            }
        }
    }

    params.energyA = clampUnit(f.energy * gains.energy);
    params.diffusion = clampUnit(f.diffusion * gains.diffusion);

    // 相关权重：1 完全采用分析值；0 时回到中性（不做任何各向异性拉伸）。
    // 注意这里不是「乘以权重」——相关系数为 0 本身有明确含义（无关），
    // 权重 0 应当表示「不利用这条信息」，而不是「当作完全无关」。
    params.correlation =
        std::clamp(1.0f + (f.correlation - 1.0f) * gains.correlation, -1.0f, 1.0f);

    params.freq = clampUnit(f.centroid);
    params.wet = clampUnit(f.wet);

    // 扬声器活动度：逐声道电平 → 喷射射线。没出声的扬声器保持 0，
    // shader 就不会给它画射线（但光点仍留在墙上，位置始终可见）。
    params.lfeEnergy = clampUnit(frame.lfeEnergy);
    params.lfePulseCount =
        std::clamp(frame.lfePulseCount, 0, static_cast<int>(luminous::kMaxLfePulses));
    for (int i = 0; i < params.lfePulseCount; ++i) {
        const auto& src = frame.lfePulses[static_cast<std::size_t>(i)];
        params.lfePulses[static_cast<std::size_t>(i)].ageSeconds =
            std::max(0.0f, src.ageSeconds);
        params.lfePulses[static_cast<std::size_t>(i)].strength =
            clampUnit(src.strength);
    }
    for (int i = 0; i < params.speakerCount; ++i) {
        const int ch = params.speakerChannel[static_cast<std::size_t>(i)];
        const bool valid = ch >= 0 && ch < frame.numChannels && ch < kMaxChannels;
        params.speakerEnergy[static_cast<std::size_t>(i)] =
            valid ? clampUnit(frame.channelEnergy[ch]) : 0.0f;

        auto& wave = params.speakerWaveform[static_cast<std::size_t>(i)];
        if (valid) {
            for (int p = 0; p < kWaveformPoints; ++p)
                wave[static_cast<std::size_t>(p)] =
                    std::clamp(frame.channelWaveform[ch][p], -1.0f, 1.0f);
        } else {
            wave.fill(0.0f);
        }
    }

    // 相邻声道对：只保留当前分析器真实存在的声道，避免布局切换时索引越界。
    params.channelLinkCount = 0;
    for (int p = 0; p < frame.channelPairCount && p < kMaxPairLinks; ++p) {
        const auto& link = frame.channelPairs[static_cast<std::size_t>(p)];
        if (link.a < 0 || link.b < 0 || link.a >= frame.numChannels || link.b >= frame.numChannels)
            continue;
        params.channelLinks[static_cast<std::size_t>(params.channelLinkCount++)] =
            ChannelLink{link.a, link.b, link.correlation, link.energy};
    }

    // 31 子带 × 相关性融合/分裂 → 信号驱动的球列表。
    detail::buildBeads(frame, gains, params);
    detail::assignSubjectFocus(params);
    if (smoother != nullptr)
        detail::smoothBeads(params, *smoother,
                            renderTimeSeconds >= 0.0 ? renderTimeSeconds
                                                     : frame.timestampSeconds);

    // 事件 B：v1 的 shader 只有一个事件槽，取「剩余能量」最大者。
    // 剩余能量 = 触发能量 × 寿命内的线性余量，避免已接近熄灭的事件抢占。
    const float life = std::max(0.05f, gains.eventLifetimeSeconds);
    const EventSource* best = nullptr;
    float bestEnergy = 0.0f;

    for (int i = 0; i < frame.eventCount; ++i) {
        const EventSource& e = frame.events[i];
        const float remaining = std::max(0.0f, 1.0f - e.ageSeconds / life);
        const float weighted = e.energy * remaining;
        if (weighted > bestEnergy) {
            bestEnergy = weighted;
            best = &e;
        }
    }

    if (best != nullptr) {
        params.posB = positionToGl(best->position);
        params.energyB = clampUnit(bestEnergy * gains.event);
    } else {
        params.energyB = 0.0f;
    }
}

} // namespace luminous::render
