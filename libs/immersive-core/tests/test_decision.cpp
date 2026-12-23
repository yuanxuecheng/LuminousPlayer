// 引擎自动决策矩阵 R1–R9 表驱动测试（PRD §4.2）
#include "ic/decision.h"
#include "mini_test.h"

using namespace ic;

namespace {
DecisionInput base() {
  DecisionInput in;
  in.container = Container::Mp4;
  in.acodec = Codec::Eac3;
  in.deviceChannels = 12;
  in.osMajor = 14;
  in.osMinor = 2;
  in.jocRendererAvailable = true;
  in.durationSec = 120.0;
  return in;
}
} // namespace

TEST_CASE("decision / R1 强制 A") {
  auto in = base();
  in.userPreference = EnginePreference::Immersive;
  in.hasJOC = true;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 1);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.reasonKey == "engine.reason.forcedA");
  CHECK(reasonTextZh(d.reasonKey) == "已按你的设置强制使用 Engine A");
}

TEST_CASE("decision / R1 强制 B（MKV 给告警）") {
  auto in = base();
  in.userPreference = EnginePreference::System;
  in.container = Container::Mkv;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 1);
  CHECK(d.recommended == EngineId::B);
  CHECK(d.reasonKey == "engine.reason.forcedB");
  bool hasWarn = false;
  for (const auto& w : d.warnings) hasWarn = hasWarn || (w == "E_ENGINE_B_MKV");
  CHECK(hasWarn);
}

TEST_CASE("decision / R2 MKV + TrueHD → A") {
  auto in = base();
  in.container = Container::Mkv;
  in.acodec = Codec::TrueHd;
  in.hasJOC = true; // R2 优先于 R4
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 2);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.reasonKey == "engine.reason.truehd_mkv");
}

TEST_CASE("decision / R3 hasMAT → A + 仅 bed 告警") {
  auto in = base();
  in.acodec = Codec::TrueHd;
  in.hasMAT = true;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 3);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.reasonKey == "engine.reason.mat_bed");
  CHECK(!d.warnings.empty() && d.warnings[0] == "E_MAT_UNSUPPORTED");
}

TEST_CASE("decision / R4 JOC 且渲染器可用 → A") {
  auto in = base();
  in.hasJOC = true;
  in.jocRendererAvailable = true;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 4);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.reasonKey == "engine.reason.joc");
  CHECK(d.warnings.empty());
}

TEST_CASE("decision / R5 JOC 但渲染器不可用 → MP4 走 B") {
  auto in = base();
  in.hasJOC = true;
  in.jocRendererAvailable = false;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 5);
  CHECK(d.recommended == EngineId::B);
  CHECK(d.reasonKey == "engine.reason.joc_renderer_missing");
  CHECK(d.warnings.size() == 1 && d.warnings[0] == "E_JOC_UNSUPPORTED");
}

TEST_CASE("decision / R5 MKV+JOC 且渲染器不可用 → 保留 A 并告警") {
  auto in = base();
  in.container = Container::Mkv;
  in.hasJOC = true;
  in.jocRendererAvailable = false;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 5);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.warnings.size() == 2);
}

TEST_CASE("decision / R6 设备不足 6 通道 → B") {
  auto in = base();
  in.deviceChannels = 2;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 6);
  CHECK(d.recommended == EngineId::B);
  CHECK(d.reasonKey == "engine.reason.low_channels");
}

TEST_CASE("decision / R6 MKV 无法走 B → 保持 A") {
  auto in = base();
  in.container = Container::Mkv;
  in.acodec = Codec::Eac3;
  in.deviceChannels = 2;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 6);
  CHECK(d.recommended == EngineId::A);
}

TEST_CASE("decision / R7 macOS < 14.2 → B 关闭 Tap") {
  auto in = base();
  in.osMajor = 14;
  in.osMinor = 1;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 7);
  CHECK(d.recommended == EngineId::B);
  CHECK(d.reasonKey == "engine.reason.legacy_os");
  CHECK(isProcessTapSupported(14, 1) == false);
  CHECK(isProcessTapSupported(14, 2) == true);
  CHECK(isProcessTapSupported(15, 0) == true);
}

TEST_CASE("decision / R8 短片段且无 Atmos → B") {
  auto in = base();
  in.durationSec = 12.5;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 8);
  CHECK(d.recommended == EngineId::B);
  CHECK(d.reasonKey == "engine.reason.short_clip");
}

TEST_CASE("decision / R8 边界：30 s 不命中") {
  auto in = base();
  in.durationSec = 30.0;
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 9);
  CHECK(d.recommended == EngineId::A);
}

TEST_CASE("decision / R9 默认 A") {
  auto in = base();
  const Decision d = decideEngine(in);
  CHECK(d.ruleId == 9);
  CHECK(d.recommended == EngineId::A);
  CHECK(d.reasonKey == "engine.reason.default");
  CHECK(reasonTextZh(d.reasonKey) == "默认走可分析链路");
}

TEST_CASE("decision / 容器能力表：仅 MP4/MOV 支持 B") {
  CHECK(containerSupportsSystemEngine(Container::Mp4));
  CHECK(containerSupportsSystemEngine(Container::Mov));
  CHECK(!containerSupportsSystemEngine(Container::Mkv));
  CHECK(!containerSupportsSystemEngine(Container::Wav));
  CHECK(!containerSupportsSystemEngine(Container::Adm));
  CHECK(!containerSupportsSystemEngine(Container::Unknown));
}

TEST_CASE("decision / 未知理由文案回退为 key 本身") {
  CHECK(reasonTextZh("unknown.key") == "unknown.key");
}