#pragma once
#include "export.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ic {

// 跨产品共用数据契约（PRD §16.3）。变更规则：只允许尾部追加字段，不得改变已有字段含义。
// 字段含义（v1.0）：
//   ptsUs       媒体时间戳（微秒）
//   hostTime    设备 host time（纳秒，见 ClockMaster）
//   channels    本帧通道数（= isaLayout 通道数）
//   rmsDb/peakDb  每通道 RMS / Peak（dBFS），基于 400 ms 滑窗
//   corr        通道相关矩阵上三角（不含对角），按行优先打包：
//               (0,1),(0,2)..(0,n-1),(1,2)..(n-2,n-1)；对角线恒为 1
//   lufsM/S/I   K 加权响度（400 ms / 3 s / 门控积分），无有效数据时为 -inf
//   energy[3]   声场能量重心向量 E（x=右, y=前, z=上，未归一化，量纲为 RMS²）
//   diffuseness 扩散度 D = 1 - |E| / P ∈ [0,1]
struct MeterFrame {
  int64_t ptsUs = 0;
  int64_t hostTime = 0;
  uint16_t channels = 0;
  std::vector<float> rmsDb;
  std::vector<float> peakDb;
  std::vector<float> corr;
  float lufsM = -std::numeric_limits<float>::infinity();
  float lufsS = -std::numeric_limits<float>::infinity();
  float lufsI = -std::numeric_limits<float>::infinity();
  float energy[3] = {0.0f, 0.0f, 0.0f};
  float diffuseness = 0.0f;
  // v1.1 尾部追加（PRD §6.8 M4）：每通道真峰值（dBTP，4× 过采样，基于 400 ms 滑窗）；无有效数据 -inf
  std::vector<float> truePeakDb;
  // 响度范围 LRA（LU，短时响度 10–95 分位，每 1 s 采样）；数据不足（<2 个短时样本）为 NaN
  float lra = std::numeric_limits<float>::quiet_NaN();
  // v1.2 尾部追加（PRD §6.8 M4）：二阶 HOA 9 系数（ACN 顺序，N3D 归一化；0=W,1=Y,2=Z,3=X,4=XY,5=YZ,6=Z²,7=XZ,8=X²−Y²）
  float hoa[9] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

  // 打包索引入口：i<j 返回 corr 下标；i==j 返回 -1（对角线恒 1）；越界/非法返回 -1。
  static int corrIndex(int i, int j, int n) noexcept {
    if (n <= 0 || i < 0 || j < 0 || i >= n || j >= n) return -1;
    if (i == j) return -1;
    if (i > j) std::swap(i, j);
    return i * n - i * (i + 1) / 2 + (j - i - 1);
  }
  // 安全读取相关值（对角线返回 1.0f）
  float correlation(int i, int j) const noexcept {
    if (i == j) return 1.0f;
    const int idx = corrIndex(i, j, static_cast<int>(channels));
    if (idx < 0 || static_cast<size_t>(idx) >= corr.size()) return 0.0f;
    return corr[static_cast<size_t>(idx)];
  }
  // 为 n 通道帧预分配 corr 大小 n*(n-1)/2
  void resizeChannels(int n) {
    channels = static_cast<uint16_t>(n);
    rmsDb.assign(static_cast<size_t>(n), -std::numeric_limits<float>::infinity());
    peakDb.assign(static_cast<size_t>(n), -std::numeric_limits<float>::infinity());
    truePeakDb.assign(static_cast<size_t>(n), -std::numeric_limits<float>::infinity());
    lra = std::numeric_limits<float>::quiet_NaN();
    corr.assign(static_cast<size_t>(n) * static_cast<size_t>(n > 0 ? n - 1 : 0) / 2, 0.0f);
  }
};

} // namespace ic