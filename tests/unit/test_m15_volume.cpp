// M15 单测：A02 主音量纯函数（夹取 / 步进 / 静音有效增益 / 滑杆映射 / 百分比）
#include "VolumeModel.h"

#include "mini_test.h"

#include <cmath>
#include <limits>

namespace {

bool near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }

} // namespace

TEST_CASE("M15 主音量：夹取非法与越界值") {
  CHECK(near(lp::ui::clampVolume(-0.5f), 0.0f));
  CHECK(near(lp::ui::clampVolume(1.8f), 1.0f));
  CHECK(near(lp::ui::clampVolume(0.42f), 0.42f));
  CHECK(near(lp::ui::clampVolume(std::numeric_limits<float>::quiet_NaN()), 1.0f));
}

TEST_CASE("M15 主音量：静音有效增益为零，否则等于夹取后的音量") {
  CHECK(near(lp::ui::effectiveMasterGain(0.7f, false), 0.7f));
  CHECK(near(lp::ui::effectiveMasterGain(0.7f, true), 0.0f));
  CHECK(near(lp::ui::effectiveMasterGain(-1.0f, false), 0.0f));
  CHECK(near(lp::ui::effectiveMasterGain(2.0f, false), 1.0f));
}

TEST_CASE("M15 主音量：上下键按 5% 步进并夹在 0..100%") {
  CHECK(near(lp::ui::stepVolume(0.97f, 0.05f), 1.0f));
  CHECK(near(lp::ui::stepVolume(0.03f, -0.05f), 0.0f));
  CHECK(near(lp::ui::stepVolume(0.50f, 0.05f), 0.55f));
  CHECK(near(lp::ui::stepVolume(0.50f, -0.05f), 0.45f));
  CHECK(near(lp::ui::stepVolume(0.33f, 0.0f), 0.33f));
}

TEST_CASE("M15 主音量：滑杆位置映射与百分比显示") {
  CHECK(near(lp::ui::sliderOffsetToVolume(-10.0f, 120.0f), 0.0f));
  CHECK(near(lp::ui::sliderOffsetToVolume(0.0f, 120.0f), 0.0f));
  CHECK(near(lp::ui::sliderOffsetToVolume(60.0f, 120.0f), 0.5f));
  CHECK(near(lp::ui::sliderOffsetToVolume(200.0f, 120.0f), 1.0f));
  CHECK(near(lp::ui::sliderOffsetToVolume(30.0f, 0.0f), 0.0f));
  CHECK(lp::ui::volumePercent(0.0f) == 0);
  CHECK(lp::ui::volumePercent(0.4f) == 40);
  CHECK(lp::ui::volumePercent(0.999f) == 100);
  CHECK(lp::ui::volumePercent(-0.2f) == 0);
}