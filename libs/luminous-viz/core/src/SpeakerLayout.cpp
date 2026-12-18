#include <luminous/SpeakerLayout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace luminous {
namespace {

struct AliasEntry {
    std::string_view alias;
    std::string_view canonical;
};

// 常见宿主/DAW 声道名 → BS.2051 规范名。
// 允许两套命名共存，避免插件壳与嵌入壳对不上号。
constexpr std::array<AliasEntry, 20> kAliases{{
    {"L", "M+030"},     {"R", "M-030"},     {"C", "M+000"},
    {"LFE", "LFE1"},    {"LFE2", "LFE2"},
    {"Ls", "M+110"},    {"Rs", "M-110"},
    {"Lss", "M+090"},   {"Rss", "M-090"},
    {"Lrs", "M+150"},   {"Rrs", "M-150"},
    {"Lw", "M+060"},    {"Rw", "M-060"},
    {"Ltf", "U+045"},   {"Rtf", "U-045"},
    {"Ltm", "U+090"},   {"Rtm", "U-090"},
    {"Ltr", "U+135"},   {"Rtr", "U-135"},
    {"LFE1", "LFE1"},
}};

constexpr std::string_view canonicalOf(std::string_view name) {
    for (const auto& e : kAliases)
        if (e.alias == name) return e.canonical;
    return name;
}

SpeakerChannel ch(std::string name, double az, double el, bool lfe = false) {
    SpeakerChannel c;
    c.name = std::move(name);
    c.azimuthDeg = az;
    c.elevationDeg = el;
    c.radius = 1.0;
    c.isLfe = lfe;
    return c;
}

// 角度全部为「方位角逆时针为正」口径：正值在左。
std::vector<SpeakerChannel> stereo() {
    return {ch("M+030", 30.0, 0.0), ch("M-030", -30.0, 0.0)};
}

std::vector<SpeakerChannel> surround51() {
    return {ch("M+030", 30.0, 0.0),  ch("M-030", -30.0, 0.0),
            ch("M+000", 0.0, 0.0),   ch("LFE1", 0.0, 0.0, true),
            ch("M+110", 110.0, 0.0), ch("M-110", -110.0, 0.0)};
}

std::vector<SpeakerChannel> surround514() {
    return {ch("M+030", 30.0, 0.0),   ch("M-030", -30.0, 0.0),
            ch("M+000", 0.0, 0.0),    ch("LFE1", 0.0, 0.0, true),
            ch("M+110", 110.0, 0.0),  ch("M-110", -110.0, 0.0),
            ch("U+045", 45.0, 45.0),  ch("U-045", -45.0, 45.0),
            ch("U+135", 135.0, 45.0), ch("U-135", -135.0, 45.0)};
}

std::vector<SpeakerChannel> surround714() {
    return {ch("M+030", 30.0, 0.0),   ch("M-030", -30.0, 0.0),
            ch("M+000", 0.0, 0.0),    ch("LFE1", 0.0, 0.0, true),
            ch("M+090", 90.0, 0.0),   ch("M-090", -90.0, 0.0),
            ch("M+150", 150.0, 0.0),  ch("M-150", -150.0, 0.0),
            ch("U+045", 45.0, 45.0),  ch("U-045", -45.0, 45.0),
            ch("U+135", 135.0, 45.0), ch("U-135", -135.0, 45.0)};
}

std::vector<SpeakerChannel> surround916() {
    return {ch("M+030", 30.0, 0.0),   ch("M-030", -30.0, 0.0),
            ch("M+000", 0.0, 0.0),    ch("LFE1", 0.0, 0.0, true),
            ch("M+060", 60.0, 0.0),   ch("M-060", -60.0, 0.0),
            ch("M+090", 90.0, 0.0),   ch("M-090", -90.0, 0.0),
            ch("M+150", 150.0, 0.0),  ch("M-150", -150.0, 0.0),
            ch("U+045", 45.0, 45.0),  ch("U-045", -45.0, 45.0),
            ch("U+090", 90.0, 45.0),  ch("U-090", -90.0, 45.0),
            ch("U+135", 135.0, 45.0), ch("U-135", -135.0, 45.0)};
}

} // namespace

SpeakerLayout::SpeakerLayout(std::string layoutName, std::vector<SpeakerChannel> channelList)
    : name_(std::move(layoutName)), channels_(std::move(channelList)) {
    resolvePairs();
}

int SpeakerLayout::indexOf(std::string_view channelName) const {
    for (std::size_t i = 0; i < channels_.size(); ++i)
        if (channels_[i].name == channelName) return static_cast<int>(i);

    const auto canonical = canonicalOf(channelName);
    if (canonical != channelName) {
        for (std::size_t i = 0; i < channels_.size(); ++i)
            if (channels_[i].name == canonical) return static_cast<int>(i);
    }
    return -1;
}

std::vector<int> SpeakerLayout::directionalIndices() const {
    std::vector<int> out;
    out.reserve(channels_.size());
    for (std::size_t i = 0; i < channels_.size(); ++i)
        if (!channels_[i].isLfe) out.push_back(static_cast<int>(i));
    return out;
}

std::vector<int> SpeakerLayout::lfeIndices() const {
    std::vector<int> out;
    for (std::size_t i = 0; i < channels_.size(); ++i)
        if (channels_[i].isLfe) out.push_back(static_cast<int>(i));
    return out;
}

int SpeakerLayout::directionalChannelCount() const {
    int n = 0;
    for (const auto& c : channels_)
        if (!c.isLfe) ++n;
    return n;
}

void SpeakerLayout::resolvePairs() {
    leftRight_ = {indexOf("M+030"), indexOf("M-030")};
    frontBack_ = {indexOf("M+000"), indexOf("M+150")};
}

SpeakerLayout SpeakerLayout::fromPreset(std::string_view presetName) {
    if (presetName == "2.0") return {"2.0", stereo()};
    if (presetName == "5.1") return {"5.1", surround51()};
    if (presetName == "5.1.4") return {"5.1.4", surround514()};
    if (presetName == "7.1.4") return {"7.1.4", surround714()};
    if (presetName == "9.1.6") return {"9.1.6", surround916()};
    return {};
}

std::vector<std::string> SpeakerLayout::presetNames() {
    return {"2.0", "5.1", "5.1.4", "7.1.4", "9.1.6"};
}

} // namespace luminous
