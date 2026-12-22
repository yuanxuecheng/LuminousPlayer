#pragma once
#include "channel_map.h"
#include "decision.h"
#include "event.h"
#include "export.h"
#include "layout.h"
#include "media_info.h"
#include "meter_frame.h"
#include "types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ic {

class IAudioOutput;
class ICapture;
class IMediaProbe;
class IDecoder;

// PRD §16.3 契约
struct OpenOptions {
  std::string path;
  EnginePreference engine = EnginePreference::Auto; // Auto / Immersive(A) / System(B)
  LayoutTarget target;                              // 目标扬声器布局（坐标数组，非仅枚举）
  int preferredSampleRate = 48000;
  bool enableAnalysis = true; // 关闭可省 CPU（纯播放场景）
};

struct SessionStats {
  uint64_t framesRendered = 0; // 解码线程已产出的帧
  uint64_t framesUnderrun = 0; // 音频回调中环形缓冲不足而补零的帧
  uint32_t meterFrames = 0;    // 已派发的 MeterFrame 数
  uint32_t meterDropped = 0;   // 回调跟不上被丢弃的帧数
};

// 一次「文件 → 引擎 → 输出设备 → 可视化」的会话（状态机 + 线程编排）。
// 线程：
//   控制线程（调用方）  open/play/pause/seek/switchEngine
//   T_decode            readFrames → PCM 环形缓冲（500 ms）+ 分析队列
//   T_analysis          10 ms hop → MeterFrame → meterCallback（可丢帧）
//   T_audio (RT)        RenderCallback：环形缓冲 → 设备（由 IAudioOutput 实现驱动）
// 线程安全：控制接口互相串行（内部互斥）；回调不在锁内调用。
class ICORE_API Session {
public:
  static std::unique_ptr<Session> create(OpenOptions opts, IAudioOutput* output, ICapture* capture);
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // 注入探针/解码器（不注入时：探针按扩展名推断、解码器为静音源）
  void setProbe(std::shared_ptr<IMediaProbe> probe);
  void setDecoder(std::unique_ptr<IDecoder> decoder);

  bool open();
  bool play();
  bool pause();
  bool seek(int64_t ptsUs);
  bool switchEngine(EnginePreference pref);
  bool setLayout(const LayoutTarget& target);

  // 播放端 Downmix To ST：开启后 RT 输出把渲染布局各声道按 gainL/gainR（线性，按渲染通道顺序）
  // 混入设备 L/R 通道，其它设备声道静音；关闭后恢复逐声道直通映射。可在播放中无锁切换。
  void setStereoDownmix(bool enabled, const std::vector<float>& gainL, const std::vector<float>& gainR);

  void setEventCallback(std::function<void(const Event&)> cb);
  void setMeterCallback(std::function<void(const MeterFrame&)> cb); // 30–100 Hz，可丢

  // 可视化 PCM 抽头（可选；由分析线程回调，不在 RT 音频线程）。
  //   channelData：渲染布局的 planar PCM（通道顺序与 channelMap().renderLayout 一致）；
  //                队列空闲且状态为 Paused / Ended 时回调静音块（channelData 元素为 nullptr），
  //                驱动可视化包络自然衰减而不是冻结在最后一帧。
  //   timestampSeconds：单调递增（按采样计数推进，不因 seek 回退）。
  using PcmTapCallback = std::function<void(const float* const* channelData, int channels,
                                            int frames, int sampleRate, double timestampSeconds)>;
  void setPcmTapCallback(PcmTapCallback cb);

  const MediaInfo& mediaInfo() const;
  const ChannelMap& channelMap() const;
  SessionState state() const;
  EngineId activeEngine() const;
  // 最近一次引擎决策（含 reasonKey/ruleId/warnings；A04 播放方式与状态栏使用）
  const Decision& decision() const;
  const LayoutTarget& targetLayout() const;
  bool decoderPreparing() const;
  std::string decoderPreparingStatus() const;
  std::string decoderError() const;
  int64_t positionUs() const;
  int64_t durationUs() const;
  SessionStats stats() const;

  // 分析结果（最近一帧的完整指标，供工程模式/测试读取；无数据时返回默认值）
  const MeterFrame& lastMeterFrame() const;

private:
  Session();
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ic