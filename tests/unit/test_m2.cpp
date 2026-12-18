// M2 组件单测：WavWriter / Mock 音频输出 / Mock 信号解码器 / FFmpeg 通道布局命名映射
#include "lp/ffmpeg_cli_decoder.h"
#include "lp/mock_audio_output.h"
#include "lp/mock_signal_decoder.h"
#include "lp/wav_writer.h"

#include "ic/layout.h"

#include "mini_test.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace lp;

namespace {

std::vector<uint8_t> readFile(const std::string& p) {
  std::vector<uint8_t> out;
  std::FILE* f = nullptr;
#ifdef _WIN32
  if (fopen_s(&f, p.c_str(), "rb") != 0) f = nullptr;
#else
  f = std::fopen(p.c_str(), "rb");
#endif
  if (!f) return out;
  std::fseek(f, 0, SEEK_END);
  const long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (n > 0) {
    out.resize(static_cast<size_t>(n));
    out.resize(std::fread(out.data(), 1, out.size(), f));
  }
  std::fclose(f);
  return out;
}

uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
  uint32_t v = 0;
  std::memcpy(&v, b.data() + off, 4);
  return v;
}
uint16_t rd16(const std::vector<uint8_t>& b, size_t off) {
  uint16_t v = 0;
  std::memcpy(&v, b.data() + off, 2);
  return v;
}

std::string namesCsv(const ic::LayoutTarget& t) {
  std::string s;
  for (size_t i = 0; i < t.speakers.size(); ++i) {
    if (i) s += ",";
    s += t.speakers[i].name;
  }
  return s;
}

} // namespace

TEST_CASE("WavWriter / 32-bit float 多声道 WAV 头与数据回读") {
  const std::string path = (std::filesystem::temp_directory_path() / "lp_test_wavwriter.wav").string();
  const int ch = 6;
  const int frames = 100;
  WavWriter w;
  REQUIRE(w.open(path, 48000, ch, 0x3f));
  std::vector<std::vector<float>> planar(static_cast<size_t>(ch), std::vector<float>(static_cast<size_t>(frames)));
  for (int c = 0; c < ch; ++c)
    for (int i = 0; i < frames; ++i) planar[static_cast<size_t>(c)][static_cast<size_t>(i)] = static_cast<float>(c) * 0.1f + static_cast<float>(i) * 0.001f;
  std::vector<const float*> ptrs(static_cast<size_t>(ch));
  for (int c = 0; c < ch; ++c) ptrs[static_cast<size_t>(c)] = planar[static_cast<size_t>(c)].data();
  // 分两次写入（第二次缓冲指针从第 40 帧开始），验证状态连续
  REQUIRE(w.writePlanar(ptrs.data(), ch, 40));
  std::vector<const float*> ptrs2(static_cast<size_t>(ch));
  for (int c = 0; c < ch; ++c) ptrs2[static_cast<size_t>(c)] = planar[static_cast<size_t>(c)].data() + 40;
  REQUIRE(w.writePlanar(ptrs2.data(), ch, 60));
  REQUIRE(w.close());
  CHECK_EQ(w.framesWritten(), int64_t(frames));

  const auto b = readFile(path);
  REQUIRE(b.size() > 80);
  CHECK(std::memcmp(b.data(), "RIFF", 4) == 0);
  CHECK(std::memcmp(b.data() + 8, "WAVE", 4) == 0);
  CHECK(std::memcmp(b.data() + 12, "fmt ", 4) == 0);
  CHECK_EQ(rd32(b, 16), uint32_t(40));       // fmt chunk size (EXTENSIBLE)
  CHECK_EQ(rd16(b, 20), uint16_t(0xFFFE));   // WAVE_FORMAT_EXTENSIBLE
  CHECK_EQ(rd16(b, 22), uint16_t(ch));
  CHECK_EQ(rd32(b, 24), uint32_t(48000));
  CHECK_EQ(rd16(b, 32), uint16_t(24));       // blockAlign = ch * 4
  CHECK_EQ(rd16(b, 34), uint16_t(32));       // wBitsPerSample
  CHECK_EQ(rd32(b, 40), uint32_t(0x3f));     // dwChannelMask
  CHECK_EQ(rd32(b, 4), uint32_t(b.size() - 8)); // RIFF size 回填
  CHECK(std::memcmp(b.data() + 60, "data", 4) == 0); // fmt 40 字节后紧跟 data（68 字节头）
  // 遍历 chunk 找 "data"
  size_t dataOff = 0;
  for (size_t i = 12; i + 8 <= b.size();) {
    const uint32_t sz = rd32(b, i + 4);
    if (std::memcmp(b.data() + i, "data", 4) == 0) { dataOff = i + 8; break; }
    i += 8 + sz + (sz & 1);
  }
  REQUIRE(dataOff > 0);
  CHECK_EQ(b.size() - dataOff, size_t(frames * ch * 4));
  for (int i = 0; i < frames; ++i) {
    for (int c = 0; c < ch; ++c) {
      float v = 0;
      std::memcpy(&v, b.data() + dataOff + (static_cast<size_t>(i) * ch + static_cast<size_t>(c)) * 4, 4);
      CHECK_NEAR(v, static_cast<float>(c) * 0.1f + static_cast<float>(i) * 0.001f, 1e-6);
    }
  }
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

TEST_CASE("MockSignalDecoder / 每通道独立正弦，频率符合 500+250·c，EOF 后返回 0") {
  ic::LayoutTarget lay = ic::makeBuiltinLayout("5.1");
  MockSignalDecoder dec(lay, 48000, 1.0, 0.25f);
  ic::MediaInfo info;
  ic::TrackInfo track;
  REQUIRE(dec.open(info, track, lay));
  const int n = 4800; // 0.1 s
  std::vector<std::vector<float>> buf(6, std::vector<float>(static_cast<size_t>(n)));
  std::vector<float*> ptrs(6);
  for (int c = 0; c < 6; ++c) ptrs[static_cast<size_t>(c)] = buf[static_cast<size_t>(c)].data();
  CHECK_EQ(dec.readFrames(ptrs.data(), n), n);
  for (int c = 0; c < 6; ++c) {
    float peak = 0;
    int zc = 0;
    for (int i = 0; i < n; ++i) {
      peak = std::max(peak, std::fabs(buf[static_cast<size_t>(c)][static_cast<size_t>(i)]));
      if (i > 0 && buf[static_cast<size_t>(c)][static_cast<size_t>(i - 1)] <= 0.0f &&
          buf[static_cast<size_t>(c)][static_cast<size_t>(i)] > 0.0f)
        ++zc;
    }
    CHECK_NEAR(peak, 0.25, 0.01);
    const double freq = static_cast<double>(zc) / (static_cast<double>(n) / 48000.0);
    CHECK_NEAR(freq, 500.0 + 250.0 * c, 15.0);
  }
  // 1.0 s 共 48000 帧：已读 4800，再读 43200 后下一帧为 EOF
  int remaining = 43200;
  while (remaining > 0) {
    const int got = dec.readFrames(ptrs.data(), std::min(remaining, n));
    REQUIRE(got > 0);
    remaining -= got;
  }
  CHECK_EQ(dec.readFrames(ptrs.data(), n), 0);
  // seek 回到中部
  dec.seek(500000);
  CHECK_EQ(dec.readFrames(ptrs.data(), n), n);
}

TEST_CASE("MockAudioOutput / 启动后按缓冲泵出渲染结果并送达 Sink") {
  MockAudioOutput::Options o;
  o.realtime = false;
  o.bufferFrames = 64;
  MockAudioOutput out(o);
  CHECK_EQ(out.devices().size(), size_t(1));
  CHECK_EQ(out.devices()[0].maxOutputChannels, 12);
  std::atomic<int> renderedFrames{0};
  std::atomic<int> sinkFrames{0};
  std::atomic<int> sinkChannels{0};
  std::atomic<float> sinkProbe{0.0f};
  out.setSink([&](const float* const* p, int ch, int frames) {
    sinkFrames.fetch_add(frames);
    sinkChannels.store(ch);
    sinkProbe.store(p[5][frames - 1]);
  });
  ic::OutputConfig cfg;
  cfg.channels = 12;
  cfg.sampleRate = 48000;
  REQUIRE(out.open(cfg));
  REQUIRE(out.start([&](float* const* p, int ch, int frames) {
    for (int c = 0; c < ch; ++c)
      for (int i = 0; i < frames; ++i) p[c][i] = 0.01f * static_cast<float>(c + 1);
    renderedFrames.fetch_add(frames);
  }));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (renderedFrames.load() < 128 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  out.stop();
  CHECK(renderedFrames.load() >= 128);
  CHECK(sinkFrames.load() >= 128);
  CHECK_EQ(sinkChannels.load(), 12);
  CHECK_NEAR(sinkProbe.load(), 0.06f, 1e-5);
  CHECK(out.framesRendered() >= 128);
}

TEST_CASE("FfmpegCliDecoder 布局映射 / ffmpeg 原生通道顺序 → 规范通道名") {
  const ic::LayoutTarget tgt = ic::makeBuiltinLayout("7.1.4");
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("5.1(side)", 6, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Ls,Rs");
  }
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("5.1", 6, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Lb,Rb");
  }
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("7.1", 8, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Lb,Rb,Ls,Rs");
  }
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("7.1.4", 12, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Lb,Rb,Ls,Rs,Ltf,Rtf,Ltr,Rtr");
  }
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("5.1.4", 10, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Lb,Rb,Ltf,Rtf,Ltr,Rtr");
  }
  {
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("stereo", 2, tgt);
    CHECK(namesCsv(t) == "L,R");
  }
  {
    // 未知布局名、通道数与 target 相同 → 采用 target
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("mystery", 12, tgt);
    CHECK_EQ(t.channelCount(), 12);
    CHECK(namesCsv(t) == namesCsv(tgt));
  }
  {
    // 未知布局名、通道数与 target 不同 → 按通道数猜内置布局
    const auto t = FfmpegCliDecoder::layoutFromFfmpegLayout("mystery", 6, tgt);
    CHECK(namesCsv(t) == "L,R,C,LFE,Ls,Rs");
  }
}