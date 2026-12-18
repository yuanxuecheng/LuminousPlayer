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
  bool open(const ic::OutputConfig& cfg) override;
  bool start(ic::RenderCallback cb) override;
  void stop() override;
  void close() override;
  int latencyFrames() const override;
  ic::OutputConfig config() const override { return cfg_; }

  std::string deviceName() const { return info_.name; }
  std::string lastError() const { return err_; }

private:
  void refreshInfo();
  void audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                        float* const* outputChannelData, int numOutputChannels, int numSamples,
                                        const juce::AudioIODeviceCallbackContext& context) override;
  void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
  void audioDeviceStopped() override;

  juce::AudioDeviceManager manager_;
  ic::AudioDeviceInfo info_{};
  ic::OutputConfig cfg_{};
  ic::RenderCallback cb_;
  bool opened_ = false;
  bool running_ = false;
  double currentRate_ = 0.0;
  int currentChannels_ = 0;
  std::string err_;
};

} // namespace lp