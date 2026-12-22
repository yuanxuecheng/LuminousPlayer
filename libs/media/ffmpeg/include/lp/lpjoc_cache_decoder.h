#pragma once
#include "ic/probe.h"
#include "lp/joc_source_meter.h"
#include "lp/openjoc_cli_decoder.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lp {

// 自研 LP-JOC 渲染后端（ic::IDecoder 实现）。
//
// 背景：OpenJOC 0.22.1 的 compatibility renderer 在 7.1.4 输出上对不在 5.x 基础床内的
// 声道做「5.x+相位重建」，会把 Lb/Rb、Ltr/Rtr 混入 Ls/Rs，把 Ltf/Rtf 混入 L/R
// （官方 7.1.4 测试音：目标声道 59% / 相邻基准声道 41% 同相叠加，实测 -1.59 dB）。
// 本后端改用仓库内自研的 libs/lpjoc 内核（逐 AU 解码 + QMF 重建 + OAMD 对象声像），
// 12 个输出声道相互独立（官方测试音 12/12 段隔离验证全部 ≤ -80 dBFS）。
//
// 工作方式：
//  - 与既有 OpenJocCliDecoder 相同的「整段预渲染缓存」思路：ffmpeg 抽取 E-AC-3 裸流 +
//    解码 5.1 床 PCM（f32le），后台线程用 lpjoc 内核渲染为 7.1.4 逐声道独立 f32 WAV；
//  - 进度式播放：lpjoc 内核渲染速度约为实时 8~9 倍，先攒够开头约 2 秒 PCM 即切换 Ready 开播，
//    后台继续顺序写盘；读取端按已写盘帧数节流等待，因此首次打开无需等整片渲染完成；
//  - 缓存键：输入路径+大小+mtime+目标预设+版本；完成后写 .done 标记，再次打开秒开。
//  - 仅支持 7.1.4 目标（当前产品默认目标）；其它布局由调用方继续走 OpenJOC 后端。
class LpJocCacheDecoder final : public ic::IDecoder {
public:
  explicit LpJocCacheDecoder(std::string ffmpegExe = {});
  ~LpJocCacheDecoder() override;
  LpJocCacheDecoder(const LpJocCacheDecoder&) = delete;
  LpJocCacheDecoder& operator=(const LpJocCacheDecoder&) = delete;

  bool open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) override;
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override;
  void seek(int64_t ptsUs) override;
  double durationSec() const override;
  int sampleRate() const override;

  bool isPreparing() const override;
  std::string preparingStatus() const override;
  void cancel() override;

  std::string lastError() const override;
  bool available() const;
  std::shared_ptr<OpenJocDiagnostics> diagnostics() const { return diag_; }

  // DD+JOC 源侧电平（声床/对象）回调：随 readFrames 推进按 AU（32 ms）节流触发。
  // 回调在解码线程调用；PlayerEngine 只做短拷贝，不阻塞。
  using JocMeterCallback = std::function<void(const JocSourceMeterFrame&)>;
  void setJocMeterCallback(JocMeterCallback cb);

  struct State;

private:
  std::shared_ptr<State> st_;
  std::shared_ptr<OpenJocDiagnostics> diag_;
};

} // namespace lp