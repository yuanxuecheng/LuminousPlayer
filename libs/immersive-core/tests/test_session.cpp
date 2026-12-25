// Session 状态机 + 假后端（Mock）全链路自测：打开 → 播放 → 电平回调 → 暂停 → Seek → 切换引擎 → 播完
#include "ic/session.h"

#include "ic/backend.h"
#include "ic/probe.h"

#include "mini_test.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using namespace ic;

namespace {

constexpr int kFs = 48000;
constexpr double kPi = 3.14159265358979323846;

class FakeOutput : public IAudioOutput {
public:
  explicit FakeOutput(int channels = 12) : channels_(channels) {}
  std::vector<AudioDeviceInfo> devices() override {
    AudioDeviceInfo d;
    d.uid = channels_ == 2 ? "fake-2" : "fake-12";
    d.name = channels_ == 2 ? "Fake Stereo 2ch" : "Fake USB 12ch";
    d.maxOutputChannels = channels_;
    d.nominalSampleRate = 48000.0;
    d.isDefault = true;
    return {d};
  }
  bool open(const OutputConfig& cfg) override {
    cfg_ = cfg;
    if (cfg_.channels <= 0) cfg_.channels = channels_;
    buf_.assign(static_cast<size_t>(cfg_.channels), std::vector<float>(1024, 0.0f));
    ptrs_.assign(static_cast<size_t>(cfg_.channels), nullptr);
    opened_ = true;
    return true;
  }
  bool start(RenderCallback cb) override {
    if (failStart_) return false;
    cb_ = std::move(cb);
    started_ = true;
    return true;
  }
  void setFailStart(bool fail, std::string why = {}) {
    failStart_ = fail;
    lastError_ = std::move(why);
  }
  std::string lastError() const override { return lastError_; }
  void stop() override {
    started_ = false;
    cb_ = nullptr;
  }
  void close() override { opened_ = false; }
  int latencyFrames() const override { return cfg_.bufferFrames; }
  OutputConfig config() const override { return cfg_; }

  // 手动泵：拉取 frames 帧，返回各通道峰值（线性）
  std::vector<float> tick(int frames) {
    std::vector<float> peak(static_cast<size_t>(cfg_.channels), 0.0f);
    if (!cb_ || frames > 1024) return peak;
    for (int c = 0; c < cfg_.channels; ++c) {
      std::fill(buf_[static_cast<size_t>(c)].begin(), buf_[static_cast<size_t>(c)].begin() + frames, 0.0f);
      ptrs_[static_cast<size_t>(c)] = buf_[static_cast<size_t>(c)].data();
    }
    cb_(ptrs_.data(), cfg_.channels, frames);
    for (int c = 0; c < cfg_.channels; ++c)
      for (int i = 0; i < frames; ++i) {
        const float a = std::fabs(buf_[static_cast<size_t>(c)][static_cast<size_t>(i)]);
        if (a > peak[static_cast<size_t>(c)]) peak[static_cast<size_t>(c)] = a;
      }
    return peak;
  }
  bool started() const { return started_; }

private:
  int channels_ = 12;
  OutputConfig cfg_{};
  bool opened_ = false;
  bool started_ = false;
  bool failStart_ = false;
  std::string lastError_;
  RenderCallback cb_;
  std::vector<std::vector<float>> buf_;
  std::vector<float*> ptrs_;
};

// 常量电平假解码器：各渲染通道输出固定 DC，便于精确核对 Downmix 线性叠加
class ConstDecoder : public IDecoder {
public:
  ConstDecoder(LayoutTarget layout, int fs, double durationSec, std::vector<float> values)
      : layout_(std::move(layout)), fs_(fs), totalFrames_(static_cast<int64_t>(durationSec * fs)),
        values_(std::move(values)) {}
  bool open(const MediaInfo&, const TrackInfo&, const LayoutTarget& target) override {
    if (!target.empty()) layout_ = target;
    return true;
  }
  int readFrames(float* const* planar, int maxFrames) override {
    if (pos_ >= totalFrames_) return 0;
    const int n = static_cast<int>(std::min<int64_t>(maxFrames, totalFrames_ - pos_));
    for (int c = 0; c < layout_.channelCount(); ++c) {
      if (!planar[c]) continue;
      const float v = c < static_cast<int>(values_.size()) ? values_[static_cast<size_t>(c)] : 0.0f;
      std::fill(planar[c], planar[c] + n, v);
    }
    pos_ += n;
    return n;
  }
  const LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t ptsUs) override {
    pos_ = std::clamp<int64_t>(ptsUs * fs_ / 1000000, 0, totalFrames_);
  }
  double durationSec() const override { return static_cast<double>(totalFrames_) / fs_; }
  int sampleRate() const override { return fs_; }

private:
  LayoutTarget layout_;
  int fs_ = 48000;
  int64_t totalFrames_ = 0;
  int64_t pos_ = 0;
  std::vector<float> values_;
};

// 12 通道假解码器：L / R 两条 997 Hz 正弦（峰值 0.25），其余静音
class FakeDecoder : public IDecoder {
public:
  FakeDecoder(LayoutTarget layout, int fs, double durationSec)
      : layout_(std::move(layout)), fs_(fs), totalFrames_(static_cast<int64_t>(durationSec * fs)) {}

  bool open(const MediaInfo&, const TrackInfo&, const LayoutTarget& target) override {
    if (!target.empty()) layout_ = target;
    return true;
  }
  int readFrames(float* const* planar, int maxFrames) override {
    if (pos_ >= totalFrames_) return 0;
    const int n = static_cast<int>(std::min<int64_t>(maxFrames, totalFrames_ - pos_));
    for (int c = 0; c < layout_.channelCount(); ++c) {
      if (!planar[c]) continue;
      if (c == 0 || c == 1) {
        for (int i = 0; i < n; ++i)
          planar[c][i] = static_cast<float>(0.25 * std::sin(2.0 * kPi * 997.0 * static_cast<double>(pos_ + i) / fs_));
      } else {
        std::memset(planar[c], 0, static_cast<size_t>(n) * sizeof(float));
      }
    }
    pos_ += n;
    return n;
  }
  const LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t ptsUs) override {
    pos_ = std::clamp<int64_t>(ptsUs * fs_ / 1000000, 0, totalFrames_);
  }
  double durationSec() const override { return static_cast<double>(totalFrames_) / fs_; }
  int sampleRate() const override { return fs_; }

private:
  LayoutTarget layout_;
  int fs_ = 48000;
  int64_t totalFrames_ = 0;
  int64_t pos_ = 0;
};

struct Harness {
  std::mutex m;
  std::vector<Event> events;
  std::vector<MeterFrame> frames;

  void attach(Session& s) {
    s.setEventCallback([this](const Event& e) {
      std::lock_guard<std::mutex> g(m);
      events.push_back(e);
    });
    s.setMeterCallback([this](const MeterFrame& f) {
      std::lock_guard<std::mutex> g(m);
      if (frames.size() < 10000) frames.push_back(f);
    });
  }
  bool hasEvent(EventType t, const std::string& code = "") {
    std::lock_guard<std::mutex> g(m);
    for (const auto& e : events)
      if (e.type == t && (code.empty() || e.code == code)) return true;
    return false;
  }
  bool hasEventMsgContaining(EventType t, const std::string& sub, std::string* codeOut = nullptr) {
    std::lock_guard<std::mutex> g(m);
    for (const auto& e : events) {
      if (e.type == t && e.msg.find(sub) != std::string::npos) {
        if (codeOut) *codeOut = e.code;
        return true;
      }
    }
    return false;
  }
  size_t count(EventType t) {
    std::lock_guard<std::mutex> g(m);
    size_t n = 0;
    for (const auto& e : events)
      if (e.type == t) ++n;
    return n;
  }
  size_t frameCount() {
    std::lock_guard<std::mutex> g(m);
    return frames.size();
  }
  MeterFrame lastFrame() {
    std::lock_guard<std::mutex> g(m);
    return frames.empty() ? MeterFrame{} : frames.back();
  }
};

} // namespace

TEST_CASE("session / 打开 → 就绪：事件、布局、通道映射、默认引擎") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  opts.path = "D:/media/demo.mp4";
  opts.target = makeBuiltinLayout("7.1.4");
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  CHECK(std::string(toString(s->state())) == "IDLE");

  REQUIRE(s->open());
  CHECK(s->state() == SessionState::Ready);
  CHECK(s->mediaInfo().container == Container::Mp4);
  CHECK(s->mediaInfo().firstAudio() != nullptr);
  CHECK(s->activeEngine() == EngineId::A); // 无 JOC、设备 12 通道、时长未知 → R9 默认 A
  CHECK_EQ(s->targetLayout().channelCount(), 12);
  CHECK_EQ(s->channelMap().renderLayout.channelCount(), 12);
  CHECK(s->channelMap().isIdentityPermutation());
  CHECK(h.hasEvent(EventType::ProbeReady));
  CHECK(h.hasEvent(EventType::Opened));
  CHECK(h.hasEvent(EventType::WarningRaised, "WARN_PROBE_FALLBACK"));
  CHECK_EQ(s->durationUs(), int64_t(0));
}

TEST_CASE("session / 空路径与无音轨 → Error + 错误码") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  CHECK(!s->open());
  CHECK(s->state() == SessionState::Error);
  CHECK(h.hasEvent(EventType::ErrorRaised, "E_PROBE_FAIL"));
}

TEST_CASE("session / 音频输出启动失败：事件附带输出后端的 lastError() 具体原因") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  opts.path = "demo.mp4";
  opts.target = makeBuiltinLayout("7.1.4");
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  s->setDecoder(std::make_unique<FakeDecoder>(makeBuiltinLayout("7.1.4"), kFs, 2.0));
  REQUIRE(s->open());
  out.setFailStart(true, "未找到可用的音频输出设备（测试）");
  CHECK(!s->play());
  std::string code;
  CHECK(h.hasEventMsgContaining(EventType::ErrorRaised, "audio output start failed: 未找到可用的音频输出设备（测试）",
                                &code));
  CHECK(code == "E_PROBE_FAIL");
}

TEST_CASE("session / 播放：解码线程 → 环形缓冲 → 假输出泵 → 指标回调") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  opts.path = "demo.mp4";
  opts.target = makeBuiltinLayout("7.1.4");
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  s->setDecoder(std::make_unique<FakeDecoder>(makeBuiltinLayout("7.1.4"), kFs, 2.0));
  REQUIRE(s->open());
  REQUIRE(s->play());
  CHECK(s->state() == SessionState::Playing);
  CHECK(out.started());

  // M6 音频主时钟：刚起播时解码线程已预卷 200 ms，但输出尚未消费任何帧，
  // 播放位置必须为 0（不允许显示预卷/解码领先量）。
  CHECK_EQ(s->positionUs(), int64_t(0));

  float peakL = 0.0f, peakR = 0.0f, peakOther = 0.0f;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
  int ticks = 0;
  while (std::chrono::steady_clock::now() < deadline) {
    const auto pk = out.tick(480);
    if (pk.size() >= 12) {
      peakL = std::max(peakL, pk[0]);
      peakR = std::max(peakR, pk[1]);
      for (size_t c = 2; c < 12; ++c) peakOther = std::max(peakOther, pk[c]);
    }
    ++ticks;
    if (ticks > 120 && h.frameCount() >= 45) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(peakL > 0.2f);       // L 通道有信号（0.25 峰值正弦）
  CHECK(peakR > 0.2f);       // R 通道有信号
  CHECK(peakOther < 1e-6f);  // 其它通道静音（通道零错位）
  CHECK(h.frameCount() >= 40); // 10 ms 一帧 → 至少 400 ms 数据

  const MeterFrame lf = h.lastFrame();
  CHECK_EQ(lf.channels, uint16_t(12));
  CHECK_EQ(lf.rmsDb.size(), size_t(12));
  CHECK_EQ(lf.corr.size(), size_t(66));
  CHECK(lf.rmsDb[0] > -20.0f);
  CHECK(lf.rmsDb[2] <= -199.0f);
  CHECK(lf.lufsM > -20.0f && lf.lufsM < 0.0f);
  CHECK(lf.hostTime > 0);
  CHECK(lf.hoa[0] > 0.01f);              // HOA W：L/R 有信号
  CHECK(lf.hoa[3] > 0.01f);              // HOA X（前）：L/R 都在前方
  CHECK(std::fabs(lf.hoa[1]) < 0.01f);   // HOA Y（左）：L/R 对称抵消
  CHECK_EQ(s->stats().framesUnderrun + 0 >= 0, true);

  // 暂停
  REQUIRE(s->pause());
  CHECK(s->state() == SessionState::Paused);
  CHECK(!out.started());
  CHECK(h.hasEvent(EventType::Paused));
  const int64_t posAtPause = s->positionUs();
  CHECK(posAtPause > 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK_EQ(s->positionUs(), posAtPause); // 暂停后位置不再前进

  // Seek
  REQUIRE(s->seek(1000000)); // 1.0 s
  CHECK(h.hasEvent(EventType::Seeked));
  CHECK_EQ(s->state(), SessionState::Paused);
  CHECK(std::llabs(s->positionUs() - 1000000) < 1000);

  // 切换引擎（位置保持）
  const int64_t posBefore = s->positionUs();
  REQUIRE(s->switchEngine(EnginePreference::System));
  CHECK(s->activeEngine() == EngineId::B);
  CHECK(h.hasEvent(EventType::EngineSwitched));
  CHECK_EQ(s->positionUs(), posBefore);
  REQUIRE(s->switchEngine(EnginePreference::Auto)); // 回到自动 → 本文件走 R9 → A
  CHECK(s->activeEngine() == EngineId::A);

  // 从 1.0 s 继续播放到 2.0 s 结尾 → Ended
  REQUIRE(s->play());
  CHECK(s->state() == SessionState::Playing);
  const auto deadline2 = std::chrono::steady_clock::now() + std::chrono::seconds(4);
  while (std::chrono::steady_clock::now() < deadline2 && !h.hasEvent(EventType::Ended)) {
    out.tick(480);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(h.hasEvent(EventType::Ended));
  CHECK(s->state() == SessionState::Ended);
  CHECK(s->positionUs() >= 1900000);
  CHECK(s->stats().framesRendered >= 90000);
}

TEST_CASE("session / M19 Ended 重播：重启解码线程，计时推进且不再空转欠载") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  opts.path = "demo.mp4";
  opts.target = makeBuiltinLayout("7.1.4");
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  s->setDecoder(std::make_unique<FakeDecoder>(makeBuiltinLayout("7.1.4"), kFs, 0.3));
  REQUIRE(s->open());
  REQUIRE(s->play());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < deadline && !h.hasEvent(EventType::Ended)) {
    out.tick(480);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(h.hasEvent(EventType::Ended));
  REQUIRE(s->state() == SessionState::Ended);
  const uint64_t underBefore = s->stats().framesUnderrun;

  // 从头重播：旧实现在此不会重启已退出的解码线程 → position 恒 0、欠载按 tick 持续上涨。
  REQUIRE(s->play());
  CHECK(s->state() == SessionState::Playing);
  CHECK(out.started());
  for (int i = 0; i < 20; ++i) {
    out.tick(480);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const int64_t pos = s->positionUs();
  const uint64_t underAfter = s->stats().framesUnderrun;
  CHECK(pos > 100000);                 // > 100 ms（旧 bug 为 0）
  CHECK(s->stats().framesRendered > 0); // 解码线程确实重新产出
  CHECK(underAfter - underBefore < 4800); // 重播后不再持续空转欠载
  CHECK(s->state() == SessionState::Playing);

  // 重播中暂停/继续仍正常
  REQUIRE(s->pause());
  CHECK(s->state() == SessionState::Paused);
  REQUIRE(s->play());
  CHECK(s->state() == SessionState::Playing);
}

TEST_CASE("session / Downmix To ST：按增益混入设备 L/R，关闭恢复直通") {
  FakeOutput out(2);
  OpenOptions opts;
  opts.path = "demo.mp4";
  opts.target = makeBuiltinLayout("7.1.4");
  auto s = Session::create(opts, &out, nullptr);
  std::vector<float> vals(12, 0.0f);
  vals[0] = 0.10f; // L
  vals[1] = 0.20f; // R
  vals[2] = 0.40f; // C
  vals[4] = 0.30f; // Ls（测试不混入）
  s->setDecoder(std::make_unique<ConstDecoder>(makeBuiltinLayout("7.1.4"), kFs, 2.0, vals));
  REQUIRE(s->open());

  std::vector<float> gl(12, 0.0f), gr(12, 0.0f);
  gl[0] = 1.0f;
  gr[1] = 1.0f;
  gl[2] = gr[2] = 0.5f;
  s->setStereoDownmix(true, gl, gr);
  REQUIRE(s->play());
  float pL = 0.0f, pR = 0.0f;
  for (int i = 0; i < 40; ++i) {
    const auto pk = out.tick(480);
    if (pk.size() >= 2) {
      pL = std::max(pL, pk[0]);
      pR = std::max(pR, pk[1]);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(std::fabs(pL - 0.30f) < 0.01f); // L(0.10) + C(0.40×0.5)
  CHECK(std::fabs(pR - 0.40f) < 0.01f); // R(0.20) + C(0.40×0.5)

  // 播放中关闭 Downmix → 恢复 2.0 设备直通映射（仅 L/R，不混 C/Ls）
  s->setStereoDownmix(false, gl, gr);
  for (int i = 0; i < 30; ++i) {
    const auto pk = out.tick(480);
    if (pk.size() >= 2) {
      pL = std::max(pL, pk[0]);
      pR = std::max(pR, pk[1]);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  // 用新一轮峰值核对直通值
  float qL = 0.0f, qR = 0.0f;
  for (int i = 0; i < 10; ++i) {
    const auto pk = out.tick(480);
    if (pk.size() >= 2) {
      qL = std::max(qL, pk[0]);
      qR = std::max(qR, pk[1]);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(std::fabs(qL - 0.10f) < 0.01f);
  CHECK(std::fabs(qR - 0.20f) < 0.01f);
  s->pause();
}

TEST_CASE("session / 切换引擎：强制 B 在 MKV 上给出告警") {
  FakeOutput out;
  Harness h;
  OpenOptions opts;
  opts.path = "movie.mkv";
  opts.target = makeBuiltinLayout("5.1");
  auto s = Session::create(opts, &out, nullptr);
  h.attach(*s);
  REQUIRE(s->open());
  CHECK(s->mediaInfo().container == Container::Mkv);
  // MKV + 默认 12 通道设备 → R9 A
  CHECK(s->activeEngine() == EngineId::A);
  REQUIRE(s->switchEngine(EnginePreference::System));
  CHECK(s->activeEngine() == EngineId::B);
  CHECK(h.hasEvent(EventType::WarningRaised, "E_ENGINE_B_MKV"));
}