#pragma once
// ISA 分析器（M08）：10 ms 步进、400 ms 滑窗 → MeterFrame（100 fps）。
// 线程：T_analysis 单线程调用 process()；不分配在音频 RT 线程。
// 算法口径见 PRD §6.8.1–§6.8.4。
#include "../../include/ic/layout.h"
#include "../../include/ic/meter_frame.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace ic::analysis {

struct AnalyzerConfig {
  int sampleRate = 48000;
  int hopMs = 10;
  int windowMs = 400;
  int shortTermMs = 3000;
  LayoutTarget layout; // 为空或通道数不匹配时退回默认 7.1.4 启发式
  bool computeTruePeak = true;
  bool computeCorrelation = true;
  bool computeHoa = true;
};

// 完整指标帧 = 跨产品契约 MeterFrame + ISA 内部扩展字段（不越过 ic API 边界）
struct AnalyzerOutput {
  MeterFrame frame;
  std::vector<float> truePeakDb; // 每通道（dBTP）
  float lra = std::numeric_limits<float>::quiet_NaN(); // 短时样本 <2 时为 NaN（不可用）
  float hoa[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
  float azimuthDeg = 0.0f;   // 能量重心方位角（0=正前，+右）
  float elevationDeg = 0.0f; // 能量重心仰角（+上）
  float totalEnergy = 0.0f;  // P = Σ_{非 LFE} RMS²
};

class Analyzer {
public:
  explicit Analyzer(const AnalyzerConfig& cfg);
  ~Analyzer();
  Analyzer(const Analyzer&) = delete;
  Analyzer& operator=(const Analyzer&) = delete;

  void setLayout(const LayoutTarget& layout);
  void reset();

  int channels() const noexcept { return channels_; }
  int sampleRate() const noexcept { return fs_; }
  int hopSize() const noexcept { return hopSize_; }

  // planar[0..channels)[frames]；startPtsUs / startHostTimeNs 仅在 reset() 后首次调用时生效。
  void process(const float* const* planar, int frames, int64_t startPtsUs, int64_t startHostTimeNs,
               std::vector<AnalyzerOutput>& out);

  // 把不足一个 hop 的尾帧补零凑满并输出
  void flush(std::vector<AnalyzerOutput>& out);

private:
  void finishHop(std::vector<AnalyzerOutput>& out);
  void recomputeIntegrated();
  void recomputeLra();
  void resolveLayout();

  // 配置
  int fs_ = 48000;
  int channels_ = 0;
  int hopSize_ = 480;
  int windowHops_ = 40;
  int stHops_ = 300;
  int blockHops_ = 10;
  int stSampleEveryHops_ = 100; // LRA 采样：每 1 s
  bool computeTruePeak_ = true;
  bool computeCorrelation_ = true;
  bool computeHoa_ = true;
  LayoutTarget layout_;

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ic::analysis