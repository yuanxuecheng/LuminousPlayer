// ic::IDecoder 适配器实现：包装 lpjoc::LpJocDecoder。
// 依赖边界见 lpjoc/lp_joc_ic_decoder.h 文件头；本文件不链接 immersive-core 库。
#include "lpjoc/lp_joc_ic_decoder.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

namespace lpjoc {

namespace {
// 方位角符号约定（两侧都以 0°=正前、正值方向相反，务必换算）：
//   · ic/layout.h：正值 = 右（L = −30°，R = +30°）；
//   · lpjoc/object_renderer.h：正值 = 左（FL = +30°，FR = −30°）。
// 因此 ic → 内核取反，内核 → ic 也取反。
float toLpjocAzimuth(float icAzimuth) noexcept { return -icAzimuth; }
float toIcAzimuth(float lpjocAzimuth) noexcept { return -lpjocAzimuth; }
}  // namespace

LpJocIcDecoder::LpJocIcDecoder() = default;
LpJocIcDecoder::~LpJocIcDecoder() = default;

void LpJocIcDecoder::setEsData(std::vector<uint8_t> es) { es_ = std::move(es); }

void LpJocIcDecoder::setBedPlanar(const float* const* bed, int channels, int frames) {
  bedBuf_.clear();
  bedPtr_.clear();
  bedChannels_ = channels > 0 ? channels : 0;
  bedFrames_ = frames > 0 ? frames : 0;
  if (bed == nullptr || bedChannels_ <= 0 || bedFrames_ <= 0) return;
  bedBuf_.assign(bedChannels_, std::vector<float>(bedFrames_, 0.f));
  for (int c = 0; c < bedChannels_; ++c) {
    if (bed[c] != nullptr) {
      std::copy(bed[c], bed[c] + bedFrames_, bedBuf_[c].begin());
    }
  }
  bedPtr_.reserve(bedChannels_);
  for (int c = 0; c < bedChannels_; ++c) bedPtr_.push_back(bedBuf_[c].data());
}

void LpJocIcDecoder::setSampleRate(int sampleRate) {
  sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
}

void LpJocIcDecoder::setLatencyCompensation(bool enabled) { compensate_ = enabled; }

bool LpJocIcDecoder::configureTarget(const ic::LayoutTarget& target) {
  RenderTarget rt;
  if (target.empty()) {
    // 目标布局缺省：沿用内核 7.1.4，并反填 ic 布局（方位角换算到 ic 约定）。
    rt = makeDefault714();
    outputLayout_ = ic::LayoutTarget{};
    outputLayout_.name = rt.name;
    for (const auto& s : rt.speakers) {
      ic::Speaker is;
      is.name = s.name;
      is.azimuthDeg = toIcAzimuth(s.azimuthDeg);
      is.elevationDeg = s.elevationDeg;
      is.isLfe = s.isLfe;
      outputLayout_.speakers.push_back(is);
    }
  } else {
    outputLayout_ = target;
    rt.name = target.name;
    for (const auto& s : target.speakers) {
      RenderSpeaker rs;
      rs.name = s.name;
      rs.azimuthDeg = toLpjocAzimuth(s.azimuthDeg);
      rs.elevationDeg = s.elevationDeg;
      rs.isLfe = s.isLfe;
      rt.speakers.push_back(rs);
    }
  }
  decoder_.setTarget(rt);
  return !rt.speakers.empty();
}

bool LpJocIcDecoder::warmupDiscardLatency() {
  const int nCh = outputLayout_.channelCount();
  if (nCh <= 0) return false;
  std::vector<std::vector<float>> scratch(nCh, std::vector<float>(kQmfLatencySamples, 0.f));
  std::vector<float*> ptr(nCh);
  for (int c = 0; c < nCh; ++c) ptr[c] = scratch[c].data();
  int remain = kQmfLatencySamples;
  while (remain > 0) {
    const int got = decoder_.render(ptr.data(), remain);
    if (got <= 0) break;
    remain -= got;
  }
  return remain <= 0;
}

bool LpJocIcDecoder::open(const ic::MediaInfo& info, const ic::TrackInfo& track,
                          const ic::LayoutTarget& target) {
  lastError_.clear();
  open_ = false;

  if (es_.empty() && !info.path.empty()) {
    std::ifstream f(info.path, std::ios::binary);
    if (!f) {
      lastError_ = "cannot open ES file: " + info.path;
      return false;
    }
    es_.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  if (es_.empty()) {
    lastError_ = "ES data is empty";
    return false;
  }

  sampleRate_ = track.sampleRate > 0 ? track.sampleRate : 48000;
  if (!configureTarget(target)) {
    lastError_ = "target layout has no speakers";
    return false;
  }

  std::string err;
  if (!decoder_.open(es_.data(), es_.size(), bedPtr_, bedChannels_, bedFrames_, sampleRate_,
                     &err)) {
    lastError_ = err;
    return false;
  }

  open_ = true;
  if (compensate_) warmupDiscardLatency();
  durationSec_ = bedFrames_ > 0 ? static_cast<double>(bedFrames_) / sampleRate_ : 0.0;
  return true;
}

bool LpJocIcDecoder::openFromFile(const std::string& esPath, const float* const* bed,
                                 int bedChannels, int bedFrames, int sampleRate,
                                 std::string* error) {
  setBedPlanar(bed, bedChannels, bedFrames);
  setSampleRate(sampleRate);

  std::ifstream f(esPath, std::ios::binary);
  if (!f) {
    lastError_ = "cannot open ES file: " + esPath;
    if (error != nullptr) *error = lastError_;
    return false;
  }
  es_.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());

  ic::MediaInfo info;
  info.path = esPath;
  ic::TrackInfo track;
  track.sampleRate = sampleRate_;
  const bool ok = open(info, track, ic::LayoutTarget{});
  if (!ok && error != nullptr) *error = lastError_;
  return ok;
}

int LpJocIcDecoder::readFrames(float* const* planar, int maxFrames) {
  if (!open_) {
    lastError_ = "decoder not opened";
    return -1;
  }
  if (maxFrames <= 0) return 0;

  int produced = 0;
  while (produced < maxFrames) {
    const int got = decoder_.render(planar + produced, maxFrames - produced);
    if (got <= 0) break;
    produced += got;
  }
  return produced;
}

const ic::LayoutTarget& LpJocIcDecoder::outputLayout() const { return outputLayout_; }

void LpJocIcDecoder::seek(int64_t /*ptsUs*/) {
  // 内核整段持有 ES，无位置索引；seek 回到流首（ES 与床 PCM 不变），补偿模式下重新预热。
  if (!open_) return;
  decoder_.reset();
  std::string err;
  if (!decoder_.open(es_.data(), es_.size(), bedPtr_, bedChannels_, bedFrames_, sampleRate_,
                     &err)) {
    lastError_ = err;
    open_ = false;
    return;
  }
  if (compensate_) warmupDiscardLatency();
}

double LpJocIcDecoder::durationSec() const { return durationSec_; }
int LpJocIcDecoder::sampleRate() const { return sampleRate_; }

}  // namespace lpjoc
