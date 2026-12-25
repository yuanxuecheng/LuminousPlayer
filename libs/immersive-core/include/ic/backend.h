#pragma once
#include "export.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ic {

struct AudioDeviceInfo {
  std::string uid;
  std::string name;
  int maxOutputChannels = 0;
  int maxInputChannels = 0;
  double nominalSampleRate = 48000.0;
  bool isDefault = false;
};

struct OutputConfig {
  std::string deviceUid;
  int channels = 0;
  int sampleRate = 48000;
  int bufferFrames = 512;
};

// 音频输出后端接口（macOS 实现 = CoreAudio HAL；Windows/Mock = MockAudioOutput）。
// RT-safe 约定：RenderCallback 在音频 I/O 线程被调用，禁止在其中分配内存/加锁/打日志/调用 ObjC。
using RenderCallback = std::function<void(float* const* planar, int channels, int frames)>;

class IAudioOutput {
public:
  virtual ~IAudioOutput() = default;
  virtual std::vector<AudioDeviceInfo> devices() = 0;
  virtual bool open(const OutputConfig& cfg) = 0;
  virtual bool start(RenderCallback cb) = 0;
  virtual void stop() = 0;
  virtual void close() = 0;
  virtual int latencyFrames() const = 0;
  virtual OutputConfig config() const = 0;
  // 最近一次 open()/start() 失败的具体原因（可为空；用于把"音频输出启动失败"还原为可定位的信息）
  virtual std::string lastError() const { return {}; }
};

// Engine B 捕获后端接口（macOS = Core Audio Process Tap；B2 = 虚拟设备；Mock = 不可用）。
class ICapture {
public:
  virtual ~ICapture() = default;
  virtual bool isAvailable() const = 0;
  virtual bool requestPermission() = 0;
  virtual bool start(int channels, int sampleRate) = 0;
  virtual void stop() = 0;
  virtual int capturedChannels() const = 0;
  virtual int capturedSampleRate() const = 0;
};

} // namespace ic