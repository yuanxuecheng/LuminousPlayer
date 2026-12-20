#pragma once
// M16 A05 声学回环延迟校准：纯算法部分（无 JUCE / 无平台依赖，可在单元测试中独立验证）
//
// 方法：输出端播放一段已知的线性扫频（chirp），同时采集回环输入；对采集信号与模板做归一化互相关，
// 找到模板起点在采集流中的采样位置，再结合输入回调时间戳换算出发声到采集的延迟。
// 口径限制（界面与文档必须如实标注）：
//   - 测量包含输出回调/缓冲、驱动报告的输出延迟与输入采集时间映射误差（约一个输入块量级）；
//   - 是“回环实测延迟”（输出→输入），不是对房间声学飞行时间的精密计量，不伪称样本级精确；
//   - 仅作为 A05 校准参考值保存，不自动改动播放链路或报告延迟。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lp::calib {

struct ChirpSpec {
  double durationSec = 0.15;
  double f0 = 800.0;
  double f1 = 3200.0;
  double fadeSec = 0.015;
};

// 线性扫频：f(t) = f0 + (f1 - f0) * t / T；首尾使用升余弦淡入淡出避免咔嗒声。
// 返回长度 = round(sampleRate * durationSec) 的浮点样本；非法参数返回空。
inline std::vector<float> makeChirp(double sampleRate, const ChirpSpec& spec, float amplitude = 1.0f) {
  std::vector<float> out;
  if (!(sampleRate > 0.0) || !(spec.durationSec > 0.01) || !std::isfinite(sampleRate) ||
      !std::isfinite(spec.durationSec))
    return out;
  const int n = std::max(1, static_cast<int>(sampleRate * spec.durationSec + 0.5));
  const double T = static_cast<double>(n) / sampleRate;
  const double nyq = sampleRate * 0.45;
  const double f0 = std::clamp(std::isfinite(spec.f0) ? spec.f0 : 800.0, 50.0, nyq);
  const double f1 = std::clamp(std::isfinite(spec.f1) ? spec.f1 : 3200.0, 50.0, nyq);
  const double k = (f1 - f0) / std::max(1e-9, T);
  const int fade = std::clamp(static_cast<int>(sampleRate * std::max(0.0, spec.fadeSec)), 1, std::max(1, n / 2));
  const double twoPi = 6.28318530717958647692;
  out.resize(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / sampleRate;
    const double phase = twoPi * (f0 * t + 0.5 * k * t * t);
    double env = 1.0;
    if (i < fade) {
      env = 0.5 * (1.0 - std::cos(3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(fade)));
    } else if (i >= n - fade) {
      const int back = n - 1 - i;
      env = 0.5 * (1.0 - std::cos(3.14159265358979323846 * static_cast<double>(back) / static_cast<double>(fade)));
    }
    out[static_cast<size_t>(i)] = static_cast<float>(amplitude * env * std::sin(phase));
  }
  return out;
}

struct Detection {
  bool found = false;
  double onsetSample = -1.0; // 以采集原采样率计的模板起点位置
  float score = 0.0f;        // 归一化互相关峰值 0..1
};

// 块平均降采样（同时用于采集信号与模板，保持相同的抗混叠/相位特性）。
inline std::vector<float> blockMean(const std::vector<float>& x, int factor) {
  if (factor <= 1) return x;
  const size_t f = static_cast<size_t>(factor);
  if (x.size() < f) return {};
  std::vector<float> out;
  out.reserve(x.size() / f);
  for (size_t i = 0; i + f <= x.size(); i += f) {
    float sum = 0.0f;
    for (size_t j = 0; j < f; ++j) sum += x[i + j];
    out.push_back(sum / static_cast<float>(f));
  }
  return out;
}

// 在采集信号中检测扫频模板起点。
// captured: 单声道采集（原采样率）；sampleRate: 采集采样率；
// decimate: 相关计算降采样倍数（1..8，默认 4；48 kHz→12 kHz，约 0.08 ms 分辨率）；
// threshold: 归一化互相关阈值（默认 0.22，低于此值视为未检测到）。
inline Detection detectChirpOnset(const std::vector<float>& captured, double sampleRate, const ChirpSpec& spec,
                                  int decimate = 4, float threshold = 0.22f) {
  Detection r;
  if (captured.empty() || !(sampleRate > 0.0)) return r;
  const int dec = std::clamp(decimate, 1, 8);
  const auto tmplFull = makeChirp(sampleRate, spec, 1.0f);
  if (tmplFull.size() < 16) return r;
  const auto tmpl = blockMean(tmplFull, dec);
  const auto capRaw = blockMean(captured, dec);
  const size_t M = tmpl.size();
  const size_t N = capRaw.size();
  if (M < 8 || N < M) return r;

  // 去直流（采集路径可能有偏置；扫频模板本身均值为 0）
  double capMean = 0.0;
  for (float v : capRaw) capMean += v;
  capMean /= static_cast<double>(N);
  std::vector<float> cap(N);
  for (size_t i = 0; i < N; ++i) cap[i] = static_cast<float>(static_cast<double>(capRaw[i]) - capMean);

  double sumT = 0.0;
  for (float v : tmpl) sumT += static_cast<double>(v) * static_cast<double>(v);
  if (sumT <= 1e-12) return r;

  double winE = 0.0;
  for (size_t i = 0; i < M; ++i) winE += static_cast<double>(cap[i]) * static_cast<double>(cap[i]);

  double bestScore = -1.0;
  double secondScore = 0.0;
  size_t bestLag = 0;
  const size_t lags = N - M + 1;
  for (size_t lag = 0; lag < lags; ++lag) {
    double dot = 0.0;
    const float* c = cap.data() + lag;
    for (size_t k = 0; k < M; ++k) dot += static_cast<double>(tmpl[k]) * static_cast<double>(c[k]);
    const double denom = std::sqrt(sumT * std::max(0.0, winE) + 1e-18);
    const double score = std::abs(dot) / denom;
    if (score > bestScore) {
      secondScore = bestScore;
      bestScore = score;
      bestLag = lag;
    } else if (score > secondScore) {
      secondScore = score;
    }
    if (lag + M < N) {
      const double outV = static_cast<double>(cap[lag]);
      const double inV = static_cast<double>(cap[lag + M]);
      winE += inV * inV - outV * outV;
    }
  }
  r.score = static_cast<float>(std::clamp(bestScore, 0.0, 1.0));
  r.onsetSample = static_cast<double>(bestLag) * static_cast<double>(dec);
  r.found = (bestScore >= static_cast<double>(threshold));
  return r;
}

// 输入采集回调时间块：时间戳取回调被调用时刻（该缓冲末尾），样本对应此前 numSamples 个采样周期。
struct TimingBlock {
  size_t sampleOffset = 0; // 本块首样本在采集流中的偏移
  uint32_t numSamples = 0;
  double timeSec = 0.0;    // 回调被调用时刻（单调秒）
};

// 将采集流中的样本位置映射到采集时间（样本实际被采集的时刻）。
inline double arrivalTimeSec(double onsetSample, double sampleRate, const std::vector<TimingBlock>& blocks) {
  if (blocks.empty() || !(sampleRate > 0.0) || onsetSample < 0.0) return 0.0;
  const TimingBlock* chosen = &blocks.front();
  for (const auto& b : blocks) {
    if (static_cast<double>(b.sampleOffset) <= onsetSample) chosen = &b;
    else break;
  }
  const double inside = std::clamp(onsetSample - static_cast<double>(chosen->sampleOffset), 0.0,
                                   static_cast<double>(chosen->numSamples));
  return chosen->timeSec - (static_cast<double>(chosen->numSamples) - inside) / sampleRate;
}

// 回环延迟（ms） = 采集到模板起点的时刻 - 输出端首样本预计发声道时刻（chirpPlayoutStartSec）。
// 结果 <0 或非有限时返回 -1 表示无效。
inline double computeLoopbackDelayMs(double chirpPlayoutStartSec, double onsetSample, double sampleRate,
                                     const std::vector<TimingBlock>& blocks) {
  if (blocks.empty() || !(sampleRate > 0.0) || onsetSample < 0.0 || !std::isfinite(chirpPlayoutStartSec)) return -1.0;
  const double arrival = arrivalTimeSec(onsetSample, sampleRate, blocks);
  const double ms = (arrival - chirpPlayoutStartSec) * 1000.0;
  if (!std::isfinite(ms) || ms < -2.0 || ms > 2000.0) return -1.0;
  return std::max(0.0, ms);
}

} // namespace lp::calib