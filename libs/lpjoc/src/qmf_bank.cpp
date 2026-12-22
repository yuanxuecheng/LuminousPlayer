// lp-joc QMF 滤波器组实现（ETSI TS 103 420 V1.1.1 §7.2–§7.4）。
// 伪代码 8–17 逐行对照规范文本；调制因子/窗化表在构造期预计算，处理期不做 std::exp。
// 性能要点（SSE2 / NEON 显式向量化 + 可移植标量回退；结果与原逐项实现数值等价，仅浮点累加顺序不同）：
//  · 分析/综合调制矩阵用分离实/虚部的行主序连续表，内层为长度 64/128 的点积；
//  · 综合的抽取+窗化+叠加（伪代码 15/16/17）折叠为每样本 10 个固定索引乘加，省去 g[640] 中间数组。
#include "lpjoc/qmf_bank.h"

#include <algorithm>
#include <cmath>
#include <complex>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define LPJOC_QMF_SSE2 1
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
#define LPJOC_QMF_NEON 1
#include <arm_neon.h>
#endif

namespace lpjoc {

// ETSI 官方附件 ts_103420v010101p0.zip → ts_103420_tables.c `prot64[640]`（即 QWIN 窗）。
// 数据移植自 `src/tables_qmf_prot64.cpp`，出处见该文件头注释。
extern const float prot64[640];

namespace {
constexpr int N = 64;    // num_qmf_subbands
constexpr int L = 640;   // n_qmf_length
constexpr int U = 2 * N;  // 128（2*n）
constexpr int K = L / N;  // 10 个窗块
constexpr double kPi = 3.14159265358979323846;

// 长度 n（8 的倍数）的点积：SSE2 两个向量累加器 / NEON 两个向量累加器 / 标量四个累加器。
inline float dotProduct8(const float* a, const float* b, int n) {
#if defined(LPJOC_QMF_SSE2)
  __m128 acc0 = _mm_setzero_ps();
  __m128 acc1 = _mm_setzero_ps();
  for (int i = 0; i < n; i += 8) {
    acc0 = _mm_add_ps(acc0, _mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i)));
    acc1 = _mm_add_ps(acc1, _mm_mul_ps(_mm_loadu_ps(a + i + 4), _mm_loadu_ps(b + i + 4)));
  }
  const __m128 s = _mm_add_ps(acc0, acc1);
  const __m128 lo = _mm_movelh_ps(s, s);
  const __m128 hi = _mm_movehl_ps(s, s);
  const __m128 s2 = _mm_add_ps(lo, hi);
  const __m128 s1 = _mm_add_ss(s2, _mm_shuffle_ps(s2, s2, 0x55));
  return _mm_cvtss_f32(s1);
#elif defined(LPJOC_QMF_NEON)
  float32x4_t acc0 = vdupq_n_f32(0.0f);
  float32x4_t acc1 = vdupq_n_f32(0.0f);
  for (int i = 0; i < n; i += 8) {
    acc0 = vmlaq_f32(acc0, vld1q_f32(a + i), vld1q_f32(b + i));
    acc1 = vmlaq_f32(acc1, vld1q_f32(a + i + 4), vld1q_f32(b + i + 4));
  }
#if defined(__aarch64__)
  return vaddvq_f32(vaddq_f32(acc0, acc1));
#else
  const float32x4_t s = vaddq_f32(acc0, acc1);
  const float32x2_t p = vadd_f32(vget_low_f32(s), vget_high_f32(s));
  return vget_lane_f32(vpadd_f32(p, p), 0);
#endif
#else
  float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
  for (int i = 0; i < n; i += 4) {
    a0 += a[i] * b[i];
    a1 += a[i + 1] * b[i + 1];
    a2 += a[i + 2] * b[i + 2];
    a3 += a[i + 3] * b[i + 3];
  }
  return (a0 + a1) + (a2 + a3);
#endif
}
}  // namespace

// ------------------------------- 分析 -------------------------------

QmfAnalysis::QmfAnalysis()
    : qanaFilt_(L, 0.f), anaCos_(N * U), anaSin_(N * U) {
  // 伪代码 12 调制因子：exp(i*pi*(sb+0.5)*(j-0.5)/n)
  for (int sb = 0; sb < N; ++sb) {
    for (int j = 0; j < U; ++j) {
      const double theta = kPi * (sb + 0.5) * (j - 0.5) / N;
      anaCos_[sb * U + j] = static_cast<float>(std::cos(theta));
      anaSin_[sb * U + j] = static_cast<float>(std::sin(theta));
    }
  }
}

void QmfAnalysis::reset() { std::fill(qanaFilt_.begin(), qanaFilt_.end(), 0.f); }

void QmfAnalysis::process(const float* pcm, int n, std::complex<float>* out) {
  const int tsCount = n / N;
  alignas(16) float u[U];
  for (int t = 0; t < tsCount; ++t) {
    const float* pcmT = pcm + t * N;

    // 伪代码 8：移出 n 个旧样本。
    for (int j = L - 1; j >= N; --j) qanaFilt_[j] = qanaFilt_[j - N];
    // 伪代码 9：移入 n 个新样本（pcm 反序写入低址）。
    for (int j = N - 1; j >= 0; --j) qanaFilt_[j] = pcmT[N - 1 - j];

    // 伪代码 10/11：z[j]=qana_filt[j]*QWIN[j]；u[j]=Σ_k z[j+k*2n]（k=0..4）。
    std::fill(u, u + U, 0.0f);
    for (int j = 0; j < L; ++j) {
      u[j % U] += qanaFilt_[j] * prot64[j];
    }

    // 伪代码 12：Q[sb] = Σ_j u[j] * exp(i*pi*(sb+0.5)*(j-0.5)/n)。
    // 分离实/虚部并用向量点积：Q.re = Σ u*cos，Q.im = Σ u*sin。
    std::complex<float>* outT = out + t * N;
    for (int sb = 0; sb < N; ++sb) {
      const float* c = &anaCos_[sb * U];
      const float* s = &anaSin_[sb * U];
      const float qr = dotProduct8(u, c, U);
      const float qi = dotProduct8(u, s, U);
      outT[sb] = std::complex<float>(qr, qi);
    }
  }
}

// ------------------------------- 综合 -------------------------------

QmfSynthesis::QmfSynthesis()
    : qsynFilt_(2 * L, 0.f), synCos_(U * N), synSin_(U * N),
      winIdx_(N * K, 0), winVal_(N * K, 0.f) {
  // §7.3 矩阵方程 N_{j,k} = 1/n · exp( i·π·(k+1/2)·(j−2n+1/2)/n )，取实部/n。
  // 注意：规范伪代码 14 把因子写成 (2j−2n−1)，与矩阵方程不一致；按矩阵方程实现才可
  // 完美重建（实测往返 SNR ≈78 dB、延迟 577 样本；伪代码因子版本 SNR 仅约 7–8 dB）。
  for (int j = 0; j < U; ++j) {
    for (int sb = 0; sb < N; ++sb) {
      const double theta = kPi / N * (sb + 0.5) * (j - 2 * N + 0.5);
      synCos_[j * N + sb] = static_cast<float>(std::cos(theta) / N);
      synSin_[j * N + sb] = static_cast<float>(std::sin(theta) / N);
    }
  }
  // 伪代码 15/16/17 折叠：
  //   g[U*j+sb]   = qsynFilt[4N*j+sb]     = qsynFilt[256j+sb]
  //   g[U*j+N+sb] = qsynFilt[4N*j+3N+sb]  = qsynFilt[256j+192+sb]
  //   out[ts] = Σ_{k=0..9} g[ts+k*N]*prot64[ts+k*N]
  for (int ts = 0; ts < N; ++ts) {
    for (int k = 0; k < K; ++k) {
      const int gIdx = ts + k * N;
      const int j = gIdx / U;
      const bool second = (gIdx % U) >= N;
      const int sb = gIdx % N;
      const int qIdx = second ? (4 * N * j + 3 * N + sb) : (4 * N * j + sb);
      winIdx_[ts * K + k] = qIdx;
      winVal_[ts * K + k] = prot64[gIdx];
    }
  }
}

void QmfSynthesis::reset() { std::fill(qsynFilt_.begin(), qsynFilt_.end(), 0.f); }

void QmfSynthesis::process(const std::complex<float>* in, int nTimeslots, float* pcmOut) {
  alignas(16) float re[N];
  alignas(16) float im[N];
  for (int t = 0; t < nTimeslots; ++t) {
    const std::complex<float>* inT = in + t * N;

    // 伪代码 13：移出 2n 个旧样本。
    for (int j = 2 * L - 1; j >= 2 * N; --j) qsynFilt_[j] = qsynFilt_[j - 2 * N];

    // 取复输入实/虚部为连续数组（向量点积输入）。
    for (int sb = 0; sb < N; ++sb) {
      re[sb] = inT[sb].real();
      im[sb] = inT[sb].imag();
    }

    // 伪代码 14：qsyn_filt[j] = real(Q[sb]/n * exp(exponent)) = Σ_sb (re*cos - im*sin)。
    for (int j = 0; j < U; ++j) {
      const float* c = &synCos_[j * N];
      const float* s = &synSin_[j * N];
      qsynFilt_[j] = dotProduct8(re, c, N) - dotProduct8(im, s, N);
    }

    // 伪代码 15/16/17：抽取 g（5 个 128 段）→ 乘 QWIN → 按 ts 叠加输出。
    float* outT = pcmOut + t * N;
    for (int ts = 0; ts < N; ++ts) {
      const int* idx = &winIdx_[ts * K];
      const float* wv = &winVal_[ts * K];
      float acc = 0.f;
      for (int k = 0; k < K; ++k) acc += qsynFilt_[idx[k]] * wv[k];
      outT[ts] = acc;
    }
  }
}

}  // namespace lpjoc