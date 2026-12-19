// M6 单测：视频预览同步策略（大跳变/落后重启 + 启动宽限期防止重启活锁）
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
  in.framesRead = 120; // 10.0 s @12 fps
  in.sinceResetMs = 10000;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.beforeStream);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：Seek 大跳变触发重启并回退 50 ms") {
  SyncInput in;
  in.posSec = 47.381;
  in.lastUiPosSec = 3.540;
  in.streamBaseSec = 0.0;
  in.framesRead = 43; // 3.58 s
  in.sinceResetMs = 4689;
  const SyncDecision d = decideRestart(in);
  CHECK(d.bigJump);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 47.331));
}

TEST_CASE("M6 视频同步：重启宽限期内不因首帧未到而反复重启（防活锁）") {
  SyncInput in;
  in.posSec = 48.60;
  in.lastUiPosSec = 48.56;
  in.streamBaseSec = 47.391;
  in.framesRead = 0; // ffmpeg 启动中，首帧尚未到达
  in.sinceResetMs = 1200;
  const SyncDecision d = decideRestart(in);
  CHECK(!d.bigJump);
  CHECK(!d.beforeStream);
  CHECK(!d.wayBehindStream);
  CHECK(!d.restart);
}

TEST_CASE("M6 视频同步：宽限期后仍无帧且落后 >1.2 s 才重启") {
  SyncInput in;
  in.posSec = 50.00;
  in.lastUiPosSec = 49.96;
  in.streamBaseSec = 47.391;
  in.framesRead = 0;
  in.sinceResetMs = 2600;
  const SyncDecision d = decideRestart(in);
  CHECK(d.wayBehindStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 49.95));
}

TEST_CASE("M6 视频同步：音频跳回视频流起点之前触发重启") {
  SyncInput in;
  in.posSec = 20.0;
  in.lastUiPosSec = 20.04;
  in.streamBaseSec = 47.0;
  in.framesRead = 60;
  in.sinceResetMs = 5000;
  const SyncDecision d = decideRestart(in);
  CHECK(d.beforeStream);
  CHECK(d.restart);
  CHECK(near(d.restartStartSec, 19.95));
}

TEST_CASE("M6 视频同步：起点附近不回退为负数") {
  SyncInput in;
  in.posSec = 0.01;
  in.lastUiPosSec = 39.0;
  in.streamBaseSec = 0.0;
  in.framesRead = 468;
  const SyncDecision d = decideRestart(in);
  CHECK(d.bigJump);
  CHECK(near(d.restartStartSec, 0.0));
}