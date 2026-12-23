// LP-JOC 解码器契约单测：仅 7.1.4 目标可进入自研渲染；诊断标记为内置 LP-JOC。
#include "lp/lpjoc_cache_decoder.h"

#include "ic/layout.h"

#include "mini_test.h"

#include <string>

namespace {

ic::MediaInfo fakeInfo() {
  ic::MediaInfo info;
  info.path = "dummy.mkv";
  info.formatName = "matroska";
  info.durationSec = 30.0;
  return info;
}

ic::TrackInfo fakeTrack() {
  ic::TrackInfo t;
  t.index = 0;
  t.streamIndex = 0;
  t.sampleRate = 48000;
  t.channels = 12;
  return t;
}

}  // namespace

TEST_CASE("LP-JOC 解码器：仅接受 7.1.4 目标，其他输出布局明确拒绝") {
  lp::LpJocCacheDecoder dec;
  const bool ok = dec.open(fakeInfo(), fakeTrack(), ic::makeBuiltinLayout("5.1"));
  CHECK(!ok);
  CHECK(dec.lastError().find("7.1.4") != std::string::npos);
}

TEST_CASE("LP-JOC 解码器：诊断如实标记内置渲染器与默认模式") {
  lp::LpJocCacheDecoder dec;
  auto dg = dec.diagnostics();
  REQUIRE(dg != nullptr);
  std::lock_guard<std::mutex> lk(dg->m);
  CHECK_EQ(dg->renderer, std::string("LP-JOC (built-in)"));
  CHECK_EQ(dg->renderMode, std::string("lpjoc"));
  CHECK(!dg->fromCache);
}