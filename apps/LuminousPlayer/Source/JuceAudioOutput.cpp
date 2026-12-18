#include "JuceAudioOutput.h"

#include <cmath>

namespace lp {

JuceAudioOutput::JuceAudioOutput() {
  // 默认设备、请求 2 通道输出（设备声道不足时取设备上限；多声道设备默认激活通道由系统/JUCE 决定）
  const juce::String e = manager_.initialise(0, 2, nullptr, true);
  if (e.isNotEmpty()) err_ = e.toStdString();
  refreshInfo();
}

JuceAudioOutput::~JuceAudioOutput() { close(); }

void JuceAudioOutput::refreshInfo() {
  info_ = {};
  auto* d = manager_.getCurrentAudioDevice();
  if (!d) return;
  const auto active = d->getActiveOutputChannels();
  const int activeN = active.countNumberOfSetBits();
  const int nameN = d->getOutputChannelNames().size();
  info_.uid = (d->getTypeName() + "/" + d->getName()).toStdString();
  info_.name = d->getName().toStdString();
  info_.maxOutputChannels = activeN > 0 ? activeN : nameN;
  info_.maxInputChannels = 0;
  info_.nominalSampleRate = d->getCurrentSampleRate();
  info_.isDefault = true;
}

std::vector<ic::AudioDeviceInfo> JuceAudioOutput::devices() {
  refreshInfo();
  if (info_.maxOutputChannels <= 0) return {};
  return {info_};
}

bool JuceAudioOutput::open(const ic::OutputConfig& cfg) {
  if (running_) return false;
  refreshInfo();
  auto* d = manager_.getCurrentAudioDevice();
  if (!d || info_.maxOutputChannels <= 0) {
    err_ = "no audio output device";
    return false;
  }
  // 尽量匹配会话采样率（避免设备 44.1k 播 48k 素材产生变调）
  if (cfg.sampleRate > 0 && std::abs(d->getCurrentSampleRate() - static_cast<double>(cfg.sampleRate)) > 0.5) {
    const auto rates = d->getAvailableSampleRates();
    if (rates.contains(static_cast<double>(cfg.sampleRate))) {
      auto setup = manager_.getAudioDeviceSetup();
      setup.sampleRate = static_cast<double>(cfg.sampleRate);
      const auto e = manager_.setAudioDeviceSetup(setup, true);
      if (e.isNotEmpty()) err_ = e.toStdString();
      refreshInfo();
    }
  }
  cfg_ = cfg;
  if (cfg_.channels <= 0 || cfg_.channels > info_.maxOutputChannels) cfg_.channels = info_.maxOutputChannels;
  currentRate_ = d->getCurrentSampleRate();
  currentChannels_ = info_.maxOutputChannels;
  opened_ = true;
  return true;
}

bool JuceAudioOutput::start(ic::RenderCallback cb) {
  if (!opened_ || running_) return false;
  cb_ = std::move(cb);
  manager_.addAudioCallback(this);
  running_ = true;
  return true;
}

void JuceAudioOutput::stop() {
  if (!running_) return;
  manager_.removeAudioCallback(this);
  running_ = false;
  cb_ = nullptr;
}

void JuceAudioOutput::close() {
  stop();
  opened_ = false;
}

int JuceAudioOutput::latencyFrames() const {
  if (auto* d = manager_.getCurrentAudioDevice()) return d->getOutputLatencyInSamples();
  return 0;
}

void JuceAudioOutput::audioDeviceAboutToStart(juce::AudioIODevice* device) {
  if (!device) return;
  currentRate_ = device->getCurrentSampleRate();
  currentChannels_ = device->getActiveOutputChannels().countNumberOfSetBits();
  if (currentChannels_ <= 0) currentChannels_ = device->getOutputChannelNames().size();
}

void JuceAudioOutput::audioDeviceStopped() {}

void JuceAudioOutput::audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputChannelData,
                                                       int numOutputChannels, int numSamples,
                                                       const juce::AudioIODeviceCallbackContext&) {
  // RT 线程：直接把设备缓冲指针交给 Session 的渲染回调（按通道写入或清零）
  if (cb_) cb_(outputChannelData, numOutputChannels, numSamples);
}

} // namespace lp