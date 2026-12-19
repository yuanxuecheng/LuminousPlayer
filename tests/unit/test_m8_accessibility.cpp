// M8 单测：声场一句话摘要（VoiceOver / 可视化文字摘要纯函数）
#include "SpatialSummary.h"

#include "mini_test.h"

#include <string>

namespace {

std::string summaryOf(float ex, float ey, float ez, float d, bool playing = true, bool ended = false,
                      bool hasSession = true) {
  lp::ui::SpatialSummaryInput in;
  in.hasSession = hasSession;
  in.playing = playing;
  in.ended = ended;
  in.energy[0] = ex;
  in.energy[1] = ey;
  in.energy[2] = ez;
  in.diffuseness = d;
  return lp::ui::buildSpatialSummaryUtf8(in);
}

bool contains(const std::string& s, const char* needle) { return s.find(needle) != std::string::npos; }

} // namespace

TEST_CASE("M8 声场摘要：PRD 示例「能量集中在左前方，扩散度 0.42」") {
  const std::string s = summaryOf(-0.7f, 1.0f, 0.0f, 0.42f);
  CHECK(contains(s, "能量集中在左前方"));
  CHECK(contains(s, "扩散度 0.42"));
}

TEST_CASE("M8 声场摘要：无会话时给出中性占位提示") {
  const std::string s = summaryOf(0.0f, 0.0f, 0.0f, 0.0f, false, false, false);
  CHECK(contains(s, "打开文件后"));
}

TEST_CASE("M8 声场摘要：左右、后方与上方方向映射") {
  CHECK(contains(summaryOf(0.7f, 0.7f, 0.0f, 0.2f), "右前方"));
  CHECK(contains(summaryOf(0.0f, -1.0f, 0.0f, 0.2f), "正后方"));
  CHECK(contains(summaryOf(-1.0f, 0.0f, 0.0f, 0.2f), "左侧"));
  CHECK(contains(summaryOf(-0.6f, 0.6f, 0.9f, 0.2f), "左前上方"));
  CHECK(contains(summaryOf(0.0f, 0.0f, 1.0f, 0.2f), "正上方"));
}

TEST_CASE("M8 声场摘要：扩散阈值区分集中/偏向/均匀") {
  CHECK(contains(summaryOf(0.0f, 1.0f, 0.0f, 0.59f), "能量集中"));
  CHECK(contains(summaryOf(0.0f, 1.0f, 0.0f, 0.60f), "声场能量偏向正前方"));
  CHECK(contains(summaryOf(0.0f, 1.0f, 0.0f, 0.85f), "声场能量分布较均匀"));
}

TEST_CASE("M8 声场摘要：静音、暂停与播放完毕状态") {
  CHECK(contains(summaryOf(0.0f, 0.0f, 0.0f, 0.0f), "几乎没有声场能量"));
  CHECK(contains(summaryOf(-0.7f, 1.0f, 0.0f, 0.42f, false, false), "已暂停 · "));
  CHECK(contains(summaryOf(-0.7f, 1.0f, 0.0f, 0.42f, false, true), "播放完毕 · "));
}