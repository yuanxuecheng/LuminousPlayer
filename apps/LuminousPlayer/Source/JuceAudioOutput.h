#pragma once
#include "ic/backend.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <string>
#include <vector>

namespace lp {

// M10 桌面输出后端（Windows WASAPI / macOS CoreAudio）：基于 JUCE AudioDeviceManager 的 ic::IAudioOutput。
// - 构造时打开系统默认输出设备（requested 2 通道；多声道设备按系统默认激活通道数）
// - open(cfg)：尽量把设备采样率切到 cfg.sampleRate（失败则保持设备当前采样率）
// - start(cb)：把设备回调直接桥接到 ic::RenderCallback（RT 线程内无锁、无分配）
class JuceAudioOutput final : public ic::IAudioOutput, private juce::AudioIODeviceCallback {
public:
  JuceAudioOutput();
  ~JuceAudioOutput() override;

  std::vector<ic::AudioDeviceInfo> devices() override;
  // 枚举当前设备类型（Windows WASAPI 共享 / macOS CoreAudio）的全部输出设备；rescan=true 重新扫描
  std::vector<ic::AudioDeviceInfo> outputDevices(bool rescan = false);
  bool hasOutputDevice() const;
  ic::AudioDeviceInfo currentDeviceInfo() const;
  // 切换当前输出设备（会关闭并重开 AudioDeviceManager 设备，调用方需先停止会话）
  bool selectOutputDevice(const std::string& uid, std::string* error = nullptr);
  bool open(const ic::OutputConfig& cfg) override;
  bool start(ic::RenderCallback cb) override;
  void stop() override;
  void close() override;
  int latencyFrames() const override;
  ic::OutputConfig config() const override { return cfg_; }
  // A02 主音量：RT 安全原子增益（0..1，输出端衰减，不影响 Session/ISA 的源内容指标与试音电平）
  void setMasterGain(float gain);
  float masterGain() const;

  std::string deviceName() const { return info_.name; }
  std::string lastError() const override { return err_; }

  // A05 逐只试音：在指定物理输出通道上播放短正弦测试音（独立于 Session 播放回调）
  bool startTestTone(int deviceChannel, double freqHz = 880.0, double durationSec = 1.1);
  void stopTestTone();
  bool testToneActive() const { return toneActive_.load(std::memory_order_acquire); }

  // M16 A05 声学回环校准：向所有物理输出通道播放短线性扫频（独立于 Session 播放回调与主音量，静音也可测量）
  bool startCalibrationChirp(double durationSec = 0.15, double f0 = 800.0, double f1 = 3200.0,
                             float amplitude = 0.28f);
  void stopCalibrationChirp();
  bool calibrationChirpActive() const { return chirpActive_.load(std::memory_order_acquire); }
  // 首样本预计发声道时刻（单调秒 = 首次输出回调时刻 + 驱动报告的输出延迟）；未开始返回 0
  double calibrationChirpOutputStartSec() const { return chirpOutputStartSec_.load(std::memory_order_acquire); }

private:
  void refreshInfo();
  // 确保当前 AudioDeviceManager 真正持有一个已打开的物理输出设备：
  // 先尝试重开当前设备（默认通道/默认采样率），再重新初始化系统默认设备，最后逐个尝试设备列表。
  bool ensureOpenOutputDevice();
  void scanOutputDevices();
  void updateCachedCurrent();
  void audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                        float* const* outputChannelData, int numOutputChannels, int numSamples,
                                        const juce::AudioIODeviceCallbackContext& context) override;
  void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
  void audioDeviceStopped() override;

  juce::AudioDeviceManager manager_;
  std::vector<ic::AudioDeviceInfo> cachedDevices_;
  bool devicesScanned_ = false;
  ic::AudioDeviceInfo info_{};
  ic::OutputConfig cfg_{};
  ic::RenderCallback cb_;
  bool opened_ = false;
  bool running_ = false;
  bool toneAttached_ = false;
  double currentRate_ = 0.0;
  int currentChannels_ = 0;
  std::string err_;
  std::atomic<bool> toneActive_{false};
  std::atomic<int> toneChannel_{0};
  std::atomic<int> toneRemaining_{0};
  std::atomic<int> toneTotal_{0};
  std::atomic<double> tonePhase_{0.0};
  std::atomic<double> toneFreq_{880.0};
  std::atomic<double> toneRate_{48000.0};
  std::atomic<float> toneGain_{0.08f};
  std::atomic<float> masterGain_{1.0f};
  float appliedGain_ = 1.0f; // 仅音频线程读写，用于块内平滑防爆音
  // M16 回环校准扫频：chirpSamples_ 仅在 chirpActive_==false 时由 UI 线程写入；RT 回调只读
  std::vector<float> chirpSamples_;
  std::atomic<bool> chirpActive_{false};
  std::atomic<int> chirpIndex_{0};
  std::atomic<bool> chirpStartRecorded_{false};
  std::atomic<double> chirpOutputStartSec_{0.0};
  std::atomic<double> outputLatencySec_{0.0};
};

} // namespace lp