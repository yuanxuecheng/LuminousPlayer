#pragma once
// M16 A05 声学回环延迟校准：输入设备枚举 + 临时输入采集 + 异步测量（JUCE 平台层）。
// 输出端通过 JuceAudioOutput::startCalibrationChirp 播放扫频；本类只负责枚举/打开输入设备、
// 采集 PCM、等待扫频完成并调用 CalibrationModel 纯算法，结果如实区分 Running / Done / Failed。

#include <memory>
#include <string>
#include <vector>

namespace lp {

class JuceAudioOutput;

struct InputDeviceInfo {
  std::string name;
  bool isDefault = false;
};

struct LoopbackCalibrationResult {
  enum class State { Idle, Running, Done, Failed };
  State state = State::Idle;
  double delayMs = 0.0;       // 回环实测延迟（ms，仅 Done 有效）
  double correlation = 0.0;   // 归一化互相关峰值（0..1，越高越可信）
  double inputSampleRate = 0.0;
  std::string inputName;
  std::string error;          // Failed 时的中文/技术原因
};

class LoopbackCalibrator {
public:
  explicit LoopbackCalibrator(JuceAudioOutput& output);
  ~LoopbackCalibrator();
  LoopbackCalibrator(const LoopbackCalibrator&) = delete;
  LoopbackCalibrator& operator=(const LoopbackCalibrator&) = delete;

  // 枚举当前平台全部真实输入（采集）设备；不打开设备、不改变当前输出。
  static std::vector<InputDeviceInfo> listInputDevices();

  // 开始一次异步回环测量；若正在运行先取消旧的并等待结束。失败原因同时写入 result().error。
  bool start(const std::string& inputDeviceName, std::string* error = nullptr);
  // 取消并等待后台线程退出（最多约一个采集周期，内部循环 5 ms 检查取消标志）。
  void cancel();
  // 回到 Idle（如打开/关闭 A05 时清掉旧结果）。
  void reset();

  LoopbackCalibrationResult result() const;
  bool running() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace lp