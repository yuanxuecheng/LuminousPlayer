#include "lp/mock_signal_decoder.h"

#include <algorithm>
#include <cmath>

namespace lp {
namespace {
constexpr double kPi = 3.14159265358979323846;
}

MockSignalDecoder::MockSignalDecoder(ic::LayoutTarget layout, int sampleRate, double durationSec, float level)
    : layout_(std::move(layout)), fs_(sampleRate > 0 ? sampleRate : 48000),
      totalFrames_(static_cast<int64_t>(durationSec * static_cast<double>(fs_))) {
  const int n = std::max(1, layout_.channelCount());
  amp_.assign(static_cast<size_t>(n), level);
  freq_.assign(static_cast<size_t>(n), 0.0);
  for (int c = 0; c < n; ++c) freq_[static_cast<size_t>(c)] = 500.0 + 250.0 * static_cast<double>(c);
}

void MockSignalDecoder::setChannelAmplitudes(std::vector<float> amplitudes) {
  for (size_t i = 0; i < amp_.size() && i < amplitudes.size(); ++i) amp_[i] = amplitudes[i];
}

void MockSignalDecoder::setFrequencies(std::vector<double> freqs) {
  for (size_t i = 0; i < freq_.size() && i < freqs.size(); ++i) freq_[i] = freqs[i];
}

bool MockSignalDecoder::open(const ic::MediaInfo&, const ic::TrackInfo&, const ic::LayoutTarget& target) {
  if (!target.empty()) layout_ = target;
  const int n = std::max(1, layout_.channelCount());
  if (static_cast<int>(amp_.size()) < n) amp_.resize(static_cast<size_t>(n), 0.25f);
  if (static_cast<int>(freq_.size()) < n) {
    const size_t old = freq_.size();
    freq_.resize(static_cast<size_t>(n));
    for (size_t c = old; c < freq_.size(); ++c) freq_[c] = 500.0 + 250.0 * static_cast<double>(c);
  }
  return true;
}

int MockSignalDecoder::readFrames(float* const* planar, int maxFrames) {
  if (pos_ >= totalFrames_ || maxFrames <= 0 || !planar) return 0;
  const int n = static_cast<int>(std::min<int64_t>(maxFrames, totalFrames_ - pos_));
  const int ch = layout_.channelCount();
  for (int c = 0; c < ch && c < static_cast<int>(amp_.size()); ++c) {
    if (!planar[c]) continue;
    const double a = static_cast<double>(amp_[static_cast<size_t>(c)]);
    const double w = 2.0 * kPi * freq_[static_cast<size_t>(c)] / static_cast<double>(fs_);
    for (int i = 0; i < n; ++i) planar[c][i] = static_cast<float>(a * std::sin(w * static_cast<double>(pos_ + i)));
  }
  pos_ += n;
  return n;
}

void MockSignalDecoder::seek(int64_t ptsUs) {
  pos_ = std::clamp<int64_t>(ptsUs * fs_ / 1000000, 0, totalFrames_);
}

} // namespace lp