#pragma once
// lp-joc QMF 滤波器组（ETSI TS 103 420 V1.1.1 §7.2–§7.4）。
// 64 子带复分析 / 复综合，窗长 n_qmf_length=640（QWIN = 附件 prot64[640]）。
#include <complex>
#include <vector>

namespace lpjoc {

// 64 带复分析：n=64 样本/次 → 64 复子带样本（1 时隙）。
class QmfAnalysis {
 public:
  QmfAnalysis();
  void reset();
  // pcm: n 个实样本（n % 64 == 0）；out: [n/64][64] 复子带（行主序 ts*64+sb，std::complex<float>）。
  void process(const float* pcm, int n, std::complex<float>* out);

 private:
  std::vector<float> qanaFilt_;      // 640（qana_filt 状态缓冲）
  // 预计算分析调制因子（分离实/虚部，行主序 [sb][j]，便于 SIMD 点积）。
  std::vector<float> anaCos_;        // [sb][j] 64*128
  std::vector<float> anaSin_;        // [sb][j] 64*128
};

// 64 带复综合：n 时隙 → n*64 实样本。
class QmfSynthesis {
 public:
  QmfSynthesis();
  void reset();
  void process(const std::complex<float>* in, int nTimeslots, float* pcmOut);

 private:
  std::vector<float> qsynFilt_;      // 2*640（qsyn_filt 状态缓冲）
  std::vector<float> synCos_;         // [j][sb] 128*64，cos(theta)/n
  std::vector<float> synSin_;        // [j][sb] 128*64，sin(theta)/n
  // 预计算 [ts][k] 窗化索引/系数（伪代码 15/16/17 折叠：out[ts] = Σ_k qsyn[idx(k)]*win）。
  std::vector<int> winIdx_;           // [N][10]
  std::vector<float> winVal_;         // [N][10]
};

}  // namespace lpjoc
