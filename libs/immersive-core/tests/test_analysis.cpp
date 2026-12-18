// ISA 分析器测试（PRD §6.8 / §11.2）
#include "analysis/analyzer.h"
#include "analysis/k_weighting.h"
#include "analysis/true_peak.h"

#include "ic/layout.h"
#include "mini_test.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

using namespace ic;
using namespace ic::analysis;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFs = 48000;

double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

struct Runner {
  Analyzer analyzer;
  int channels;
  int fs;
  std::vector<AnalyzerOutput> outs;
  std::vector<std::vector<float>> buf;
  std::vector<const float*> ptrs;
  int64_t pos = 0;

  explicit Runner(const AnalyzerConfig& cfg) : analyzer(cfg), channels(cfg.layout.channelCount()), fs(cfg.sampleRate) {
    if (channels <= 0) channels = 12;
    buf.assign(static_cast<size_t>(channels), {});
    ptrs.assign(static_cast<size_t>(channels), nullptr);
  }

  // generator(ch, sampleIndex) -> sample
  void run(int totalFrames, const std::function<float(int, int64_t)>& gen, int chunk = 480) {
    const int total = channels;
    for (int c = 0; c < total; ++c) buf[static_cast<size_t>(c)].resize(static_cast<size_t>(chunk));
    int done = 0;
    while (done < totalFrames) {
      const int n = std::min(chunk, totalFrames - done);
      for (int c = 0; c < total; ++c) {
        float* dst = buf[static_cast<size_t>(c)].data();
        for (int i = 0; i < n; ++i) dst[i] = gen(c, pos + i);
        ptrs[static_cast<size_t>(c)] = dst;
      }
      analyzer.process(ptrs.data(), n, pos * 1000000LL / fs, 0, outs);
      pos += n;
      done += n;
    }
  }
};

AnalyzerConfig cfg714() {
  AnalyzerConfig c;
  c.sampleRate = kFs;
  c.hopMs = 10;
  c.windowMs = 400;
  c.shortTermMs = 3000;
  c.layout = makeBuiltinLayout("7.1.4");
  c.computeTruePeak = true;
  c.computeCorrelation = true;
  c.computeHoa = true;
  return c;
}

// 阻尼最小二乘（Tikhonov 正则化）：x = (AᵀA + λI)⁻¹ Aᵀb，λ 极小 → 近似 Moore–Penrose 伪逆解
bool solveLeastSquares(const std::vector<std::vector<double>>& A, const std::vector<double>& b, std::vector<double>& x) {
  const int m = static_cast<int>(A.size());
  const int n = m > 0 ? static_cast<int>(A[0].size()) : 0;
  if (m == 0 || n == 0 || static_cast<int>(b.size()) != m) return false;
  std::vector<std::vector<double>> N(static_cast<size_t>(n), std::vector<double>(static_cast<size_t>(n), 0.0));
  std::vector<double> rhs(static_cast<size_t>(n), 0.0);
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      double s = 0.0;
      for (int r = 0; r < m; ++r) s += A[static_cast<size_t>(r)][static_cast<size_t>(i)] * A[static_cast<size_t>(r)][static_cast<size_t>(j)];
      N[static_cast<size_t>(i)][static_cast<size_t>(j)] = s;
    }
    N[static_cast<size_t>(i)][static_cast<size_t>(i)] += 1e-10;
    double s = 0.0;
    for (int r = 0; r < m; ++r) s += A[static_cast<size_t>(r)][static_cast<size_t>(i)] * b[static_cast<size_t>(r)];
    rhs[static_cast<size_t>(i)] = s;
  }
  // 高斯消元（部分主元）
  x.assign(static_cast<size_t>(n), 0.0);
  for (int col = 0; col < n; ++col) {
    int piv = col;
    for (int r = col + 1; r < n; ++r)
      if (std::fabs(N[static_cast<size_t>(r)][static_cast<size_t>(col)]) >
          std::fabs(N[static_cast<size_t>(piv)][static_cast<size_t>(col)]))
        piv = r;
    if (std::fabs(N[static_cast<size_t>(piv)][static_cast<size_t>(col)]) < 1e-15) return false;
    std::swap(N[static_cast<size_t>(col)], N[static_cast<size_t>(piv)]);
    std::swap(rhs[static_cast<size_t>(col)], rhs[static_cast<size_t>(piv)]);
    const double diag = N[static_cast<size_t>(col)][static_cast<size_t>(col)];
    for (int r = col + 1; r < n; ++r) {
      const double f = N[static_cast<size_t>(r)][static_cast<size_t>(col)] / diag;
      for (int c2 = col; c2 < n; ++c2)
        N[static_cast<size_t>(r)][static_cast<size_t>(c2)] -= f * N[static_cast<size_t>(col)][static_cast<size_t>(c2)];
      rhs[static_cast<size_t>(r)] -= f * rhs[static_cast<size_t>(col)];
    }
  }
  for (int r = n - 1; r >= 0; --r) {
    double s = rhs[static_cast<size_t>(r)];
    for (int c2 = r + 1; c2 < n; ++c2) s -= N[static_cast<size_t>(r)][static_cast<size_t>(c2)] * x[static_cast<size_t>(c2)];
    x[static_cast<size_t>(r)] = s / N[static_cast<size_t>(r)][static_cast<size_t>(r)];
  }
  return true;
}

void sh2(const float u[3], double Y[9]) {
  const double x = u[1], y = -u[0], z = u[2];
  Y[0] = 1.0;
  Y[1] = std::sqrt(3.0) * y;
  Y[2] = std::sqrt(3.0) * z;
  Y[3] = std::sqrt(3.0) * x;
  Y[4] = std::sqrt(15.0) / 2.0 * x * y;
  Y[5] = std::sqrt(15.0) / 2.0 * y * z;
  Y[6] = std::sqrt(5.0) / 4.0 * (3.0 * z * z - 1.0);
  Y[7] = std::sqrt(15.0) / 2.0 * x * z;
  Y[8] = std::sqrt(15.0) / 4.0 * (x * x - y * y);
}

} // namespace

// ---------------------------------------------------------------------------

TEST_CASE("analysis / K 加权系数与 PRD 48 kHz 标准值一致") {
  const KWeightingCoeffs c = makeKWeightingCoeffs(48000.0);
  CHECK_NEAR(c.s1b0, 1.53512485958697, 1e-9);
  CHECK_NEAR(c.s1b1, -2.69169618940638, 1e-9);
  CHECK_NEAR(c.s1b2, 1.19839281085285, 1e-9);
  CHECK_NEAR(c.s1a1, -1.69065929318241, 1e-9);
  CHECK_NEAR(c.s1a2, 0.73248077421585, 1e-9);
  CHECK_NEAR(c.s2b0, 1.0, 1e-12);
  CHECK_NEAR(c.s2b1, -2.0, 1e-12);
  CHECK_NEAR(c.s2b2, 1.0, 1e-12);
  CHECK_NEAR(c.s2a1, -1.99004745483398, 1e-5);
  CHECK_NEAR(c.s2a2, 0.99007225036621, 1e-5);
}

TEST_CASE("analysis / 立体声 997 Hz -23 dBFS 正弦 → -23.0 LUFS") {
  Runner r(cfg714());
  const double amp = dbToLin(-23.0);
  // 仅 L / R（通道 0/1）发声，持续 1 s
  r.run(kFs, [&](int ch, int64_t i) -> float {
    if (ch == 0 || ch == 1) return static_cast<float>(amp * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kFs));
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  const AnalyzerOutput& o = r.outs.back();
  // 400 ms 后窗口满：Momentary 达到稳态
  CHECK_NEAR(o.frame.lufsM, -23.0, 0.1);
  CHECK_NEAR(o.frame.lufsI, -23.0, 0.15);
  CHECK(r.outs.size() == 100); // 1 s / 10 ms
  // 首帧 pts = 一个 hop 的结束时间
  CHECK_EQ(r.outs.front().frame.ptsUs, int64_t(10000));
  CHECK_EQ(r.outs.back().frame.ptsUs, int64_t(1000000));
  CHECK_NEAR(o.frame.rmsDb[0], 20.0 * std::log10(amp / std::sqrt(2.0)), 0.05);
}

TEST_CASE("analysis / 单通道 1 kHz 0 dBFS 正弦 → -3.01 LKFS（BS.1770 标定）") {
  // 7.1.4 布局中 C 通道权重 1.0；单通道 997 Hz、0 dBFS 峰值 → -3.01 LUFS
  Runner r(cfg714());
  r.run(kFs, [&](int ch, int64_t i) -> float {
    if (ch == 2) return static_cast<float>(std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kFs));
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  CHECK_NEAR(r.outs.back().frame.lufsM, -3.01, 0.1);
}

TEST_CASE("analysis / 短时响度 LUFS-S 需 3 s 窗口") {
  Runner r(cfg714());
  r.run(kFs * 4, [&](int ch, int64_t i) -> float {
    if (ch == 0 || ch == 1) return static_cast<float>(dbToLin(-23.0) * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kFs));
    return 0.0f;
  });
  REQUIRE(r.outs.size() == 400);
  // 2.9 s 时短时响度尚不可用
  CHECK(std::isinf(r.outs[289].frame.lufsS));
  // 3 s 之后可用且为 -23.0
  CHECK_NEAR(r.outs[299].frame.lufsS, -23.0, 0.15);
  CHECK_NEAR(r.outs.back().frame.lufsS, -23.0, 0.15);
  CHECK_NEAR(r.outs.back().frame.lufsI, -23.0, 0.15);
  // 2.9 s 时短时窗口未满，只有一个/零个样本 → LRA 不可用（NaN）
  CHECK(std::isnan(r.outs[289].lra));
  // 4 s 稳态：所有短时样本相等 → LRA≈0
  CHECK_NEAR(r.outs.back().lra, 0.0, 0.2);
}

TEST_CASE("analysis / LRA：-23 dBFS 6 s + -33 dBFS 6 s → 接近 10 LU") {
  Runner r(cfg714());
  const int total = kFs * 12;
  r.run(total, [&](int ch, int64_t i) -> float {
    if (ch != 0 && ch != 1) return 0.0f;
    const double db = i < kFs * 6 ? -33.0 : -23.0;
    return static_cast<float>(dbToLin(db) * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kFs));
  });
  REQUIRE(!r.outs.empty());
  // 稳态短时响度每 1 s 采样（10–95 分位），两段各持续 >3 s，LRA 应接近 10 LU（允许过渡段样本影响）
  CHECK(std::isfinite(r.outs.back().lra));
  CHECK(r.outs.back().lra > 7.0f);
  CHECK(r.outs.back().lra < 11.5f);
}

TEST_CASE("analysis / 门控积分：-23 dBFS 5 s + -60 dBFS 5 s → 积分约 -23") {
  Runner r(cfg714());
  const int total = kFs * 10;
  r.run(total, [&](int ch, int64_t i) -> float {
    if (ch != 0 && ch != 1) return 0.0f;
    const double db = i < kFs * 5 ? -23.0 : -60.0;
    return static_cast<float>(dbToLin(db) * std::sin(2.0 * kPi * 997.0 * static_cast<double>(i) / kFs));
  });
  REQUIRE(r.outs.size() == 1000);
  // 末尾（-60 dBFS 段）时刻响度应约 -60
  CHECK_NEAR(r.outs.back().frame.lufsM, -60.0, 0.2);
  // 积分响度门控后仍约 -23（-60 段被相对门限排除）
  CHECK_NEAR(r.outs.back().frame.lufsI, -23.0, 0.5);
}

TEST_CASE("analysis / 采样峰值与真峰值（fs/4、45° 相位）") {
  // x[n] = 0.5·sin(π/2·n + π/4)：采样值恒为 ±0.3536（-9.03 dBFS），连续峰值 0.5（-6.02 dBTP）
  Runner r(cfg714());
  r.run(kFs / 2, [&](int ch, int64_t i) -> float {
    if (ch == 0) return static_cast<float>(0.5 * std::sin(kPi / 2.0 * static_cast<double>(i) + kPi / 4.0));
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  const AnalyzerOutput& o = r.outs.back();
  CHECK_NEAR(o.frame.peakDb[0], -9.03, 0.05);
  CHECK_NEAR(o.truePeakDb[0], -6.02, 0.3);
  CHECK(o.truePeakDb[0] > o.frame.peakDb[0] + 2.0f);
  // 其它通道静音
  CHECK(o.frame.peakDb[1] <= -200.0f + 1e-3f);
}

TEST_CASE("analysis / 真峰值：1 kHz 正弦幅度 0.5 ≈ -6.02 dBTP") {
  Runner r(cfg714());
  r.run(kFs / 2, [&](int ch, int64_t i) -> float {
    if (ch == 1) return static_cast<float>(0.5 * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / kFs));
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  CHECK_NEAR(r.outs.back().truePeakDb[1], -6.02, 0.15);
}

TEST_CASE("analysis / 相关矩阵：同相 +1、反相 -1、正交 0") {
  Runner r(cfg714());
  r.run(kFs, [&](int ch, int64_t i) -> float {
    const double s = std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / kFs);
    const double c = std::cos(2.0 * kPi * 1000.0 * static_cast<double>(i) / kFs);
    if (ch == 0) return static_cast<float>(0.5 * s);       // 基准
    if (ch == 1) return static_cast<float>(0.5 * s);       // 同相
    if (ch == 2) return static_cast<float>(-0.5 * s);      // 反相
    if (ch == 3) return static_cast<float>(0.5 * c);       // 正交
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  const MeterFrame& f = r.outs.back().frame;
  CHECK_EQ(f.channels, uint16_t(12));
  CHECK_EQ(f.corr.size(), size_t(66)); // 12*11/2
  CHECK_NEAR(f.correlation(0, 1), 1.0, 1e-3);
  CHECK_NEAR(f.correlation(0, 2), -1.0, 1e-3);
  CHECK_NEAR(f.correlation(0, 3), 0.0, 0.02);
  CHECK_NEAR(f.correlation(0, 0), 1.0, 0.0);
  CHECK_EQ(MeterFrame::corrIndex(0, 1, 12), 0);
  CHECK_EQ(MeterFrame::corrIndex(0, 11, 12), 10);
  CHECK_EQ(MeterFrame::corrIndex(1, 2, 12), 11);
  CHECK_EQ(MeterFrame::corrIndex(10, 11, 12), 65);
  CHECK_EQ(MeterFrame::corrIndex(1, 0, 12), 0); // 自动对称
  CHECK_EQ(MeterFrame::corrIndex(0, 0, 12), -1);
}

TEST_CASE("analysis / 能量向量与扩散度") {
  // ① 只有 C 发声：能量集中在正前方，D=0
  {
    Runner r(cfg714());
    r.run(kFs / 2, [&](int ch, int64_t) -> float { return ch == 2 ? 0.5f : 0.0f; });
    const AnalyzerOutput& o = r.outs.back();
    CHECK_NEAR(o.azimuthDeg, 0.0, 1e-3);
    CHECK_NEAR(o.elevationDeg, 0.0, 1e-3);
    CHECK_NEAR(o.frame.diffuseness, 0.0, 1e-4);
    CHECK_NEAR(o.frame.energy[1], 0.25, 1e-4);
    CHECK_NEAR(o.frame.energy[0], 0.0, 1e-6);
  }
  // ② 只有 L 发声：方位 -30°，扩散度 0
  {
    Runner r(cfg714());
    r.run(kFs / 2, [&](int ch, int64_t) -> float { return ch == 0 ? 0.5f : 0.0f; });
    const AnalyzerOutput& o = r.outs.back();
    CHECK_NEAR(o.azimuthDeg, -30.0, 0.01);
    CHECK_NEAR(o.frame.diffuseness, 0.0, 1e-4);
  }
  // ③ L、R 等能量：方位 0°，D = 1 - cos(30°) ≈ 0.134
  {
    Runner r(cfg714());
    r.run(kFs / 2, [&](int ch, int64_t) -> float { return (ch == 0 || ch == 1) ? 0.5f : 0.0f; });
    const AnalyzerOutput& o = r.outs.back();
    CHECK_NEAR(o.azimuthDeg, 0.0, 1e-3);
    CHECK_NEAR(o.frame.diffuseness, 1.0 - std::cos(30.0 * kPi / 180.0), 1e-3);
  }
  // ④ 只有 Ltf 发声：方位 -45°，仰角 +45°
  {
    Runner r(cfg714());
    r.run(kFs / 2, [&](int ch, int64_t) -> float { return ch == 8 ? 0.5f : 0.0f; });
    const AnalyzerOutput& o = r.outs.back();
    CHECK_NEAR(o.azimuthDeg, -45.0, 0.05);
    CHECK_NEAR(o.elevationDeg, 45.0, 0.05);
  }
  // ⑤ 只有 LFE：不计入能量向量，P=0，D=0
  {
    Runner r(cfg714());
    r.run(kFs / 2, [&](int ch, int64_t) -> float { return ch == 3 ? 0.5f : 0.0f; });
    const AnalyzerOutput& o = r.outs.back();
    CHECK_NEAR(o.totalEnergy, 0.0, 1e-9);
    CHECK_NEAR(o.frame.diffuseness, 0.0, 1e-9);
  }
}

TEST_CASE("analysis / LFE 不计入响度（权重 0）") {
  Runner r(cfg714());
  r.run(kFs, [&](int ch, int64_t i) -> float {
    if (ch == 3) return static_cast<float>(0.5 * std::sin(2.0 * kPi * 80.0 * static_cast<double>(i) / kFs));
    return 0.0f;
  });
  REQUIRE(!r.outs.empty());
  // 只有 LFE 时 K 加权能量权重为 0 → 响度为 -inf
  CHECK(std::isinf(r.outs.back().frame.lufsM));
}

TEST_CASE("analysis / HOA 二阶编码-解码往返误差 < -40 dB") {
  // 5.1.4 布局恰好有 9 个非 LFE 扬声器 = 二阶 HOA 的 9 个系数（满秩方阵，往返可精确还原）
  const LayoutTarget layout = makeBuiltinLayout("5.1.4");
  AnalyzerConfig cfg;
  cfg.sampleRate = kFs;
  cfg.layout = layout;
  cfg.computeHoa = true;
  Runner r(cfg);

  const int n = layout.channelCount();
  std::vector<double> amp(static_cast<size_t>(n), 0.0);
  for (int c = 0; c < n; ++c) {
    if (layout.speakers[static_cast<size_t>(c)].isLfe) continue;
    amp[static_cast<size_t>(c)] = 0.10 + 0.02 * (c + 1); // 峰值幅度
  }
  r.run(kFs / 2, [&](int ch, int64_t i) -> float {
    const double a = amp[static_cast<size_t>(ch)];
    if (a <= 0.0) return 0.0f;
    return static_cast<float>(a * std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / kFs));
  });
  REQUIRE(!r.outs.empty());
  double B[9];
  for (int m = 0; m < 9; ++m) B[m] = r.outs.back().hoa[m];

  // 构造 9×9 SH 矩阵：Y[m][k] = Y_m(u_k)，B = Y · rms
  std::vector<int> idx;
  std::vector<std::vector<double>> Y(9, std::vector<double>(9, 0.0));
  int col = 0;
  for (int c = 0; c < n; ++c) {
    const Speaker& sp = layout.speakers[static_cast<size_t>(c)];
    if (sp.isLfe) continue;
    float u[3];
    LayoutTarget::direction(sp, u);
    double sh[9];
    sh2(u, sh);
    for (int m = 0; m < 9; ++m) Y[static_cast<size_t>(m)][static_cast<size_t>(col)] = sh[m];
    idx.push_back(c);
    ++col;
  }
  REQUIRE(col == 9);

  // 解码：s' = pinv(Y) · B（5.1.4 的 9 个非 LFE 扬声器对二阶 SH 秩亏 1，须用伪逆最小范数解；
  // B = Y·rms 落在 Y 的列空间内，故 pinv(Y)·B = rms 可精确还原）
  std::vector<double> sRecon;
  REQUIRE(solveLeastSquares(Y, std::vector<double>(B, B + 9), sRecon));

  double errNum = 0.0, refDen = 0.0;
  for (int k = 0; k < 9; ++k) {
    const double truth = amp[static_cast<size_t>(idx[static_cast<size_t>(k)])] / std::sqrt(2.0); // RMS 幅度
    const double e = sRecon[static_cast<size_t>(k)] - truth;
    errNum += e * e;
    refDen += truth * truth;
  }
  const double errDb = 10.0 * std::log10((errNum + 1e-30) / (refDen + 1e-30));
  CHECK(errDb < -40.0);
}

TEST_CASE("analysis / 静音输入：RMS 为下限、不产生 NaN、响度 -inf") {
  Runner r(cfg714());
  r.run(kFs / 2, [](int, int64_t) -> float { return 0.0f; });
  REQUIRE(!r.outs.empty());
  const AnalyzerOutput& o = r.outs.back();
  for (int c = 0; c < 12; ++c) CHECK_NEAR(o.frame.rmsDb[static_cast<size_t>(c)], -200.0, 1e-3);
  for (float v : o.frame.corr) CHECK(std::isfinite(v) && std::fabs(v) < 1e-6f);
  CHECK(std::isinf(o.frame.lufsM));
  CHECK_NEAR(o.frame.diffuseness, 0.0, 1e-6);
  CHECK_NEAR(o.azimuthDeg, 0.0, 1e-6);
}