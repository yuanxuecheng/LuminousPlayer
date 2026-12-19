#pragma once
// M6 视频预览同步策略（纯函数，零 JUCE/GL 依赖，便于单测）。
// 音频主时钟是唯一基准：
//   * 大跳变（单次 UI 采样间位置差 > 0.60 s）、落后于视频流起点、或持续落后流 > 1.20 s → 重开 ffmpeg；
//   * 重开/新建 ffmpeg 后有 2.5 s 启动宽限期：ffmpeg 启动 + 精确 Seek 首帧可能耗时数百毫秒到 2 秒，
//     宽限期内不用「落后于流」判据，避免首帧尚未到达就反复重启的活锁。
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lp::video {

inline constexpr double kBigJumpSec = 0.60;
inline constexpr double kBeforeStreamMarginSec = 0.10;
inline constexpr double kWayBehindSec = 1.20;
inline constexpr std::int64_t kRestartGraceMs = 2500;
inline constexpr double kSeekBackoffSec = 0.05;

struct SyncInput {
  double posSec = 0.0;          // 音频主时钟位置（秒）
  double lastUiPosSec = -1.0;   // 上一次 UI 采样位置（<0 表示首次）
  double streamBaseSec = 0.0;   // 当前 ffmpeg 流的起点（-ss）
  double framesRead = 0.0;      // 当前流已读帧数（含被丢弃的追赶帧）
  int fps = 12;                 // 预览帧率
  std::int64_t sinceResetMs = 0; // 距当前流启动/上次重启的墙钟毫秒
};

struct SyncDecision {
  bool bigJump = false;
  bool beforeStream = false;
  bool wayBehindStream = false;
  bool restart = false;
  double restartStartSec = 0.0;
};

inline SyncDecision decideRestart(const SyncInput& in) {
  SyncDecision d;
  const int fps = in.fps > 0 ? in.fps : 1;
  const double expected = in.streamBaseSec + in.framesRead / static_cast<double>(fps);
  d.bigJump = in.lastUiPosSec >= 0.0 && std::fabs(in.posSec - in.lastUiPosSec) > kBigJumpSec;
  d.beforeStream = in.posSec < in.streamBaseSec - kBeforeStreamMarginSec;
  d.wayBehindStream = in.sinceResetMs > kRestartGraceMs && in.posSec > expected + kWayBehindSec;
  d.restart = d.bigJump || d.beforeStream || d.wayBehindStream;
  d.restartStartSec = std::max(0.0, in.posSec - kSeekBackoffSec);
  return d;
}

}  // namespace lp::video