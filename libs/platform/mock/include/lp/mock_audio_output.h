#pragma once
#include "ic/backend.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace lp {

// Mock 音频输出（PRD §5.3：Windows/Linux 调试后端）。
// - 模拟一台多通道设备，按 bufferFrames 周期性回调 RenderCallback（与 CoreAudio 语义一致）
// - realtime=true：按采样率节拍（墙钟）驱动；realtime=false：尽可能快（离线压测用，注意可能欠载）
// - 可挂 Sink 把回调渲染结果落盘（lp-cli decode --out）
class MockAudioOutput final : public ic::IAudioOutput {
public:
  struct Options {
    std::vector<ic::AudioDeviceInfo> devices; // 为空 → 默认 12 通道 48 kHz
    bool realtime = true;
    int bufferFrames = 512;
  };
  using Sink = std::function<void(const float* const* planar, int channels, int frames)>;

  MockAudioOutput();
  explicit MockAudioOutput(Options opts);
  ~MockAudioOutput() override;

  std::vector<ic::AudioDeviceInfo> devices() override { return devices_; }
  bool open(const ic::OutputConfig& cfg) override;
  bool start(ic::RenderCallback cb) override;
  void stop() override;
  void close() override;
  int latencyFrames() const override { return cfg_.bufferFrames; }
  ic::OutputConfig config() const override { return cfg_; }

  void setSink(Sink sink);
  int64_t framesRendered() const noexcept { return framesRendered_.load(std::memory_order_relaxed); }
  // 单步泵：不启动线程时手动驱动一次（单测用）
  void pumpOnce(int frames);

private:
  void threadLoop();
  std::vector<ic::AudioDeviceInfo> devices_;
  ic::OutputConfig cfg_{};
  bool realtime_ = true;
  ic::RenderCallback cb_;
  Sink sink_;
  std::mutex sinkMutex_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> opened_{false};
  std::atomic<int64_t> framesRendered_{0};
  std::vector<std::vector<float>> buffers_;
  std::vector<float*> ptrs_;
};

// 不可用的捕获后端（Windows/Linux 无 Process Tap）
class NullCapture final : public ic::ICapture {
public:
  bool isAvailable() const override { return false; }
  bool requestPermission() override { return false; }
  bool start(int, int) override { return false; }
  void stop() override {}
  int capturedChannels() const override { return 0; }
  int capturedSampleRate() const override { return 0; }
};

} // namespace lp