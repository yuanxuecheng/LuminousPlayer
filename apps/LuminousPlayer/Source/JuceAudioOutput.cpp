#include "JuceAudioOutput.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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
  if (!toneAttached_) {
    manager_.addAudioCallback(this);
    toneAttached_ = true;
  }
  running_ = true;
  return true;
}

void JuceAudioOutput::stop() {
  if (!running_) return;
  running_ = false;
  cb_ = nullptr;
  if (!toneActive_.load(std::memory_order_acquire) && toneAttached_) {
    manager_.removeAudioCallback(this);
    toneAttached_ = false;
  }
}

void JuceAudioOutput::close() {
  stopTestTone();
  stop();
  opened_ = false;
}

bool JuceAudioOutput::startTestTone(int deviceChannel, double freqHz, double durationSec) {
  if (!opened_) {
    ic::OutputConfig c = cfg_;
    if (c.sampleRate <= 0) c.sampleRate = 48000;
    if (c.channels <= 0) c.channels = 2;
    if (!open(c)) return false;
  }
  if (deviceChannel < 0 || deviceChannel >= currentChannels_) {
    err_ = "device channel out of range";
    return false;
  }
  const double rate = currentRate_ > 0.0 ? currentRate_ : 48000.0;
  const double dur = std::clamp(durationSec, 0.05, 5.0);
  const int total = std::max(1, static_cast<int>(rate * dur + 0.5));
  toneChannel_.store(deviceChannel, std::memory_order_relaxed);
  toneFreq_.store(std::clamp(freqHz, 100.0, 8000.0), std::memory_order_relaxed);
  toneRate_.store(rate, std::memory_order_relaxed);
  tonePhase_.store(0.0, std::memory_order_relaxed);
  toneTotal_.store(total, std::memory_order_relaxed);
  toneRemaining_.store(total, std::memory_order_relaxed);
  toneActive_.store(true, std::memory_order_release);
  if (!toneAttached_) {
    manager_.addAudioCallback(this);
    toneAttached_ = true;
  }
  return true;
}

void JuceAudioOutput::stopTestTone() {
  toneActive_.store(false, std::memory_order_release);
  toneRemaining_.store(0, std::memory_order_relaxed);
  if (toneAttached_ && !running_) {
    manager_.removeAudioCallback(this);
    toneAttached_ = false;
  }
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
  if (currentRate_ > 0.0) toneRate_.store(currentRate_, std::memory_order_relaxed);
}

void JuceAudioOutput::audioDeviceStopped() {}

void JuceAudioOutput::audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputChannelData,
                                                       int numOutputChannels, int numSamples,
                                                       const juce::AudioIODeviceCallbackContext&) {
  // A05 测试音优先：暂停会话时也能从指定物理通道发声
  if (toneActive_.load(std::memory_order_acquire)) {
    for (int ch = 0; ch < numOutputChannels; ++ch)
      if (outputChannelData[ch]) std::memset(outputChannelData[ch], 0, sizeof(float) * static_cast<size_t>(numSamples));
    int remaining = toneRemaining_.load(std::memory_order_relaxed);
    if (remaining > 0) {
      const int total = toneTotal_.load(std::memory_order_relaxed);
      const int ch = toneChannel_.load(std::memory_order_relaxed);
      const double rate = std::max(1.0, toneRate_.load(std::memory_order_relaxed));
      const double freq = toneFreq_.load(std::memory_order_relaxed);
      const double inc = 2.0 * 3.14159265358979323846 * freq / rate;
      double phase = tonePhase_.load(std::memory_order_relaxed);
      const float gain = toneGain_.load(std::memory_order_relaxed);
      const int n = std::min(numSamples, remaining);
      const int elapsed = total - remaining;
      const int fade = std::max(1, static_cast<int>(rate * 0.015));
      float* dst = (ch >= 0 && ch < numOutputChannels) ? outputChannelData[ch] : nullptr;
      for (int i = 0; i < n; ++i) {
        const int pos = elapsed + i;
        const int edge = std::min(pos, std::max(0, total - pos - 1));
        const float env = std::min(1.0f, static_cast<float>(edge) / static_cast<float>(fade));
        if (dst) dst[i] = static_cast<float>(std::sin(phase)) * gain * env;
        phase += inc;
        if (phase >= 2.0 * 3.14159265358979323846) phase -= 2.0 * 3.14159265358979323846;
      }
      remaining -= n;
      tonePhase_.store(phase, std::memory_order_relaxed);
      toneRemaining_.store(remaining, std::memory_order_relaxed);
      if (remaining <= 0) toneActive_.store(false, std::memory_order_release);
    }
    return;
  }
  // RT 线程：直接把设备缓冲指针交给 Session 的渲染回调（按通道写入或清零）
  if (cb_) {
    cb_(outputChannelData, numOutputChannels, numSamples);
  } else {
    for (int ch = 0; ch < numOutputChannels; ++ch)
      if (outputChannelData[ch]) std::memset(outputChannelData[ch], 0, sizeof(float) * static_cast<size_t>(numSamples));
  }
}

} // namespace lp