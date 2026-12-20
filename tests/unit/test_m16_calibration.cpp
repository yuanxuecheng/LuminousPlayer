// M16 单测：A05 回环延迟校准纯算法（扫频生成 / 互相关检测 / 时间戳映射）
#include "CalibrationModel.h"

#include "mini_test.h"

#include <cmath>
#include <vector>

namespace {

double interp(const std::vector<float>& x, double pos) {
  if (pos <= 0.0) return x.empty() ? 0.0 : x.front();
  const size_t i = static_cast<size_t>(pos);
  if (i + 1 >= x.size()) return x.empty() ? 0.0 : x.back();
  const double f = pos - static_cast<double>(i);
  return x[i] * (1.0 - f) + x[i + 1] * f;
}

} // namespace

TEST_CASE("M16 回环校准：扫频长度/幅值/首尾淡入淡出") {
  lp::calib::ChirpSpec spec;
  const auto c = lp::calib::makeChirp(48000.0, spec, 0.3f);
  CHECK(c.size() == 7200);
  CHECK(std::abs(c.front()) < 1e-4f);
  CHECK(std::abs(c.back()) < 1e-4f);
  float peak = 0.0f;
  for (float v : c) peak = std::max(peak, std::abs(v));
  CHECK(peak <= 0.31f);
  CHECK(peak > 0.2f);
  CHECK(lp::calib::makeChirp(0.0, spec).empty());
  CHECK(lp::calib::makeChirp(48000.0, lp::calib::ChirpSpec{0.0, 800, 3200, 0.01}).empty());
}

TEST_CASE("M16 回环校准：含噪声与重采样的延迟扫频可被检测") {
  // 输出 48 kHz 生成扫频，模拟设备重采样到 44.1 kHz 采集，起始延迟 0.213 s，加入衰减与确定性噪声
  lp::calib::ChirpSpec spec;
  const auto out = lp::calib::makeChirp(48000.0, spec, 1.0f);
  const double capSr = 44100.0;
  const double delaySec = 0.213;
  const size_t onset = static_cast<size_t>(delaySec * capSr);
  std::vector<float> cap(static_cast<size_t>(1.2 * capSr), 0.0f);
  uint32_t seed = 0x12345678u;
  for (size_t i = 0; i < cap.size(); ++i) {
    // xorshift 确定性噪声，幅度约 -38 dBFS
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    const float noise = (static_cast<float>(seed & 0xFFFFu) / 32768.0f - 1.0f) * 0.012f;
    cap[i] = noise + 0.035f; // 直流偏置也应被去除
  }
  for (size_t k = onset; k < cap.size(); ++k) {
    // 采集网格上的第 k 个样本对应输出时间 t=(k-onset)/capSr，换算成 48 kHz 输出样本位置
    const double outPos = static_cast<double>(k - onset) * 48000.0 / capSr;
    if (outPos >= static_cast<double>(out.size())) break;
    cap[k] += static_cast<float>(0.32 * interp(out, outPos));
  }
  const auto det = lp::calib::detectChirpOnset(cap, capSr, spec, 4, 0.22f);
  CHECK(det.found);
  CHECK(det.score > 0.45f);
  CHECK(std::abs(det.onsetSample - static_cast<double>(onset)) <= 6.0);
}

TEST_CASE("M16 回环校准：无扫频的静音与噪声不误判") {
  lp::calib::ChirpSpec spec;
  const double sr = 48000.0;
  std::vector<float> silence(static_cast<size_t>(1.0 * sr), 0.0f);
  const auto d0 = lp::calib::detectChirpOnset(silence, sr, spec);
  CHECK(!d0.found);

  std::vector<float> noise(static_cast<size_t>(1.0 * sr), 0.0f);
  uint32_t seed = 0xCAFEBABEu;
  for (auto& v : noise) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    v = static_cast<float>(seed & 0xFFFFu) / 32768.0f - 1.0f;
  }
  const auto d1 = lp::calib::detectChirpOnset(noise, sr, spec);
  CHECK(!d1.found);
  CHECK(d1.score < 0.22f);
  CHECK(lp::calib::detectChirpOnset({}, sr, spec).found == false);
}

TEST_CASE("M16 回环校准：输入块时间戳映射到样本采集时刻并换算延迟") {
  // 两个 512@48k 的输入块；第 2 块结束时间 10.021333 s，其内第 256 个样本的采集时刻 = 10.016 s
  std::vector<lp::calib::TimingBlock> blocks = {{0, 512, 10.0106666667}, {512, 512, 10.0213333333}};
  const double onset = 512.0 + 256.0;
  const double arrival = lp::calib::arrivalTimeSec(onset, 48000.0, blocks);
  CHECK(std::abs(arrival - 10.016) < 1e-6);
  const double ms = lp::calib::computeLoopbackDelayMs(10.0, onset, 48000.0, blocks);
  CHECK(std::abs(ms - 16.0) < 1e-3);
  // 首样本位于第 1 块起点之前：按第 1 块开头偏移计算（时间 = 10.0 s）
  CHECK(std::abs(lp::calib::arrivalTimeSec(0.0, 48000.0, blocks) - 10.0) < 1e-6);
  // 输出发声时刻略晚于采集到扫频 0.5 ms：轻负值夹到 0；非法/超范围返回 -1
  CHECK(std::abs(lp::calib::computeLoopbackDelayMs(10.0165, onset, 48000.0, blocks)) < 1e-9);
  CHECK(lp::calib::computeLoopbackDelayMs(0.0, onset, 48000.0, blocks) < 0.0);
  CHECK(lp::calib::computeLoopbackDelayMs(10.0, -1.0, 48000.0, blocks) < 0.0);
  CHECK(lp::calib::computeLoopbackDelayMs(10.0, onset, 0.0, blocks) < 0.0);
}