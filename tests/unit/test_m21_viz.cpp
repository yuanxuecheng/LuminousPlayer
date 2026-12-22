// M21 单测：可视化风格解析/循环 + 声波池 12 Hz 逐扬声器电平历史（纯算法，不依赖 JUCE/GL）
#include "VizHistoryModel.h"
#include "VizStyleModel.h"

#include "mini_test.h"

#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {

bool nearf(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }
bool neard(double a, double b, double eps = 1e-9) { return std::abs(a - b) <= eps; }

using Levels = std::array<float, luminous::render::kMaxSpeakers>;

} // namespace

TEST_CASE("M21 视图：LP_VIZ_STYLE 名称/数字解析与二态循环") {
  CHECK(lp::ui::parseVizStyleToken("volume") == std::optional<int>(0));
  CHECK(lp::ui::parseVizStyleToken("0") == std::optional<int>(0));
  CHECK(lp::ui::parseVizStyleToken(" MultiBall ") == std::optional<int>(0));
  CHECK(lp::ui::parseVizStyleToken("analysis") == std::optional<int>(1));
  CHECK(lp::ui::parseVizStyleToken(" FIELD ") == std::optional<int>(1));
  CHECK(lp::ui::parseVizStyleToken("1") == std::optional<int>(1));
  CHECK(!lp::ui::parseVizStyleToken("").has_value());
  CHECK(!lp::ui::parseVizStyleToken("unknown").has_value());
  // 已移除的旧三套风格不再接受
  CHECK(!lp::ui::parseVizStyleToken("wavepool").has_value());
  CHECK(!lp::ui::parseVizStyleToken("strings").has_value());
  CHECK(!lp::ui::parseVizStyleToken("aurora").has_value());
  CHECK(!lp::ui::parseVizStyleToken("2").has_value());
  CHECK(!lp::ui::parseVizStyleToken("3").has_value());

  CHECK(lp::ui::nextVizStyle(0) == 1);
  CHECK(lp::ui::nextVizStyle(1) == 0);
  CHECK(lp::ui::nextVizStyle(-1) == 0);
  CHECK(lp::ui::nextVizStyle(99) == 0);
}

TEST_CASE("M21 声波池历史：追加夹取/4ms 覆盖/4.5s 裁剪") {
  std::vector<lp::ui::VizHistoryEntry> history;
  Levels first{};
  first[0] = -0.5f;
  first[1] = 1.5f;
  first[2] = std::numeric_limits<float>::quiet_NaN();
  first[3] = 0.4f;
  lp::ui::appendVizSpeakerHistory(history, 1.0, first);
  CHECK(history.size() == 1);
  CHECK(nearf(history.back().level[0], 0.0f));
  CHECK(nearf(history.back().level[1], 1.0f));
  CHECK(nearf(history.back().level[2], 0.0f));
  CHECK(nearf(history.back().level[3], 0.4f));

  // 距上一条 < 4 ms：覆盖最后一条而不是新增
  Levels second{};
  second[0] = 0.8f;
  lp::ui::appendVizSpeakerHistory(history, 1.002, second);
  CHECK(history.size() == 1);
  CHECK(neard(history.front().t, 1.002));
  CHECK(nearf(history.front().level[0], 0.8f));

  // >= 4 ms：新增
  Levels third{};
  third[0] = 0.2f;
  lp::ui::appendVizSpeakerHistory(history, 1.01, third);
  CHECK(history.size() == 2);
  CHECK(nearf(history.back().level[0], 0.2f));

  // 超过 4.5 s 的旧样本被裁剪（至少保留 2 条供插值）：5.7-4.5=1.2，仅保留 1.01 与 5.7
  lp::ui::appendVizSpeakerHistory(history, 5.7, third);
  CHECK(history.size() == 2);
  CHECK(history.front().t >= 1.01);
  CHECK(neard(history.back().t, 5.7));
}

TEST_CASE("M21 声波池历史：32 点线性重采样、前沿归零与最新值保持") {
  std::vector<lp::ui::VizHistoryEntry> history;
  Levels a{};
  a[0] = 0.0f;
  a[15] = 1.0f;
  Levels b{};
  b[0] = 0.5f;
  b[15] = 0.0f;
  Levels c{};
  c[0] = 1.0f;
  c[15] = 0.25f;
  lp::ui::appendVizSpeakerHistory(history, 0.0, a);
  lp::ui::appendVizSpeakerHistory(history, 0.5, b);
  lp::ui::appendVizSpeakerHistory(history, 1.0, c);

  luminous::render::VolumeParams params;
  lp::ui::fillVizSpeakerHistory(history, 1.0, params);
  CHECK(nearf(params.historyWindowSec, 31.0f / 12.0f));
  // 最旧样本（k=0，target = 1.0 - 31/12 < 0）→ 0
  CHECK(nearf(params.speakerHistory[0][0], 0.0f));
  // k=18，target = 1.0 - 13/12 < 0 → 0
  CHECK(nearf(params.speakerHistory[0][18], 0.0f));
  // k=25，target = 0.5 → 精确命中中间样本
  CHECK(nearf(params.speakerHistory[0][25], 0.5f));
  CHECK(nearf(params.speakerHistory[15][25], 0.0f));
  // k=30，target = 11/12 ≈ 0.9167 → 0.5..1.0 的 5/6 处
  CHECK(nearf(params.speakerHistory[0][30], 0.5f + 0.5f * (5.0f / 6.0f)));
  CHECK(nearf(params.speakerHistory[15][30], 0.0f + 0.25f * (5.0f / 6.0f)));
  // 最新样本 k=31 → t=1.0
  CHECK(nearf(params.speakerHistory[0][31], 1.0f));
  CHECK(nearf(params.speakerHistory[15][31], 0.25f));

  // 查询时间晚于最新样本：尾段保持最新值
  luminous::render::VolumeParams later;
  lp::ui::fillVizSpeakerHistory(history, 1.1, later);
  CHECK(nearf(later.speakerHistory[0][31], 1.0f));
  CHECK(nearf(later.speakerHistory[0][30], 1.0f));
  // k=29 target = 1.1 - 2/12 = 0.9333 → 0.5 + 0.5*(0.4333/0.5)
  CHECK(nearf(later.speakerHistory[0][29], 0.5f + 0.5f * (0.433333f / 0.5f)));

  // 空历史：全部为 0
  std::vector<lp::ui::VizHistoryEntry> empty;
  luminous::render::VolumeParams zeros;
  zeros.speakerHistory[0].fill(0.77f);
  lp::ui::fillVizSpeakerHistory(empty, 3.0, zeros);
  CHECK(nearf(zeros.speakerHistory[0][0], 0.0f));
  CHECK(nearf(zeros.speakerHistory[0][31], 0.0f));
}