#pragma once
// M6/M20 视频预览同步策略（纯函数，零 JUCE/GL 依赖，便于单测）。
// 音频主时钟是唯一基准：
//   * 当前播放位置远超流已读到的位置（> 1.5 s，且已过启动宽限期）、落后于视频流起点、或真实 Seek 大跳变 → 重开 ffmpeg；
//   * 重开后从当前音频位置前 30 ms 精确 -ss 起点，第一时间给出“当前时刻”的画面，不再从旧起点逐帧追赶；
//   * 重开/新建 ffmpeg 后有 2.0 s 启动宽限期：ffmpeg 启动 + 精确 Seek 首帧可能耗时数百毫秒到 1 秒多，
//     宽限期内不用「落后于流」判据，避免首帧尚未到达就反复重启的活锁（M20 实机：旧 2.5 s 宽限期 + 未屏蔽重复
//     重启请求在 CPU 紧张时会反复杀进程，缩略图停在几十秒前的旧帧）。
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lp::video {

inline constexpr double kBigJumpSec = 0.40;
inline constexpr double kBeforeStreamMarginSec = 0.10;
inline constexpr double kWayBehindSec = 1.5;   // 持续落后超过 1.5 s 才判「流解码跟不上」：ffmpeg 启动/seek 后常有一次几十到上百帧的追赶突发，0.45 s 会把正在追赶的流误杀
// 每次重开 ffmpeg 后的启动宽限期：2 核机器上 ffmpeg 启动 + 1080p 精确 seek + 首批帧解码
// 在应用满载或系统内存紧张时可达 10 s 以上，期间 framesRead 很小并不代表「解码跟不上」。
inline constexpr std::int64_t kRestartGraceMs = 6000;
// 首帧宽限：ffmpeg 尚未交付任何一帧时（framesRead == 0）只受这个硬上限约束。
// 只要进程还活着，杀重启不会让慢启动变快，反而会在每 6 s 杀一次、永远看不到第一帧。
inline constexpr std::int64_t kFirstFrameGraceMs = 30000;
// 已出帧后，只有「持续没有新帧进度」超过该时长且明显落后才重启；
// 正在丢帧追赶（framesRead 仍在增长）时不重启，避免在满载机器上把正在追赶的流反复杀死。
inline constexpr std::int64_t kFrameStallMs = 12000;
inline constexpr double kSeekBackoffSec = 0.03;

struct SyncInput {
  double posSec = 0.0;          // 音频主时钟位置（秒）
  double lastUiPosSec = -1.0;   // 上一次 UI 采样位置（<0 表示首次）
  double streamBaseSec = 0.0;   // 当前 ffmpeg 流的起点（-ss）
  double framesRead = 0.0;      // 当前流已读帧数（含被丢弃的追赶帧）
  int fps = 24;                 // 预览帧率
  std::int64_t sinceResetMs = 0; // 距当前流启动/上次重启的墙钟毫秒
  double elapsedMs = 0.0;        // 距上一次 UI 采样的墙钟毫秒（<=0 表示未知，退回旧判据）
  double framesProgressAgeMs = 0.0; // 距 framesRead 上次增长（或 UI 卡顿恢复）的墙钟毫秒
  bool playing = true;           // 暂停/播完时不按「落后」重启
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
  const double delta = std::fabs(in.posSec - in.lastUiPosSec);
  // Seek 大跳变：位置增量必须明显超过真实经过时间（UI 卡顿 0.5 s 时位置也会前进 0.5 s，不算 Seek）。
  const bool jumpedFar = delta > kBigJumpSec;
  const bool fasterThanClock = in.elapsedMs <= 0.0 || delta > in.elapsedMs * 0.001 * 1.6 + 0.25;
  d.bigJump = in.lastUiPosSec >= 0.0 && jumpedFar && fasterThanClock;
  d.beforeStream = in.posSec < in.streamBaseSec - kBeforeStreamMarginSec;
  // 首次 UI 采样就已明显落后：典型场景是 UI 线程被 GL 初始化/系统卡顿阻塞了十几秒，
  // timerCallback 尚未跑过而音频主时钟已前进（lastUiPosSec < 0）。此时直接重启一次到当前位置，
  // 比让 ffmpeg 从 0 逐帧丢 480 帧更快；但启动 6 s 内的正常开播延迟（音频时钟略快于视频首帧）
  // 不在此列，否则会把已正常工作的流白白重启一遍。
  const bool firstSampleBehind = in.lastUiPosSec < 0.0 &&
                                 in.sinceResetMs > kRestartGraceMs &&
                                 in.posSec > expected + kWayBehindSec;
  if (!in.playing) {
    d.wayBehindStream = false;
  } else if (in.framesRead <= 0.0) {
    // 首帧还没到：启动慢不等于卡死，给足 kFirstFrameGraceMs，不要每 6 s 杀一次。
    d.wayBehindStream = in.sinceResetMs > kFirstFrameGraceMs;
  } else if (firstSampleBehind) {
    d.wayBehindStream = true;
  } else {
    d.wayBehindStream = in.sinceResetMs > kRestartGraceMs && in.posSec > expected + kWayBehindSec &&
                        in.framesProgressAgeMs > static_cast<double>(kFrameStallMs);
  }
  d.restart = d.bigJump || d.beforeStream || d.wayBehindStream;
  d.restartStartSec = std::max(0.0, in.posSec - kSeekBackoffSec);
  return d;
}

}  // namespace lp::video