#pragma once
// ============================================================================
// Luminous/Core/SpeakerLayout.h — 声道布局模型
//
// 与 Louduck 的 LdkChannelConfig 一一对应（name / azimuth / elevation / is_lfe），
// 仅额外增加 radius 与关键声道对。方位角口径见 Geometry.h（逆时针为正）。
// ============================================================================

#include <luminous/Geometry.h>

#include <string>
#include <string_view>
#include <vector>

namespace luminous {

/// 布局中的一个声道。角度为度，radius 为归一化球面半径（1.0 = 单位球）。
struct SpeakerChannel {
    std::string name;
    double azimuthDeg = 0.0;    ///< 0 = 正前，逆时针为正（正值在左），[-180, 180]
    double elevationDeg = 0.0;  ///< 向上为正，[-90, 90]
    double radius = 1.0;        ///< 归一化半径；渲染时乘以房间尺度
    bool isLfe = false;         ///< LFE 无方向，禁止参与任何位置计算

    /// 单位方向向量（忽略 radius）。
    Vec3 direction() const { return cart(azimuthDeg, elevationDeg, 1.0); }

    /// 带半径的位置向量。
    Vec3 position() const { return cart(azimuthDeg, elevationDeg, radius); }
};

/// 关键声道对，用于计算声道间互相关（NCC）。索引无效时 valid() 为 false。
struct ChannelPair {
    int a = -1;
    int b = -1;

    bool valid() const { return a >= 0 && b >= 0; }
};

/// 扬声器布局。
///
/// 声道顺序完全由 channels 的排列决定，**禁止任何代码硬编码声道索引**；
/// 需要特定声道时一律通过 indexOf() 或关键声道对查找。
class SpeakerLayout {
public:
    SpeakerLayout() = default;
    SpeakerLayout(std::string layoutName, std::vector<SpeakerChannel> channelList);

    const std::string& name() const { return name_; }
    const std::vector<SpeakerChannel>& channels() const { return channels_; }
    int numChannels() const { return static_cast<int>(channels_.size()); }

    bool empty() const { return channels_.empty(); }

    /// 按名称查找声道索引，不存在返回 -1。
    int indexOf(std::string_view channelName) const;

    bool hasChannel(std::string_view channelName) const { return indexOf(channelName) >= 0; }

    /// 左右声道对（NCC 主用）。
    const ChannelPair& leftRightPair() const { return leftRight_; }
    /// 前后声道对（NCC 备用）；立体声等布局下可能无效。
    const ChannelPair& frontBackPair() const { return frontBack_; }

    /// 所有有方向声道的索引（排除 LFE）。
    std::vector<int> directionalIndices() const;

    /// 所有 LFE 声道的索引。
    std::vector<int> lfeIndices() const;

    /// 有方向声道的数量。
    int directionalChannelCount() const;

    /// 按关键声道对的名称重新解析索引。构造时自动调用；
    /// 手动修改 channels 后需再次调用。
    void resolvePairs();

    /// 从内置预设构造。未知名称返回空布局。
    static SpeakerLayout fromPreset(std::string_view presetName);

    /// 内置预设名称列表。
    static std::vector<std::string> presetNames();

private:
    std::string name_;
    std::vector<SpeakerChannel> channels_;
    ChannelPair leftRight_;
    ChannelPair frontBack_;
};

} // namespace luminous
