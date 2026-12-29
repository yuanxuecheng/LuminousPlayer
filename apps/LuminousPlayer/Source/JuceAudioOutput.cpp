#include "JuceAudioOutput.h"

#include "CalibrationModel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lp {

JuceAudioOutput::JuceAudioOutput() {
  // 默认设备、请求 2 通道输出（设备声道不足时取设备上限；多声道设备默认激活通道由系统/JUCE 决定）
  const juce::String e = manager_.initialise(0, 2, nullptr, true);
  if (e.isNotEmpty()) {
    err_ = e.toStdString();
    juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 初始默认输出设备打开失败：") + e);
  }
  // 排障/验证开关：模拟“启动后默认设备未打开”的状态，验证起播时 ensureOpenOutputDevice() 的恢复路径
  if (std::getenv("LP_AUDIO_SIMULATE_UNOPENED") != nullptr) {
    manager_.closeAudioDevice();
    err_.clear();
    juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 检测到 LP_AUDIO_SIMULATE_UNOPENED，已关闭初始设备模拟未打开状态"));
  }
  refreshInfo();
  if (auto* d = manager_.getCurrentAudioDevice(); d != nullptr && d->isOpen()) {
    juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 启动时输出设备 [") + d->getName() + "] " +
                             juce::String(d->getActiveOutputChannels().countNumberOfSetBits()) + "ch @ " +
                             juce::String(d->getCurrentSampleRate()) + "Hz");
  } else {
    juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 启动时输出设备未打开（将按需自动恢复）"));
  }
}

JuceAudioOutput::~JuceAudioOutput() { close(); }

void JuceAudioOutput::refreshInfo() {
  info_ = {};
  auto* d = manager_.getCurrentAudioDevice();
  if (!d) return;
  const auto active = d->getActiveOutputChannels();
  const int activeN = active.countNumberOfSetBits();
  const int nameN = d->getOutputChannelNames().size();
  const juce::String typeName = manager_.getCurrentAudioDeviceType();
  info_.uid = ((typeName.isNotEmpty() ? typeName : d->getTypeName()) + "/" + d->getName()).toStdString();
  info_.name = d->getName().toStdString();
  // 实际已激活通道数（open() 会尝试激活全部物理输出通道）
  info_.maxOutputChannels = activeN > 0 ? activeN : nameN;
  info_.maxInputChannels = 0;
  info_.nominalSampleRate = d->getCurrentSampleRate();
  info_.isDefault = true;
}

bool JuceAudioOutput::hasOutputDevice() const {
  auto* d = manager_.getCurrentAudioDevice();
  if (d != nullptr && !d->getOutputChannelNames().isEmpty()) return true;
  // 启动时默认设备未能打开（currentAudioDevice 为空）但系统里仍有输出设备：
  // 仍选择真实 JUCE 后端，起播时由 ensureOpenOutputDevice() 逐个恢复可用设备。
  if (auto* type = manager_.getCurrentDeviceTypeObject()) {
    type->scanForDevices();
    return !type->getDeviceNames(false).isEmpty();
  }
  return false;
}

ic::AudioDeviceInfo JuceAudioOutput::currentDeviceInfo() const {
  if (!cachedDevices_.empty()) {
    for (const auto& d : cachedDevices_)
      if (d.isDefault && (info_.uid.empty() || d.uid == info_.uid)) return d;
  }
  return info_;
}

void JuceAudioOutput::updateCachedCurrent() {
  if (cachedDevices_.empty()) return;
  for (auto& d : cachedDevices_) {
    if (d.uid == info_.uid) {
      d.name = info_.name;
      d.maxOutputChannels = info_.maxOutputChannels;
      d.nominalSampleRate = info_.nominalSampleRate;
      d.isDefault = true;
    } else {
      d.isDefault = false;
    }
  }
}

void JuceAudioOutput::scanOutputDevices() {
  cachedDevices_.clear();
  auto* type = manager_.getCurrentDeviceTypeObject();
  if (!type) {
    refreshInfo();
    if (info_.maxOutputChannels > 0) cachedDevices_.push_back(info_);
    devicesScanned_ = true;
    return;
  }
  refreshInfo();
  const std::string currentUid = info_.uid;
  const std::string currentName = info_.name;
  auto* curDev = manager_.getCurrentAudioDevice();
  const int currentCapChannels = curDev ? curDev->getOutputChannelNames().size() : 0;
  type->scanForDevices();
  const auto names = type->getDeviceNames(false);
  for (const auto& nm : names) {
    ic::AudioDeviceInfo di;
    di.name = nm.toStdString();
    di.uid = ((type->getTypeName() + "/" + nm)).toStdString();
    di.isDefault = (di.uid == currentUid);
    if (di.name == currentName && currentCapChannels > 0) {
      di.maxOutputChannels = currentCapChannels;
      di.nominalSampleRate = info_.nominalSampleRate > 0.0 ? info_.nominalSampleRate : 48000.0;
    } else {
      int ch = 0;
      double rate = 48000.0;
      std::unique_ptr<juce::AudioIODevice> tmp(type->createDevice(nm, juce::String()));
      if (tmp) {
        juce::BigInteger twoOut;
        twoOut.setRange(0, 2, true);
        for (double sr : {48000.0, 44100.0, 96000.0}) {
          const juce::String err = tmp->open(juce::BigInteger(), twoOut, sr, 512);
          if (err.isEmpty() && tmp->isOpen()) {
            ch = tmp->getOutputChannelNames().size();
            rate = tmp->getCurrentSampleRate() > 0.0 ? tmp->getCurrentSampleRate() : sr;
            tmp->close();
            break;
          }
          if (tmp->isOpen()) tmp->close();
        }
      }
      // 个别设备在扫描时无法短暂打开（被独占/驱动忙碌）：仍列出，声道按 2 处理并如实标称
      di.maxOutputChannels = ch > 0 ? ch : 2;
      di.nominalSampleRate = rate;
    }
    cachedDevices_.push_back(std::move(di));
  }
  if (cachedDevices_.empty() && info_.maxOutputChannels > 0) cachedDevices_.push_back(info_);
  bool hasCur = false;
  for (const auto& d : cachedDevices_) if (d.isDefault) hasCur = true;
  if (!hasCur && info_.maxOutputChannels > 0) {
    ic::AudioDeviceInfo cur = info_;
    cur.maxOutputChannels = currentCapChannels > 0 ? currentCapChannels : cur.maxOutputChannels;
    cur.isDefault = true;
    cachedDevices_.insert(cachedDevices_.begin(), cur);
  }
  devicesScanned_ = true;
}

std::vector<ic::AudioDeviceInfo> JuceAudioOutput::outputDevices(bool rescan) {
  if (rescan || !devicesScanned_) scanOutputDevices();
  return cachedDevices_;
}

std::vector<ic::AudioDeviceInfo> JuceAudioOutput::devices() { return outputDevices(false); }

bool JuceAudioOutput::selectOutputDevice(const std::string& uid, std::string* error) {
  if (!devicesScanned_) scanOutputDevices();
  if (info_.uid == uid) return true;
  const ic::AudioDeviceInfo* target = nullptr;
  for (const auto& d : cachedDevices_)
    if (d.uid == uid) { target = &d; break; }
  if (!target) {
    if (error) *error = "未找到输出设备（请刷新设备列表）";
    return false;
  }
  // 释放回调，避免切换设备过程中旧设备回调重入
  if (toneAttached_) {
    manager_.removeAudioCallback(this);
    toneAttached_ = false;
  }
  running_ = false;
  opened_ = false;
  toneActive_.store(false, std::memory_order_release);

  const auto oldSetup = manager_.getAudioDeviceSetup();
  const juce::String devName = juce::String::fromUTF8(target->name.c_str());
  const int wantCh = std::max(1, target->maxOutputChannels);

  auto attempt = [&](bool fullChannels, double sampleRate, int buffer) {
    juce::AudioDeviceManager::AudioDeviceSetup setup;
    setup.outputDeviceName = devName;
    setup.inputDeviceName = juce::String();
    setup.useDefaultInputChannels = true;
    if (fullChannels) {
      juce::BigInteger bits;
      bits.setRange(0, wantCh, true);
      setup.outputChannels = bits;
      setup.useDefaultOutputChannels = false;
    } else {
      setup.useDefaultOutputChannels = true;
    }
    setup.sampleRate = sampleRate;
    setup.bufferSize = buffer;
    return manager_.setAudioDeviceSetup(setup, true);
  };

  juce::String e = attempt(true, 48000.0, 512);
  if (e.isNotEmpty()) e = attempt(true, 0.0, 0);
  if (e.isNotEmpty()) e = attempt(false, 0.0, 0);
  if (e.isNotEmpty() || manager_.getCurrentAudioDevice() == nullptr) {
    // 回滚到原设备
    juce::AudioDeviceManager::AudioDeviceSetup back = oldSetup;
    if (back.outputDeviceName.isNotEmpty()) {
      const juce::String rollbackErr = manager_.setAudioDeviceSetup(back, true);
      (void)rollbackErr;
    }
    // 回滚也失败时（设备被拔出/驱动异常），走统一恢复逻辑，避免管理器停在“无当前设备”状态
    auto* afterRollback = manager_.getCurrentAudioDevice();
    if (afterRollback == nullptr || !afterRollback->isOpen()) {
      (void)ensureOpenOutputDevice();
    }
    refreshInfo();
    updateCachedCurrent();
    err_ = e.isNotEmpty() ? ("打开音频输出设备失败：" + e.toStdString()) : std::string("打开音频输出设备失败");
    if (error) *error = err_;
    return false;
  }
  err_.clear();
  refreshInfo();
  // 以设备实际激活通道数与当前采样率更新缓存，供 Session/UI 使用
  updateCachedCurrent();
  for (auto& d : cachedDevices_) {
    if (d.uid == info_.uid) {
      d.maxOutputChannels = info_.maxOutputChannels;
      d.nominalSampleRate = info_.nominalSampleRate;
      d.isDefault = true;
    }
  }
  return true;
}

bool JuceAudioOutput::ensureOpenOutputDevice() {
  auto usable = [this]() -> bool {
    auto* d = manager_.getCurrentAudioDevice();
    return d != nullptr && d->isOpen() && !d->getOutputChannelNames().isEmpty();
  };
  if (usable()) return true;
  juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 当前没有已打开的输出设备，开始恢复（自动尝试当前设备/设备列表/系统默认）"));

  // 以最保守参数（默认输出通道、驱动默认采样率/缓冲、不抓输入）尝试打开指定设备。
  // 每次都先 closeAudioDevice()：JUCE 在 open 失败时仍保留 currentAudioDevice 指针，
  // 且 setAudioDeviceSetup 遇到相同 setup 会直接返回成功而不真正重开，必须先清掉旧对象。
  auto trySetup = [this](const juce::String& name, double rate, int buffer) -> bool {
    if (manager_.getCurrentAudioDevice() != nullptr) manager_.closeAudioDevice();
    juce::AudioDeviceManager::AudioDeviceSetup setup;
    setup.outputDeviceName = name;
    setup.inputDeviceName = {};
    setup.useDefaultInputChannels = true;
    setup.useDefaultOutputChannels = true;
    setup.outputChannels.clear();
    setup.inputChannels.clear();
    setup.sampleRate = rate;
    setup.bufferSize = buffer;
    const juce::String e = manager_.setAudioDeviceSetup(setup, false);
    if (e.isNotEmpty()) {
      err_ = "打开音频输出设备失败：" + e.toStdString();
      juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 打开失败 [") + name + juce::String::fromUTF8("]：") + e);
    }
    refreshInfo();
    auto* nd = manager_.getCurrentAudioDevice();
    if (nd != nullptr && nd->isOpen() && !nd->getOutputChannelNames().isEmpty()) {
      err_.clear();
      juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 已恢复输出设备 [") + nd->getName() + "] " +
                               juce::String(nd->getActiveOutputChannels().countNumberOfSetBits()) + "ch @ " +
                               juce::String(nd->getCurrentSampleRate()) + "Hz");
      devicesScanned_ = false; // 驱动类型/当前设备可能变化，下次枚举重新扫描
      return true;
    }
    return false;
  };

  // 1) 当前设备存在但未处于打开状态：按设备名用默认参数重开（覆盖启动时设备被占用/格式不支持等）
  juce::String currentName;
  if (auto* d = manager_.getCurrentAudioDevice()) currentName = d->getName();
  if (currentName.isEmpty()) currentName = manager_.getAudioDeviceSetup().outputDeviceName;
  if (currentName.isNotEmpty() && trySetup(currentName, 0.0, 0)) return true;

  // 2) 当前设备不可用（被拔出/禁用/驱动异常）：逐个尝试当前驱动类型下的其他输出设备
  if (auto* type = manager_.getCurrentDeviceTypeObject()) {
    type->scanForDevices();
    const auto names = type->getDeviceNames(false);
    for (const auto& nm : names) {
      if (nm == currentName) continue;
      if (trySetup(nm, 0.0, 0)) return true;
    }
  }

  // 2b) 当前驱动类型（如 WASAPI）全部失败时，尝试其他驱动类型（DirectSound 等）
  for (auto* type : manager_.getAvailableDeviceTypes()) {
    if (type == nullptr) continue;
    const juce::String typeName = type->getTypeName();
    if (typeName == manager_.getCurrentAudioDeviceType()) continue;
    manager_.setCurrentAudioDeviceType(typeName, false);
    type->scanForDevices();
    for (const auto& nm : type->getDeviceNames(false)) {
      if (trySetup(nm, 0.0, 0)) return true;
    }
  }

  // 3) 最后重新初始化系统默认输出设备
  if (manager_.getCurrentAudioDevice() != nullptr) manager_.closeAudioDevice();
  err_.clear();
  const juce::String initErr = manager_.initialise(0, 2, nullptr, true);
  if (initErr.isNotEmpty()) err_ = "打开音频输出设备失败：" + initErr.toStdString();
  refreshInfo();
  if (usable()) {
    err_.clear();
    juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 已通过重新初始化默认设备恢复输出"));
    devicesScanned_ = false;
    return true;
  }
  if (err_.empty()) err_ = "未找到可用的音频输出设备（请检查系统声音输出与声卡驱动）";
  juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 输出设备恢复失败：") + juce::String::fromUTF8(err_.c_str()));
  return false;
}

bool JuceAudioOutput::open(const ic::OutputConfig& cfg) {
  if (running_) return false;
  err_.clear();
  if (!ensureOpenOutputDevice()) {
    if (err_.empty()) err_ = "未找到可用的音频输出设备（请检查系统声音输出与声卡驱动）";
    return false;
  }
  auto* d = manager_.getCurrentAudioDevice();
  if (d == nullptr) {
    err_ = "未找到可用的音频输出设备（请检查系统声音输出与声卡驱动）";
    return false;
  }
  // 激活全部物理输出通道 + 尽量匹配会话采样率 + 512 帧缓冲（PRD §6.10）
  {
    auto setup = manager_.getAudioDeviceSetup();
    bool changed = false;
    const int totalCh = d->getOutputChannelNames().size();
    if (totalCh > 0) {
      juce::BigInteger all;
      all.setRange(0, totalCh, true);
      if (setup.useDefaultOutputChannels || setup.outputChannels != all) {
        setup.useDefaultOutputChannels = false;
        setup.outputChannels = all;
        changed = true;
      }
    }
    if (cfg.sampleRate > 0 && std::abs(d->getCurrentSampleRate() - static_cast<double>(cfg.sampleRate)) > 0.5) {
      const auto rates = d->getAvailableSampleRates();
      if (rates.contains(static_cast<double>(cfg.sampleRate))) {
        setup.sampleRate = static_cast<double>(cfg.sampleRate);
        changed = true;
      }
    }
    if (cfg.bufferFrames > 0 && setup.bufferSize != cfg.bufferFrames &&
        d->getAvailableBufferSizes().contains(cfg.bufferFrames)) {
      setup.bufferSize = cfg.bufferFrames;
      changed = true;
    }
    if (changed) {
      const auto previous = manager_.getAudioDeviceSetup();
      const auto e = manager_.setAudioDeviceSetup(setup, false);
      refreshInfo();
      d = manager_.getCurrentAudioDevice();
      if (e.isNotEmpty() || d == nullptr || !d->isOpen() || d->getOutputChannelNames().isEmpty()) {
        // 全通道/采样率/缓冲重配失败时不直接判定起播失败：先恢复原设置，再走默认设备恢复
        const std::string detail = e.isNotEmpty() ? ("无法按会话参数配置音频输出设备：" + e.toStdString()) : std::string("无法按会话参数配置音频输出设备");
        juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: ") + juce::String::fromUTF8(detail.c_str()) + juce::String::fromUTF8("，尝试恢复原设置/默认设备"));
        bool restored = false;
        if (previous.outputDeviceName.isNotEmpty()) {
          if (auto* pd = manager_.getCurrentAudioDevice()) {
            if (!pd->isOpen()) manager_.closeAudioDevice();
          }
          const juce::String re = manager_.setAudioDeviceSetup(previous, false);
          refreshInfo();
          d = manager_.getCurrentAudioDevice();
          restored = re.isEmpty() && d != nullptr && d->isOpen() && !d->getOutputChannelNames().isEmpty();
        }
        if (!restored) restored = ensureOpenOutputDevice();
        if (!restored) {
          err_ = detail;
          return false;
        }
        d = manager_.getCurrentAudioDevice();
        if (d == nullptr) {
          err_ = detail;
          return false;
        }
      }
    }
  }
  cfg_ = cfg;
  currentRate_ = d->getCurrentSampleRate();
  currentChannels_ = d->getActiveOutputChannels().countNumberOfSetBits();
  if (currentChannels_ <= 0) currentChannels_ = d->getOutputChannelNames().size();
  if (currentChannels_ <= 0) {
    err_ = "音频输出设备没有可用的输出通道";
    opened_ = false;
    return false;
  }
  info_.maxOutputChannels = currentChannels_;
  if (cfg_.channels <= 0 || cfg_.channels > currentChannels_) cfg_.channels = currentChannels_;
  if (currentRate_ > 0.0) cfg_.sampleRate = static_cast<int>(currentRate_ + 0.5);
  opened_ = true;
  err_.clear();
  updateCachedCurrent();
  juce::Logger::writeToLog(juce::String::fromUTF8("JuceAudioOutput: 音频输出已打开 [") + juce::String(info_.name) + "] " +
                           juce::String(currentChannels_) + "ch @ " + juce::String(currentRate_, 0) + "Hz");
  return true;
}

bool JuceAudioOutput::start(ic::RenderCallback cb) {
  if (!opened_ || running_) return false;
  auto* d = manager_.getCurrentAudioDevice();
  if (d == nullptr || !d->isOpen() || d->getOutputChannelNames().isEmpty()) {
    // 设备在 open() 之后被系统回收/拔出：重新走完整打开流程
    opened_ = false;
    if (!open(cfg_)) return false;
  }
  cb_ = std::move(cb);
  appliedGain_ = std::clamp(masterGain_.load(std::memory_order_relaxed), 0.0f, 1.0f);
  if (!toneAttached_) {
    manager_.addAudioCallback(this);
    toneAttached_ = true;
  }
  d = manager_.getCurrentAudioDevice();
  if (d == nullptr || !d->isOpen()) {
    err_ = "音频输出设备未能启动（可能被其他程序独占）";
    if (toneAttached_) {
      manager_.removeAudioCallback(this);
      toneAttached_ = false;
    }
    cb_ = nullptr;
    opened_ = false;
    return false;
  }
  running_ = true;
  return true;
}

void JuceAudioOutput::setMasterGain(float gain) {
  if (!std::isfinite(gain)) gain = 1.0f;
  masterGain_.store(std::clamp(gain, 0.0f, 1.0f), std::memory_order_relaxed);
}

float JuceAudioOutput::masterGain() const { return masterGain_.load(std::memory_order_relaxed); }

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
  stopCalibrationChirp();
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

bool JuceAudioOutput::startCalibrationChirp(double durationSec, double f0, double f1, float amplitude) {
  if (toneActive_.load(std::memory_order_acquire)) stopTestTone();
  if (!opened_) {
    ic::OutputConfig c = cfg_;
    if (c.sampleRate <= 0) c.sampleRate = 48000;
    if (c.channels <= 0) c.channels = 2;
    if (!open(c)) return false;
  }
  const double rate = currentRate_ > 0.0 ? currentRate_ : 48000.0;
  lp::calib::ChirpSpec spec;
  spec.durationSec = std::clamp(durationSec, 0.05, 1.0);
  spec.f0 = f0;
  spec.f1 = f1;
  spec.fadeSec = 0.015;
  auto samples = lp::calib::makeChirp(rate, spec, std::clamp(amplitude, 0.02f, 0.8f));
  if (samples.empty()) return false;
  // 仅在 chirpActive_==false 时改写 RT 只读缓冲（调用方在回调未激活时调用；start 前保证已停止）
  chirpActive_.store(false, std::memory_order_release);
  if (!running_ && toneAttached_) {
    manager_.removeAudioCallback(this);
    toneAttached_ = false;
  }
  chirpSamples_.swap(samples);
  chirpIndex_.store(0, std::memory_order_relaxed);
  chirpStartRecorded_.store(false, std::memory_order_relaxed);
  chirpOutputStartSec_.store(0.0, std::memory_order_relaxed);
  chirpActive_.store(true, std::memory_order_release);
  if (!toneAttached_) {
    manager_.addAudioCallback(this);
    toneAttached_ = true;
  }
  return true;
}

void JuceAudioOutput::stopCalibrationChirp() {
  chirpActive_.store(false, std::memory_order_release);
  chirpIndex_.store(0, std::memory_order_relaxed);
  if (toneAttached_ && !running_) {
    manager_.removeAudioCallback(this);
    toneAttached_ = false;
  }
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
  const double latSec = currentRate_ > 0.0 ? static_cast<double>(device->getOutputLatencyInSamples()) / currentRate_ : 0.0;
  outputLatencySec_.store(std::max(0.0, latSec), std::memory_order_relaxed);
}

void JuceAudioOutput::audioDeviceStopped() {}

void JuceAudioOutput::audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputChannelData,
                                                       int numOutputChannels, int numSamples,
                                                       const juce::AudioIODeviceCallbackContext&) {
#ifdef _WIN32
  static thread_local bool threadNamed = false;
  if (!threadNamed) {
    threadNamed = true;
    using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
    static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-audio");
    if (std::getenv("LP_THREAD_LOG")) {
      if (const char* tmp = std::getenv("TEMP")) {
        std::string p = std::string(tmp) + "\\lp_thread_ids.log";
        if (FILE* f = std::fopen(p.c_str(), "a")) {
          std::fprintf(f, "lp-audio %lu\n", static_cast<unsigned long>(GetCurrentThreadId()));
          std::fclose(f);
        }
      }
    }
  }
#endif
  // M16 回环校准扫频优先（独立于 Session 与主音量/静音；所有物理输出通道同发单声道扫频）
  if (chirpActive_.load(std::memory_order_acquire)) {
    for (int ch = 0; ch < numOutputChannels; ++ch)
      if (outputChannelData[ch]) std::memset(outputChannelData[ch], 0, sizeof(float) * static_cast<size_t>(numSamples));
    const int idx = chirpIndex_.load(std::memory_order_relaxed);
    const int total = static_cast<int>(chirpSamples_.size());
    if (idx < total && numSamples > 0) {
      if (!chirpStartRecorded_.load(std::memory_order_relaxed)) {
        const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
        chirpOutputStartSec_.store(now + outputLatencySec_.load(std::memory_order_relaxed), std::memory_order_release);
        chirpStartRecorded_.store(true, std::memory_order_release);
      }
      const int n = std::min(numSamples, total - idx);
      for (int ch = 0; ch < numOutputChannels; ++ch) {
        float* out = outputChannelData[ch];
        if (!out) continue;
        for (int i = 0; i < n; ++i) out[i] = chirpSamples_[static_cast<size_t>(idx + i)];
      }
      const int next = idx + n;
      chirpIndex_.store(next, std::memory_order_relaxed);
      if (next >= total) chirpActive_.store(false, std::memory_order_release);
    } else {
      chirpActive_.store(false, std::memory_order_release);
    }
    return;
  }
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
    // A02 主音量：输出端平滑增益（试音路径已在上方独立返回，不受此增益影响）
    const float target = masterGain_.load(std::memory_order_relaxed);
    if (numSamples > 0 && (target != 1.0f || appliedGain_ != 1.0f)) {
      const float start = appliedGain_;
      const float step = (target - start) / static_cast<float>(numSamples);
      for (int ch = 0; ch < numOutputChannels; ++ch) {
        float* buf = outputChannelData[ch];
        if (!buf) continue;
        float gain = start;
        for (int i = 0; i < numSamples; ++i) {
          buf[i] *= gain;
          gain += step;
        }
      }
    }
    appliedGain_ = target;
  } else {
    for (int ch = 0; ch < numOutputChannels; ++ch)
      if (outputChannelData[ch]) std::memset(outputChannelData[ch], 0, sizeof(float) * static_cast<size_t>(numSamples));
  }
}

} // namespace lp