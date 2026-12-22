#pragma once
// lp-joc 对象重建器（ETSI TS 103 420 V1.1.1 §6.6.6 伪代码 7）。
#include <complex>
#include <vector>

namespace lpjoc {

// TS 103 420 §6.6.6 伪代码 7：
//   z[obj][ts][sb] = Σ_ch x[ch][ts][sb] * M[obj][ch][ts][sb]
// x:  [numCh][numTs][64]（行主序 (ch*numTs + ts)*64 + sb），复子带样本；
// M:  与 JocSideInfoDecoder::decodeFrame 输出同布局
//     [numObj][numCh][numTs][64]（行主序 (obj*numCh + ch)*numTs*64 + ts*64 + sb），浮点重建矩阵；
// z:  [numObj][numTs][64]，输出对象复子带样本（调用方提供缓冲；函数内先清零）。
void reconstructObjects(const std::complex<float>* x, int numCh, int numTs,
                       const float* mixMtxInterp, int numObj,
                       std::complex<float>* z);

}  // namespace lpjoc
