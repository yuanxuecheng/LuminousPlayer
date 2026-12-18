#pragma once
#include "ic/probe.h"

#include <cstdint>
#include <string>
#include <vector>

namespace lp {

// M2 过渡解码器：调用外部 ffmpeg 进程把音频流解码为 f32le PCM（管道传输），
// 输出 planar float32，通道顺序/坐标由 outputLayout() 描述（PRD §6.3 IAudioDecoder / ic::IDecoder）。
// 说明：PRD 6.3 目标实现为进程内 libavcodec（FfmpegDecoder）；本类与之一一对应地实现同一 ic::IDecoder
// 契约，后续替换为进程内实现时上层（Session / lp-cli / GUI）无需改动。
class FfmpegCliDecoder final : public ic::IDecoder {
public:
  explicit FfmpegCliDecoder(std::string ffmpegExe = {});
  ~FfmpegCliDecoder() override;
  FfmpegCliDecoder(const FfmpegCliDecoder&) = delete;
  FfmpegCliDecoder& operator=(const FfmpegCliDecoder&) = delete;

  bool open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) override;
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t ptsUs) override;
  double durationSec() const override { return durationSec_; }
  int sampleRate() const override { return sampleRate_; }

  const std::string& lastError() const noexcept { return err_; }
  static std::string locateFfmpeg();

  // ffmpeg channel_layout 名（"5.1(side)" 等）→ 我方规范通道名顺序布局（按 ffmpeg 原生通道顺序）
  static ic::LayoutTarget layoutFromFfmpegLayout(const std::string& layoutName, int channels,
                                                 const ic::LayoutTarget& fallbackTarget);

private:
  bool startProcess(int64_t startUs);
  void stopProcess();

  std::string exe_;
  std::string path_;
  int streamIndex_ = -1;
  ic::LayoutTarget layout_;
  int channels_ = 0;
  int sampleRate_ = 48000;
  double durationSec_ = 0.0;
  std::string err_;
  bool failed_ = false;

  void* proc_ = nullptr;
  void* pipe_ = nullptr;
  std::vector<float> fbuf_;   // 已读入的交织 float
  size_t fpos_ = 0;           // fbuf_ 中已消费的 float 数
  std::vector<uint8_t> carry_; // 未凑满 4 字节的残留
};

} // namespace lp