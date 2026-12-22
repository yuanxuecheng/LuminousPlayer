// M6/M20 单测：视频预览同步策略（大跳变/落后重启 + 启动宽限期防止重启活锁）
#include "VideoSyncPolicy.h"

#include "mini_test.h"

#include <cmath>

using namespace lp::video;

namespace {

bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

}  // namespace

TEST_CASE("M6 视频同步：正常跟随时不重启") {
  SyncInput in;
  in.posSec = 10.05;
  in.lastUiPosSec = 10.00;
  in.streamBaseSec = 0.0;
  in.framesRead = 240; // 10.0 s @24 fps
  in.sinceResetMs = 10000;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.beforeStream);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：Seek 大跳变触发重启并回退 30 ms") {
  SyncInput in;
  in.posSec = 47.381;
  in.lastUiPosSec = 3.540;
  in.streamBaseSec = 0.0;
  in.framesRead = 86; // 3.58 s @24 fps
  in.sinceResetMs = 4689;
  const SyncDecision d = decideRestart(in);
  CHECK(d.bigJump);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 47.351));
}

TEST_CASE("M6 视频同步：重启宽限期内不因首帧未到而反复重启（防活锁）") {
  SyncInput in;
  in.posSec = 48.60;
  in.lastUiPosSec = 48.56;
  in.streamBaseSec = 47.371;
  in.framesRead = 0; // ffmpeg 启动中，首帧尚未到达
  in.sinceResetMs = 1200;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.beforeStream);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：首帧慢启动给足 30 秒宽限，不在 6 秒时误杀") {
  SyncInput in;
  in.posSec = 50.00;
  in.lastUiPosSec = 49.96;
  in.streamBaseSec = 47.371;
  in.framesRead = 0;
  in.sinceResetMs = 2600; // 旧 2 s 宽限期会在这里误杀（首帧尚未到达）
  SyncDecision d = decideRestart(in);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
  in.sinceResetMs = 6500; // 旧 6 s 宽限期会在满载机器上把仍在启动的 ffmpeg 杀掉
  d = decideRestart(in);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
  in.sinceResetMs = 29900;
  d = decideRestart(in);
  CHECK(!d.restart);
  in.sinceResetMs = 30100; // 30 s 仍无首帧才重启
  d = decideRestart(in);
  CHECK(d.wayBehindStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 49.97));
}

TEST_CASE("M6 视频同步：首次 UI 采样就落后（UI 被 GL 初始化阻塞）重启到当前位置") {
  SyncInput in;
  in.posSec = 20.224;
  in.lastUiPosSec = -1.0; // UI 还没跑过 timerCallback
  in.streamBaseSec = 0.0;
  in.framesRead = 3;
  in.sinceResetMs = 22947;
  in.framesProgressAgeMs = 6000;
  const SyncDecision d = decideRestart(in);
  CHECK(d.wayBehindStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 20.194));
  // 启动 6 s 内正常开播（ffmpeg 已出 3 帧，只是音频时钟领先 2.7 s）不能误重启
  in.posSec = 2.688;
  in.framesRead = 3;
  in.sinceResetMs = 4473;
  in.framesProgressAgeMs = 0;
  const SyncDecision early = decideRestart(in);
  CHECK(!early.wayBehindStream);
  CHECK(!early.restart);
}

TEST_CASE("M6 视频同步：已出帧后只有持续无帧进度且落后 >1.5 s 才重启") {
  SyncInput in;
  in.posSec = 2.60;
  in.lastUiPosSec = 2.57;
  in.streamBaseSec = 0.0;
  in.framesRead = 24; // 只解到 1.0 s
  in.sinceResetMs = 13000; // 超过 6 s 启动宽限期
  in.framesProgressAgeMs = 13000; // 超过 12 s 没有任何新帧
  SyncDecision d = decideRestart(in);
  CHECK(d.wayBehindStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 2.57));
  // 还在宽限期内，不重启
  in.sinceResetMs = 4800;
  in.framesProgressAgeMs = 4800;
  d = decideRestart(in);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
  // framesRead 仍在增长（丢帧追赶中）：即使落后也不杀正在追赶的流
  in.sinceResetMs = 13000;
  in.framesProgressAgeMs = 500;
  d = decideRestart(in);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：暂停/播完状态不按落后重启（防止 ENDED 后空转）") {
  SyncInput in;
  in.posSec = 110.88;
  in.lastUiPosSec = 110.85;
  in.streamBaseSec = 0.0;
  in.framesRead = 240;
  in.sinceResetMs = 20000;
  in.framesProgressAgeMs = 20000;
  in.playing = false;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.beforeStream);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：UI 卡顿 0.5 s 造成的位置前进不算 Seek") {
  SyncInput in;
  in.posSec = 12.50;
  in.lastUiPosSec = 12.00; // 差 0.5 s > 0.40，但墙钟也过了 500 ms
  in.elapsedMs = 500.0;
  in.streamBaseSec = 0.0;
  in.framesRead = 300;
  in.sinceResetMs = 13000;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：真实 Seek（33 ms 内跳 1 s）仍触发重启") {
  SyncInput in;
  in.posSec = 31.00;
  in.lastUiPosSec = 30.00;
  in.elapsedMs = 33.0;
  in.streamBaseSec = 0.0;
  in.framesRead = 720;
  in.sinceResetMs = 30000;
  const SyncDecision d = decideRestart(in);
  CHECK(d.bigJump);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 30.97));
}

TEST_CASE("M6 视频同步：音频跳回视频流起点之前触发重启") {
  SyncInput in;
  in.posSec = 20.0;
  in.lastUiPosSec = 20.04;
  in.streamBaseSec = 47.0;
  in.framesRead = 120;
  in.sinceResetMs = 5000;
  const SyncDecision d = decideRestart(in);
  CHECK(d.beforeStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 19.97));
}

TEST_CASE("M6 视频同步：起点附近不回退为负数") {
  SyncInput in;
  in.posSec = 0.01;
  in.lastUiPosSec = 39.0;
  in.streamBaseSec = 0.0;
  in.framesRead = 936;
  in.sinceResetMs = 5000;
  const SyncDecision d = decideRestart(in);
  CHECK(d.bigJump);
  CHECK(near(d.restartStartSec, 0.0));
}

TEST_CASE("M6 视频同步：轻微抖动（<0.40 s）不触发重启") {
  SyncInput in;
  in.posSec = 30.25;
  in.lastUiPosSec = 30.00;
  in.streamBaseSec = 20.0;
  in.framesRead = 246; // 10.25 s
  in.sinceResetMs = 5000;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.restart);
}