#include "lp/wav_writer.h"

#include <cstring>

namespace lp {
namespace {

void put16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFF));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void putTag(std::vector<uint8_t>& b, const char* t) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(t[i]));
}

// 写 RIFF 头；dataSizeFrames 为当前已写帧数（关闭时用 0xFFFFFFFF 占位再回填）
std::vector<uint8_t> makeHeader(int sampleRate, int channels, uint64_t mask, uint64_t dataBytes) {
  const uint32_t blockAlign = static_cast<uint32_t>(channels) * 4u;
  const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * blockAlign;
  std::vector<uint8_t> fmt;
  put16(fmt, 0xFFFE); // WAVE_FORMAT_EXTENSIBLE
  put16(fmt, static_cast<uint16_t>(channels));
  put32(fmt, static_cast<uint32_t>(sampleRate));
  put32(fmt, byteRate);
  put16(fmt, static_cast<uint16_t>(blockAlign));
  put16(fmt, 32);
  put16(fmt, 22); // cbSize
  put16(fmt, 32); // wValidBitsPerSample
  put32(fmt, static_cast<uint32_t>(mask));
  // SubFormat: KSDATAFORMAT_SUBTYPE_IEEE_FLOAT {00000003-0000-0010-8000-00AA00389B71}
  put32(fmt, 0x00000003);
  put16(fmt, 0x0000);
  put16(fmt, 0x0010);
  fmt.insert(fmt.end(), {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71});

  std::vector<uint8_t> h;
  putTag(h, "RIFF");
  put32(h, static_cast<uint32_t>(4 + (8 + fmt.size()) + (8 + dataBytes)));
  putTag(h, "WAVE");
  putTag(h, "fmt ");
  put32(h, static_cast<uint32_t>(fmt.size()));
  h.insert(h.end(), fmt.begin(), fmt.end());
  putTag(h, "data");
  put32(h, static_cast<uint32_t>(dataBytes));
  return h;
}

} // namespace

WavWriter::~WavWriter() { close(); }

bool WavWriter::open(const std::string& path, int sampleRate, int channels, uint64_t channelMask) {
  close();
  err_.clear();
  failed_ = false;
  if (sampleRate <= 0 || channels <= 0 || channels > 32) {
    err_ = "invalid sample rate or channel count";
    return false;
  }
  path_ = path;
  sampleRate_ = sampleRate;
  channels_ = channels;
  mask_ = channelMask;
  frames_ = 0;
#ifdef _WIN32
  file_ = nullptr;
  if (fopen_s(&file_, path.c_str(), "wb") != 0) file_ = nullptr;
#else
  file_ = std::fopen(path.c_str(), "wb");
#endif
  if (!file_) {
    err_ = "cannot open for write: " + path;
    return false;
  }
  const auto header = makeHeader(sampleRate, channels, mask_, 0);
  if (std::fwrite(header.data(), 1, header.size(), file_) != header.size()) {
    err_ = "header write failed";
    close();
    return false;
  }
  return true;
}

bool WavWriter::writePlanar(const float* const* planar, int channels, int frames) {
  if (!file_ || failed_ || frames <= 0) return !failed_;
  if (channels != channels_) {
    err_ = "channel count mismatch";
    failed_ = true;
    return false;
  }
  interleave_.resize(static_cast<size_t>(frames) * static_cast<size_t>(channels_));
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels_; ++c)
      interleave_[static_cast<size_t>(i) * static_cast<size_t>(channels_) + static_cast<size_t>(c)] =
          (planar && planar[c]) ? planar[c][i] : 0.0f;
  const size_t bytes = interleave_.size() * sizeof(float);
  if (std::fwrite(interleave_.data(), 1, bytes, file_) != bytes) {
    err_ = "data write failed";
    failed_ = true;
    return false;
  }
  frames_ += frames;
  return true;
}

bool WavWriter::close() {
  if (!file_) return true;
  const int64_t frames = frames_;
  const bool failed = failed_;
  // 回填 RIFF/data 大小
  bool ok = !failed;
  if (ok) {
    const uint64_t dataBytes = static_cast<uint64_t>(frames) * static_cast<uint64_t>(channels_) * 4ull;
    const auto header = makeHeader(sampleRate_, channels_, mask_, dataBytes);
    if (fseek(file_, 0, SEEK_SET) != 0 || std::fwrite(header.data(), 1, header.size(), file_) != header.size()) ok = false;
  }
  if (std::fclose(file_) != 0) ok = false;
  file_ = nullptr;
  if (!ok && err_.empty()) err_ = "finalize failed";
  return ok;
}

} // namespace lp