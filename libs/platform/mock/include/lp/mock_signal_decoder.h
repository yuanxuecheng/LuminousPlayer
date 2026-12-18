#pragma once
#include "ic/probe.h"

#include <cstdint>
#include <vector>

namespace lp {

// Mock 解码器：为每个通道生成不同频率的正弦（默认 0.25 峰值），用于无媒体文件的
// 全链路调试（Session → 环形缓冲 → MockAudioOutput → ISA 分析 → 可视化）。
class MockSignalDecoder final : public ic::IDecoder {
public:
  MockSignalDecoder(ic::LayoutTarget layout, int sampleRate = 48000, double durationSec = 5.0,
                    float level = 0.25f);

  void setChannelAmplitudes(std::vector<float> amplitudes);
  void setFrequencies(std::vector<double> freqs);

  bool open(const ic::MediaInfo&, const ic::TrackInfo&, const ic::LayoutTarget& target) override;
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t ptsUs) override;
  double durationSec() const override { return static_cast<double>(totalFrames_) / static_cast<double>(fs_); }
  int sampleRate() const override { return fs_; }

private:
  ic::LayoutTarget layout_;
  int fs_ = 48000;
  int64_t totalFrames_ = 0;
  int64_t pos_ = 0;
  std::vector<float> amp_;
  std::vector<double> freq_;
};

} // namespace lp