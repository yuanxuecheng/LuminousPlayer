// M5 单测：ISA MeterFrame → Luminous VolumeParams 的视觉编码映射（PRD §6.8.3 / §6.9）
#include "VizIsaMapper.h"

#include "ic/meter_frame.h"
#include "mini_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using namespace lp;

namespace {

ic::MeterFrame makeFrame12() {
  ic::MeterFrame m;
  m.resizeChannels(12);
  for (auto& v : m.rmsDb) v = -std::numeric_limits<float>::infinity();
  for (auto& v : m.peakDb) v = -std::numeric_limits<float>::infinity();
  for (auto& v : m.truePeakDb) v = -std::numeric_limits<float>::infinity();
  return m;
}

std::array<int, luminous::render::kMaxSpeakers> slots714() {
  std::array<int, luminous::render::kMaxSpeakers> s{};
  s.fill(-1);
  s[0] = 0;  // L
  s[1] = 1;  // R
  s[2] = 2;  // C
  s[3] = 4;  // Ls
  s[4] = 5;  // Rs
  s[5] = 6;  // Lb
  s[6] = 7;  // Rb
  s[7] = 8;  // Ltf
  s[8] = 9;  // Rtf
  s[9] = 10; // Ltr
  s[10] = 11; // Rtr
  return s;
}

}  // namespace

TEST_CASE("M5 ISA→可视：声道名到 12 槽位映射") {
  CHECK(isaSlotForVizChannel("M+030") == 0);
  CHECK(isaSlotForVizChannel("M-030") == 1);
  CHECK(isaSlotForVizChannel("M+000") == 2);
  CHECK(isaSlotForVizChannel("LFE1") == 3);
  CHECK(isaSlotForVizChannel("M+150") == 6);
  CHECK(isaSlotForVizChannel("U+045") == 8);
  CHECK(isaSlotForVizChannel("U-045") == 9);
  CHECK(isaSlotForVizChannel("U-135") == 11);
  CHECK(isaSlotForVizChannel("unknown") == -1);
}

TEST_CASE("M5 ISA→可视：空帧不覆盖参数") {
  ic::MeterFrame empty;
  luminous::render::VolumeParams p;
  p.posA = {1.0f, 2.0f, 3.0f};
  p.energyA = 0.42f;
  p.diffusion = 0.55f;
  auto slots = slots714();
  const IsaVizStats st = applyIsaViz(empty, slots, p);
  CHECK(!st.valid);
  CHECK(std::fabs(p.posA.x - 1.0f) < 1e-6f);
  CHECK(std::fabs(p.energyA - 0.42f) < 1e-6f);
  CHECK(std::fabs(p.diffusion - 0.55f) < 1e-6f);
}

TEST_CASE("M5 ISA→可视：E 方向 / P 亮度 / 扩散度 / 槽位电平 / 最小相关") {
  ic::MeterFrame m = makeFrame12();
  m.rmsDb[0] = -20.0f;  // L
  m.rmsDb[1] = -20.0f;  // R
  m.rmsDb[2] = -20.0f;  // C
  m.rmsDb[3] = -6.0f;   // LFE 不计入 P，但驱动 lfeEnergy
  m.rmsDb[8] = -30.0f;  // Ltf
  // 能量重心 E = {0.00, 0.03, 0.00} 核心空间：x 右 0 / y 前 1 / z 上 0
  m.energy[0] = 0.00f;
  m.energy[1] = 0.03f;
  m.energy[2] = 0.00f;
  m.diffuseness = 0.37f;
  // 相关矩阵：L-R 同相 0.9；L-C 反相 -0.65（有信号通道对中的最小值）
  m.corr[static_cast<size_t>(ic::MeterFrame::corrIndex(0, 1, 12))] = 0.9f;
  m.corr[static_cast<size_t>(ic::MeterFrame::corrIndex(0, 2, 12))] = -0.65f;
  m.corr[static_cast<size_t>(ic::MeterFrame::corrIndex(1, 2, 12))] = 0.2f;

  luminous::render::VolumeParams p;
  p.speakerCount = 11;
  auto slots = slots714();
  const IsaVizStats st = applyIsaViz(m, slots, p);

  CHECK(st.valid);
  CHECK(st.activeSpeakerCount == 4);  // L R C Ltf（LFE 不算方向通道）
  // P = 3×10^(-2) + 10^(-3) = 0.031；10log10(0.031) ≈ -15.086 dB → 0.7486
  const float expectedP = 3.0f * 0.01f + 0.001f;
  CHECK(std::fabs(st.totalPower - expectedP) < 1e-5f);
  const float pDb = 10.0f * std::log10(expectedP);
  const float expectedE01 = std::clamp((pDb + 60.0f) / 60.0f, 0.0f, 1.0f);
  CHECK(std::fabs(p.energyA - expectedE01) < 1e-5f);
  CHECK(std::fabs(p.energyA - 0.7486f) < 0.003f);
  CHECK(std::fabs(p.diffusion - 0.37f) < 1e-6f);

  // E 指向正前（核心 +Y 1.35m）→ GL 空间 (0, 0, 1.35)
  CHECK(std::fabs(p.posA.x) < 1e-5f);
  CHECK(std::fabs(p.posA.y) < 1e-5f);
  CHECK(std::fabs(p.posA.z - 1.35f) < 1e-4f);

  // -20 dBFS → (-20+60)/60 = 0.6667；-6 dBFS → 0.9；-30 dBFS → 0.5
  CHECK(std::fabs(p.speakerEnergy[0] - (40.0f / 60.0f)) < 1e-5f);
  CHECK(std::fabs(p.speakerEnergy[1] - (40.0f / 60.0f)) < 1e-5f);
  CHECK(std::fabs(p.speakerEnergy[2] - (40.0f / 60.0f)) < 1e-5f);
  CHECK(std::fabs(p.speakerEnergy[3] - 0.0f) < 1e-6f);  // Ls 未发声
  CHECK(std::fabs(p.speakerEnergy[7] - 0.5f) < 1e-4f);  // Ltf 槽位 8 → speaker 7
  CHECK(std::fabs(p.lfeEnergy - 0.9f) < 1e-5f);
  CHECK(std::fabs(p.correlation - (-0.65f)) < 1e-5f);
}

TEST_CASE("M5 ISA→可视：静音帧清零，相关系数中性") {
  ic::MeterFrame m = makeFrame12();
  luminous::render::VolumeParams p;
  p.speakerCount = 11;
  auto slots = slots714();
  const IsaVizStats st = applyIsaViz(m, slots, p);
  CHECK(st.valid);
  CHECK(st.energy01 == 0.0f);
  CHECK(st.totalPower == 0.0f);
  CHECK(p.energyA == 0.0f);
  CHECK(p.posA.x == 0.0f && p.posA.y == 0.0f && p.posA.z == 0.0f);
  CHECK(p.lfeEnergy == 0.0f);
  CHECK(p.correlation == 0.0f);
  CHECK(p.speakerEnergy[0] == 0.0f);
}