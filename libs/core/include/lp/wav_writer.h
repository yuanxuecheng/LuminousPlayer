#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace lp {

// 32-bit IEEE float WAV 写入器（WAVE_FORMAT_EXTENSIBLE + dwChannelMask，支持任意多声道）
// 用于 lp-cli decode 输出与测试；非实时路径。
class WavWriter {
public:
  WavWriter() = default;
  ~WavWriter();
  WavWriter(const WavWriter&) = delete;
  WavWriter& operator=(const WavWriter&) = delete;

  bool open(const std::string& path, int sampleRate, int channels, uint64_t channelMask = 0);
  // planar float32 → 交织写入
  bool writePlanar(const float* const* planar, int channels, int frames);
  bool close();
  bool isOpen() const noexcept { return file_ != nullptr; }
  int64_t framesWritten() const noexcept { return frames_; }
  const std::string& lastError() const noexcept { return err_; }

private:
  std::FILE* file_ = nullptr;
  int sampleRate_ = 48000;
  int channels_ = 0;
  uint64_t mask_ = 0;
  int64_t frames_ = 0;
  bool failed_ = false;
  std::string path_;
  std::string err_;
  std::vector<float> interleave_;
};

} // namespace lp