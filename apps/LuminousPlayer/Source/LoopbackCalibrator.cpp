#include "LoopbackCalibrator.h"

#include "CalibrationModel.h"
#include "JuceAudioOutput.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

namespace lp {

namespace {

constexpr double kChirpDurationSec = 0.15;
constexpr double kChirpF0 = 800.0;
constexpr double kChirpF1 = 3200.0;
constexpr float kChirpAmplitude = 0.28f;

double nowSec() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

// 临时输入采集器：只打开一个输入设备（0 输出通道），在回调里把第一路有效输入与时间块记入预分配缓冲。
class InputCapture final : private juce::AudioIODeviceCallback {
public:
  bool open(const std::string& deviceName, std::string* error) {
    const juce::String wanted = juce::String::fromUTF8(deviceName.c_str());
    const juce::String e = manager_.initialise(1, 0, nullptr, false, wanted);
    auto* d = manager_.getCurrentAudioDevice();
    if (e.isNotEmpty() || !d || d->getInputChannelNames().isEmpty()) {
      if (error) *error = e.isNotEmpty() ? e.toStdString() : "无法打开回环输入设备";
      return false;
    }
    if (d->getName() != wanted) {
      if (error) *error = "未找到回环输入设备：" + deviceName;
      return false;
    }
    return true;
  }

  void start() { manager_.addAudioCallback(this); }

  void stop() {
    manager_.removeAudioCallback(this);
    manager_.closeAudioDevice();
  }

  double sampleRate() const { return sampleRate_; }
  const std::vector<float>& samples() const { return samples_; }
  const std::vector<calib::TimingBlock>& blocks() const { return blocks_; }
  size_t writtenSamples() const { return writePos_.load(std::memory_order_acquire); }
  size_t recordedBlocks() const { return blockCount_.load(std::memory_order_acquire); }

private:
  void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
    if (!device) return;
    sampleRate_ = device->getCurrentSampleRate() > 0.0 ? device->getCurrentSampleRate() : 48000.0;
    const size_t cap = static_cast<size_t>(sampleRate_ * 3.5) + 4096;
    samples_.assign(cap, 0.0f);
    blocks_.assign(8192, calib::TimingBlock{});
    writePos_.store(0, std::memory_order_release);
    blockCount_.store(0, std::memory_order_release);
  }

  void audioDeviceStopped() override {}

  void audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                        float* const* outputChannelData, int numOutputChannels, int numSamples,
                                        const juce::AudioIODeviceCallbackContext&) override {
    for (int ch = 0; ch < numOutputChannels; ++ch)
      if (outputChannelData[ch]) std::fill(outputChannelData[ch], outputChannelData[ch] + numSamples, 0.0f);
    if (!inputChannelData || numInputChannels <= 0 || !inputChannelData[0] || numSamples <= 0) return;
    const double t = nowSec();
    size_t wp = writePos_.load(std::memory_order_relaxed);
    size_t bc = blockCount_.load(std::memory_order_relaxed);
    if (wp >= samples_.size() || bc >= blocks_.size()) return;
    const int n = std::min(numSamples, static_cast<int>(samples_.size() - wp));
    blocks_[bc] = calib::TimingBlock{wp, static_cast<uint32_t>(n), t};
    const float* src = inputChannelData[0];
    for (int i = 0; i < n; ++i) samples_[wp + static_cast<size_t>(i)] = src[i];
    blockCount_.store(bc + 1, std::memory_order_release);
    writePos_.store(wp + static_cast<size_t>(n), std::memory_order_release);
  }

  juce::AudioDeviceManager manager_;
  double sampleRate_ = 48000.0;
  std::vector<float> samples_;
  std::vector<calib::TimingBlock> blocks_;
  std::atomic<size_t> writePos_{0};
  std::atomic<size_t> blockCount_{0};
};

} // namespace

struct LoopbackCalibrator::Impl {
  explicit Impl(JuceAudioOutput& o) : output(o) {}

  JuceAudioOutput& output;
  mutable std::mutex m; // 保护 result
  LoopbackCalibrationResult result;
  std::thread worker;
  std::atomic<bool> cancel{false};

  void setResult(LoopbackCalibrationResult r) {
    std::lock_guard<std::mutex> g(m);
    result = std::move(r);
  }

  void fail(const std::string& inputName, const std::string& err) {
    LoopbackCalibrationResult r;
    r.state = LoopbackCalibrationResult::State::Failed;
    r.inputName = inputName;
    r.error = err;
    setResult(std::move(r));
  }

  void run(std::string inputName) {
    InputCapture cap;
    std::string err;
    if (!cap.open(inputName, &err)) {
      fail(inputName, "无法打开回环输入设备：" + err);
      return;
    }
    cap.start();
    auto cleanup = [&] {
      cap.stop();
      output.stopCalibrationChirp();
    };
    // 等待输入流产生首批数据（最多 1.2 s）
    for (int i = 0; i < 120 && cap.recordedBlocks() == 0; ++i) {
      if (cancel.load(std::memory_order_acquire)) { cleanup(); return; }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (cap.recordedBlocks() == 0) {
      cleanup();
      fail(inputName, "回环输入设备未产生音频数据（请检查输入设备是否被占用或静音）");
      return;
    }
    // 预热 200 ms，使输入缓冲稳定
    for (int i = 0; i < 20; ++i) {
      if (cancel.load(std::memory_order_acquire)) { cleanup(); return; }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const double capRate = cap.sampleRate();
    if (!output.startCalibrationChirp(kChirpDurationSec, kChirpF0, kChirpF1, kChirpAmplitude)) {
      cleanup();
      fail(inputName, "无法在当前输出设备播放校准扫频（请确认输出设备可用）");
      return;
    }
    // 等待扫频开始并播放完毕（最多 2 s）
    bool started = false;
    double chirpStartSec = 0.0;
    for (int i = 0; i < 400; ++i) {
      if (cancel.load(std::memory_order_acquire)) { cleanup(); return; }
      if (!started) {
        const double t0 = output.calibrationChirpOutputStartSec();
        if (t0 > 0.0) {
          chirpStartSec = t0;
          started = true;
        }
      }
      if (started && !output.calibrationChirpActive()) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!started || chirpStartSec <= 0.0) {
      cleanup();
      fail(inputName, "输出扫频未启动（输出设备回调未运行）");
      return;
    }
    // 扫频结束后继续采集至少 0.9 s，覆盖设备/声学延迟（上限 2 s）
    const double deadline = chirpStartSec + 1.05;
    while (nowSec() < deadline) {
      if (cancel.load(std::memory_order_acquire)) { cleanup(); return; }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    cleanup();

    const size_t nSamples = std::min(cap.writtenSamples(), cap.samples().size());
    const size_t nBlocks = std::min(cap.recordedBlocks(), cap.blocks().size());
    if (nSamples < static_cast<size_t>(capRate * 0.3) || nBlocks == 0) {
      fail(inputName, "回环采集数据不足");
      return;
    }
    std::vector<float> captured(cap.samples().begin(), cap.samples().begin() + static_cast<std::ptrdiff_t>(nSamples));
    std::vector<calib::TimingBlock> blocks(cap.blocks().begin(), cap.blocks().begin() + static_cast<std::ptrdiff_t>(nBlocks));

    calib::ChirpSpec spec;
    spec.durationSec = kChirpDurationSec;
    spec.f0 = kChirpF0;
    spec.f1 = kChirpF1;
    spec.fadeSec = 0.015;
    const auto det = calib::detectChirpOnset(captured, capRate, spec, 4, 0.18f);
    if (!det.found) {
      LoopbackCalibrationResult r;
      r.state = LoopbackCalibrationResult::State::Failed;
      r.inputName = inputName;
      r.correlation = det.score;
      r.inputSampleRate = capRate;
      r.error = "未检测到回环扫频信号（请确认输出已路由到该输入，且输入电平不过低）";
      setResult(std::move(r));
      return;
    }
    const double delayMs = calib::computeLoopbackDelayMs(chirpStartSec, det.onsetSample, capRate, blocks);
    if (delayMs < 0.0) {
      LoopbackCalibrationResult r;
      r.state = LoopbackCalibrationResult::State::Failed;
      r.inputName = inputName;
      r.correlation = det.score;
      r.inputSampleRate = capRate;
      r.error = "回环延迟超出可测范围或时间戳无效";
      setResult(std::move(r));
      return;
    }
    LoopbackCalibrationResult r;
    r.state = LoopbackCalibrationResult::State::Done;
    r.delayMs = delayMs;
    r.correlation = det.score;
    r.inputSampleRate = capRate;
    r.inputName = inputName;
    setResult(std::move(r));
  }
};

LoopbackCalibrator::LoopbackCalibrator(JuceAudioOutput& output) : impl_(std::make_unique<Impl>(output)) {}

LoopbackCalibrator::~LoopbackCalibrator() { cancel(); }

std::vector<InputDeviceInfo> LoopbackCalibrator::listInputDevices() {
  std::vector<InputDeviceInfo> out;
  juce::AudioDeviceManager mgr;
  const auto& types = mgr.getAvailableDeviceTypes();
  bool hasDefault = false;
  for (auto* t : types) {
    if (!t) continue;
    t->scanForDevices();
    const auto names = t->getDeviceNames(true);
    const int def = t->getDefaultDeviceIndex(true);
    for (int i = 0; i < names.size(); ++i) {
      const auto nm = names[i].trim();
      if (nm.isEmpty() || nm.equalsIgnoreCase("<none>")) continue;
      const std::string utf8 = nm.toStdString();
      bool dup = false;
      for (const auto& e : out) if (e.name == utf8) { dup = true; break; }
      if (dup) continue;
      InputDeviceInfo info;
      info.name = utf8;
      info.isDefault = (i == def && !hasDefault);
      if (info.isDefault) hasDefault = true;
      out.push_back(std::move(info));
    }
  }
  if (!out.empty() && !hasDefault) out.front().isDefault = true;
  return out;
}

bool LoopbackCalibrator::start(const std::string& inputDeviceName, std::string* error) {
  auto& im = *impl_;
  // 等旧线程退出
  if (im.worker.joinable()) {
    im.cancel.store(true, std::memory_order_release);
    im.worker.join();
  }
  im.cancel.store(false, std::memory_order_release);
  if (inputDeviceName.empty()) {
    const std::string msg = "未选择回环输入设备";
    if (error) *error = msg;
    im.fail(inputDeviceName, msg);
    return false;
  }
  {
    LoopbackCalibrationResult r;
    r.state = LoopbackCalibrationResult::State::Running;
    r.inputName = inputDeviceName;
    std::lock_guard<std::mutex> g(im.m);
    im.result = std::move(r);
  }
  try {
    im.worker = std::thread([&im, inputDeviceName] { im.run(inputDeviceName); });
  } catch (const std::exception& e) {
    const std::string msg = std::string("无法启动回环校准线程：") + e.what();
    if (error) *error = msg;
    im.fail(inputDeviceName, msg);
    return false;
  }
  return true;
}

void LoopbackCalibrator::cancel() {
  auto& im = *impl_;
  im.cancel.store(true, std::memory_order_release);
  if (im.worker.joinable()) im.worker.join();
  std::lock_guard<std::mutex> g(im.m);
  if (im.result.state == LoopbackCalibrationResult::State::Running) {
    im.result = LoopbackCalibrationResult{};
  }
}

void LoopbackCalibrator::reset() {
  cancel();
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->result = LoopbackCalibrationResult{};
}

LoopbackCalibrationResult LoopbackCalibrator::result() const {
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->result;
}

bool LoopbackCalibrator::running() const { return result().state == LoopbackCalibrationResult::State::Running; }

} // namespace lp