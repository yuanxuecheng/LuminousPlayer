#include "analyzer.h"

#include "k_weighting.h"
#include "true_peak.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

namespace ic::analysis {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kLoudnessOffset = -0.691;
constexpr double kAbsGateLufs = -70.0;
constexpr double kRelGateLu = 10.0;
constexpr float kFloorDb = -200.0f;

inline float linToDb(double v) noexcept {
  if (v <= 1e-10) return kFloorDb;
  return static_cast<float>(20.0 * std::log10(v));
}

inline double toRad(double deg) { return deg * kPi / 180.0; }

// PRD §6.8.4：二阶 HOA（ACN 顺序，N3D 归一化）。输入为项目坐标 u = {右, 前, 上}。
// 规范轴：X = 前, Y = 左, Z = 上。
void shSecondOrder(const float u[3], double Y[9]) noexcept {
  const double x = u[1];
  const double y = -u[0];
  const double z = u[2];
  const double s3 = std::sqrt(3.0);
  const double s15_2 = std::sqrt(15.0) / 2.0;
  const double s15_4 = std::sqrt(15.0) / 4.0;
  const double s5_4 = std::sqrt(5.0) / 4.0;
  Y[0] = 1.0;                          // Y0,0
  Y[1] = s3 * y;                       // Y1,-1
  Y[2] = s3 * z;                       // Y1,0
  Y[3] = s3 * x;                       // Y1,1
  Y[4] = s15_2 * x * y;                // Y2,-2
  Y[5] = s15_2 * y * z;                // Y2,-1
  Y[6] = s5_4 * (3.0 * z * z - 1.0);   // Y2,0
  Y[7] = s15_2 * x * z;                // Y2,1
  Y[8] = s15_4 * (x * x - y * y);      // Y2,2
}

double percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const double idx = (p / 100.0) * static_cast<double>(v.size() - 1);
  const size_t lo = static_cast<size_t>(std::floor(idx));
  const size_t hi = static_cast<size_t>(std::ceil(idx));
  const double frac = idx - static_cast<double>(lo);
  return v[lo] + (v[hi] - v[lo]) * frac;
}

} // namespace

struct Analyzer::Impl {
  struct ChInfo {
    float u[3] = {0, 1, 0};
    bool lfe = false;
    double weight = 1.0;
    std::string name;
  };

  AnalyzerConfig cfg;
  int fs = 48000;
  int C = 0;
  int hopSize = 480;
  int windowHops = 40;
  int stHops = 300;
  int blockHops = 10;
  int stEvery = 100;
  int pairs = 0;

  KWeightingCoeffs kc{};
  std::vector<KWeightingState> kw;
  std::unique_ptr<TruePeakUpsampler4x> tp;
  std::vector<ChInfo> ch;

  std::vector<int> pairI, pairJ;

  // hop 累积
  std::vector<float> hopBuf; // [C][hopSize]
  int hopFill = 0;
  std::vector<double> hopRawXX, hopKXX, hopPeak, hopTP, hopCD;

  // 滑窗环
  std::vector<double> rawRing, kRing, cdRing, peakRing, tpRing, stRing;
  std::vector<double> rawWin, kWin, cdWin, stWin;
  int hopCounter = 0;
  int stFill = 0;

  // 响度
  std::vector<double> blockEnergy;
  double lufsI = -std::numeric_limits<double>::infinity();
  std::vector<double> stHistory;
  double lra = std::numeric_limits<double>::quiet_NaN();

  // 时间基准
  bool hasBase = false;
  int64_t basePtsUs = 0;
  int64_t baseHostNs = 0;
  int64_t samplesEmitted = 0;

  void clearHopAccum() {
    std::fill(hopRawXX.begin(), hopRawXX.end(), 0.0);
    std::fill(hopKXX.begin(), hopKXX.end(), 0.0);
    std::fill(hopPeak.begin(), hopPeak.end(), 0.0);
    std::fill(hopTP.begin(), hopTP.end(), 0.0);
    std::fill(hopCD.begin(), hopCD.end(), 0.0);
  }

  void resetAll() {
    kw.assign(static_cast<size_t>(C), KWeightingState{});
    for (auto& s : kw) s.configure(kc);
    if (tp) tp->reset();
    hopFill = 0;
    clearHopAccum();
    std::fill(hopBuf.begin(), hopBuf.end(), 0.0f);
    std::fill(rawRing.begin(), rawRing.end(), 0.0);
    std::fill(kRing.begin(), kRing.end(), 0.0);
    std::fill(cdRing.begin(), cdRing.end(), 0.0);
    std::fill(peakRing.begin(), peakRing.end(), 0.0);
    std::fill(tpRing.begin(), tpRing.end(), 0.0);
    std::fill(stRing.begin(), stRing.end(), 0.0);
    std::fill(rawWin.begin(), rawWin.end(), 0.0);
    std::fill(kWin.begin(), kWin.end(), 0.0);
    std::fill(cdWin.begin(), cdWin.end(), 0.0);
    std::fill(stWin.begin(), stWin.end(), 0.0);
    hopCounter = 0;
    stFill = 0;
    blockEnergy.clear();
    lufsI = -std::numeric_limits<double>::infinity();
    stHistory.clear();
    lra = std::numeric_limits<double>::quiet_NaN();
    hasBase = false;
    basePtsUs = 0;
    baseHostNs = 0;
    samplesEmitted = 0;
  }

  void resolveLayout(const LayoutTarget& requested) {
    ch.assign(static_cast<size_t>(C), ChInfo{});
    LayoutTarget fb = makeBuiltinLayout("7.1.4");
    for (int c = 0; c < C; ++c) {
      Speaker sp;
      if (c < requested.channelCount()) {
        sp = requested.speakers[static_cast<size_t>(c)];
      } else if (c < fb.channelCount()) {
        sp = fb.speakers[static_cast<size_t>(c)];
      } else {
        sp.name = "CH" + std::to_string(c + 1);
        sp.azimuthDeg = 0.0f;
        sp.elevationDeg = 0.0f;
      }
      LayoutTarget::direction(sp, ch[static_cast<size_t>(c)].u);
      ch[static_cast<size_t>(c)].lfe = sp.isLfe;
      ch[static_cast<size_t>(c)].name = sp.name;
      if (sp.isLfe) {
        ch[static_cast<size_t>(c)].weight = 0.0;
      } else if (sp.name == "L" || sp.name == "R" || sp.name == "C") {
        ch[static_cast<size_t>(c)].weight = 1.0;
      } else {
        ch[static_cast<size_t>(c)].weight = 1.41;
      }
    }
  }

  void recomputeIntegrated() {
    if (blockEnergy.empty()) {
      lufsI = -std::numeric_limits<double>::infinity();
      return;
    }
    const double absZ = std::pow(10.0, (kAbsGateLufs - kLoudnessOffset) / 10.0);
    double sumAbs = 0.0;
    int cntAbs = 0;
    for (double z : blockEnergy) {
      if (z >= absZ) {
        sumAbs += z;
        ++cntAbs;
      }
    }
    if (cntAbs == 0) {
      lufsI = -std::numeric_limits<double>::infinity();
      return;
    }
    const double relZ = (sumAbs / static_cast<double>(cntAbs)) * std::pow(10.0, -kRelGateLu / 10.0);
    double sum = 0.0;
    int cnt = 0;
    for (double z : blockEnergy) {
      if (z >= absZ && z >= relZ) {
        sum += z;
        ++cnt;
      }
    }
    if (cnt == 0) {
      lufsI = -std::numeric_limits<double>::infinity();
    } else {
      lufsI = kLoudnessOffset + 10.0 * std::log10(sum / static_cast<double>(cnt));
    }
  }

  void recomputeLra() {
    if (stHistory.size() < 2) {
      lra = std::numeric_limits<double>::quiet_NaN();
      return;
    }
    const double p10 = percentile(stHistory, 10.0);
    const double p95 = percentile(stHistory, 95.0);
    lra = std::max(0.0, p95 - p10);
  }

  void finishHop(std::vector<AnalyzerOutput>& out) {
    ++hopCounter;
    const int slot = (hopCounter - 1) % windowHops;
    for (int c = 0; c < C; ++c) {
      const size_t idx = static_cast<size_t>(slot) * static_cast<size_t>(C) + static_cast<size_t>(c);
      const double oldRaw = rawRing[idx];
      rawRing[idx] = hopRawXX[static_cast<size_t>(c)];
      rawWin[static_cast<size_t>(c)] += hopRawXX[static_cast<size_t>(c)] - oldRaw;

      const double oldK = kRing[idx];
      kRing[idx] = hopKXX[static_cast<size_t>(c)];
      kWin[static_cast<size_t>(c)] += hopKXX[static_cast<size_t>(c)] - oldK;

      peakRing[idx] = hopPeak[static_cast<size_t>(c)];
      tpRing[idx] = hopTP[static_cast<size_t>(c)];
    }
    for (int p = 0; p < pairs; ++p) {
      const size_t idx = static_cast<size_t>(slot) * static_cast<size_t>(pairs) + static_cast<size_t>(p);
      const double old = cdRing[idx];
      cdRing[idx] = hopCD[static_cast<size_t>(p)];
      cdWin[static_cast<size_t>(p)] += hopCD[static_cast<size_t>(p)] - old;
    }
    const int stSlot = (hopCounter - 1) % stHops;
    for (int c = 0; c < C; ++c) {
      const size_t idx = static_cast<size_t>(stSlot) * static_cast<size_t>(C) + static_cast<size_t>(c);
      const double old = stRing[idx];
      stRing[idx] = hopKXX[static_cast<size_t>(c)];
      stWin[static_cast<size_t>(c)] += hopKXX[static_cast<size_t>(c)] - old;
    }
    stFill = std::min(hopCounter, stHops);

    // ---- 门控积分块：400 ms 块 / 100 ms 步进 ----
    if (hopCounter >= windowHops && ((hopCounter - windowHops) % blockHops == 0)) {
      double z = 0.0;
      for (int c = 0; c < C; ++c) {
        z += ch[static_cast<size_t>(c)].weight *
             (kWin[static_cast<size_t>(c)] / static_cast<double>(windowHops * hopSize));
      }
      blockEnergy.push_back(z);
      recomputeIntegrated();
    }

    // ---- 短时响度抽样（LRA）----
    if (hopCounter >= stHops && ((hopCounter - stHops) % stEvery == 0)) {
      double zst = 0.0;
      for (int c = 0; c < C; ++c) {
        zst += ch[static_cast<size_t>(c)].weight *
               (stWin[static_cast<size_t>(c)] / static_cast<double>(stHops * hopSize));
      }
      if (zst > 1e-18) {
        const double l = kLoudnessOffset + 10.0 * std::log10(zst);
        if (l > kAbsGateLufs) stHistory.push_back(l);
      }
      recomputeLra();
    }

    samplesEmitted += hopSize;

    AnalyzerOutput o;
    MeterFrame& f = o.frame;
    f.resizeChannels(C);
    f.ptsUs = basePtsUs + static_cast<int64_t>(std::llround(static_cast<double>(samplesEmitted) * 1e6 /
                                                            static_cast<double>(fs)));
    f.hostTime = baseHostNs + static_cast<int64_t>(std::llround(static_cast<double>(samplesEmitted) * 1e9 /
                                                                 static_cast<double>(fs)));

    const int effHops = std::min(hopCounter, windowHops);
    const int effSamples = effHops * hopSize;

    // 电平
    for (int c = 0; c < C; ++c) {
      const double meanRaw = rawWin[static_cast<size_t>(c)] / static_cast<double>(effSamples);
      f.rmsDb[static_cast<size_t>(c)] =
          meanRaw <= 1e-20 ? kFloorDb : static_cast<float>(10.0 * std::log10(meanRaw));

      double bestPeak = 0.0, bestTp = 0.0;
      for (int k = 0; k < windowHops; ++k) {
        const size_t idx = static_cast<size_t>(k) * static_cast<size_t>(C) + static_cast<size_t>(c);
        if (peakRing[idx] > bestPeak) bestPeak = peakRing[idx];
        if (tpRing[idx] > bestTp) bestTp = tpRing[idx];
      }
      f.peakDb[static_cast<size_t>(c)] = linToDb(bestPeak);
      o.truePeakDb.push_back(computeTruePeakFlag ? linToDb(bestTp) : kFloorDb);
    }

    // 相关矩阵（上三角打包）
    if (computeCorrelationFlag) {
      for (int p = 0; p < pairs; ++p) {
        const int i = pairI[static_cast<size_t>(p)];
        const int j = pairJ[static_cast<size_t>(p)];
        const double denom = std::sqrt(rawWin[static_cast<size_t>(i)] * rawWin[static_cast<size_t>(j)]);
        double r = denom > 1e-24 ? cdWin[static_cast<size_t>(p)] / denom : 0.0;
        r = std::clamp(r, -1.0, 1.0);
        f.corr[static_cast<size_t>(p)] = static_cast<float>(r);
      }
    }

    // 响度
    {
      double z = 0.0;
      for (int c = 0; c < C; ++c)
        z += ch[static_cast<size_t>(c)].weight * (kWin[static_cast<size_t>(c)] / static_cast<double>(effSamples));
      f.lufsM = z > 1e-18 ? static_cast<float>(kLoudnessOffset + 10.0 * std::log10(z))
                          : -std::numeric_limits<float>::infinity();
    }
    if (hopCounter >= stHops) {
      double z = 0.0;
      for (int c = 0; c < C; ++c)
        z += ch[static_cast<size_t>(c)].weight *
             (stWin[static_cast<size_t>(c)] / static_cast<double>(stHops * hopSize));
      f.lufsS = z > 1e-18 ? static_cast<float>(kLoudnessOffset + 10.0 * std::log10(z))
                          : -std::numeric_limits<float>::infinity();
    }
    f.lufsI = static_cast<float>(lufsI);

    // 能量向量 / 扩散度
    double E[3] = {0.0, 0.0, 0.0};
    double P = 0.0;
    for (int c = 0; c < C; ++c) {
      if (ch[static_cast<size_t>(c)].lfe) continue;
      const double g = rawWin[static_cast<size_t>(c)] / static_cast<double>(effSamples);
      P += g;
      for (int a = 0; a < 3; ++a) E[a] += g * static_cast<double>(ch[static_cast<size_t>(c)].u[a]);
    }
    const double Emag = std::sqrt(E[0] * E[0] + E[1] * E[1] + E[2] * E[2]);
    f.energy[0] = static_cast<float>(E[0]);
    f.energy[1] = static_cast<float>(E[1]);
    f.energy[2] = static_cast<float>(E[2]);
    f.diffuseness = P > 1e-20 ? static_cast<float>(std::clamp(1.0 - Emag / P, 0.0, 1.0)) : 0.0f;
    o.totalEnergy = static_cast<float>(P);
    if (Emag > 1e-20 && P > 1e-20) {
      o.azimuthDeg = static_cast<float>(std::atan2(E[0], E[1]) * 180.0 / kPi);
      o.elevationDeg =
          static_cast<float>(std::asin(std::clamp(E[2] / Emag, -1.0, 1.0)) * 180.0 / kPi);
    }

    // HOA 编码（仅 9 个系数）
    o.hoa[0] = o.hoa[1] = o.hoa[2] = o.hoa[3] = o.hoa[4] = 0.0f;
    o.hoa[5] = o.hoa[6] = o.hoa[7] = o.hoa[8] = 0.0f;
    if (computeHoaFlag) {
      double B[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
      for (int c = 0; c < C; ++c) {
        if (ch[static_cast<size_t>(c)].lfe) continue;
        const double g = rawWin[static_cast<size_t>(c)] / static_cast<double>(effSamples);
        const double rms = std::sqrt(g);
        if (rms <= 0.0) continue;
        double Y[9];
        shSecondOrder(ch[static_cast<size_t>(c)].u, Y);
        for (int m = 0; m < 9; ++m) B[m] += rms * Y[m];
      }
      for (int m = 0; m < 9; ++m) o.hoa[m] = static_cast<float>(B[m]);
    }

    o.lra = static_cast<float>(lra);
    out.push_back(std::move(o));
  }

  // 由 Analyzer 同步的开关副本，避免在嵌套 lambda 中反复读外部
  bool computeTruePeakFlag = true;
  bool computeCorrelationFlag = true;
  bool computeHoaFlag = true;
};

Analyzer::Analyzer(const AnalyzerConfig& cfg) : fs_(cfg.sampleRate), channels_(0) {
  impl_ = std::make_unique<Impl>();
  Impl& s = *impl_;
  s.cfg = cfg;
  s.fs = std::max(8000, cfg.sampleRate);
  s.hopSize = std::max(1, s.fs * std::max(1, cfg.hopMs) / 1000);
  const int windowMs = std::max(cfg.hopMs, cfg.windowMs);
  s.windowHops = std::max(1, windowMs / std::max(1, cfg.hopMs));
  s.stHops = std::max(1, std::max(cfg.shortTermMs, windowMs) / std::max(1, cfg.hopMs));
  s.blockHops = std::max(1, 100 / std::max(1, cfg.hopMs)); // 100 ms 步进
  s.stEvery = std::max(1, 1000 / std::max(1, cfg.hopMs));  // 1 s 步进
  s.computeTruePeakFlag = cfg.computeTruePeak;
  s.computeCorrelationFlag = cfg.computeCorrelation;
  s.computeHoaFlag = cfg.computeHoa;

  fs_ = s.fs;
  hopSize_ = s.hopSize;
  windowHops_ = s.windowHops;
  stHops_ = s.stHops;
  blockHops_ = s.blockHops;
  stSampleEveryHops_ = s.stEvery;
  computeTruePeak_ = cfg.computeTruePeak;
  computeCorrelation_ = cfg.computeCorrelation;
  computeHoa_ = cfg.computeHoa;
  layout_ = cfg.layout;

  const int C = std::max(1, cfg.layout.empty() ? 12 : cfg.layout.channelCount());
  channels_ = C;
  s.C = C;

  s.kc = makeKWeightingCoeffs(static_cast<double>(s.fs));
  s.tp = std::make_unique<TruePeakUpsampler4x>(C);

  s.pairI.clear();
  s.pairJ.clear();
  for (int i = 0; i < C; ++i)
    for (int j = i + 1; j < C; ++j) {
      s.pairI.push_back(i);
      s.pairJ.push_back(j);
    }
  s.pairs = static_cast<int>(s.pairI.size());

  const size_t Csz = static_cast<size_t>(C);
  const size_t Psz = static_cast<size_t>(s.pairs);
  s.hopBuf.assign(Csz * static_cast<size_t>(s.hopSize), 0.0f);
  s.hopRawXX.assign(Csz, 0.0);
  s.hopKXX.assign(Csz, 0.0);
  s.hopPeak.assign(Csz, 0.0);
  s.hopTP.assign(Csz, 0.0);
  s.hopCD.assign(Psz, 0.0);

  s.rawRing.assign(static_cast<size_t>(s.windowHops) * Csz, 0.0);
  s.kRing.assign(static_cast<size_t>(s.windowHops) * Csz, 0.0);
  s.peakRing.assign(static_cast<size_t>(s.windowHops) * Csz, 0.0);
  s.tpRing.assign(static_cast<size_t>(s.windowHops) * Csz, 0.0);
  s.cdRing.assign(static_cast<size_t>(s.windowHops) * Psz, 0.0);
  s.stRing.assign(static_cast<size_t>(s.stHops) * Csz, 0.0);
  s.rawWin.assign(Csz, 0.0);
  s.kWin.assign(Csz, 0.0);
  s.cdWin.assign(Psz, 0.0);
  s.stWin.assign(Csz, 0.0);

  s.resolveLayout(layout_);
  s.resetAll();
}

Analyzer::~Analyzer() = default;

void Analyzer::setLayout(const LayoutTarget& layout) {
  layout_ = layout;
  impl_->resolveLayout(layout_);
}

void Analyzer::reset() { impl_->resetAll(); }

void Analyzer::process(const float* const* planar, int frames, int64_t startPtsUs,
                       int64_t startHostTimeNs, std::vector<AnalyzerOutput>& out) {
  Impl& s = *impl_;
  if (!s.hasBase) {
    s.hasBase = true;
    s.basePtsUs = startPtsUs;
    s.baseHostNs = startHostTimeNs;
  }
  const int C = s.C;
  int offset = 0;
  while (offset < frames) {
    const int n = std::min(s.hopSize - s.hopFill, frames - offset);
    const int dst = s.hopFill;

    for (int c = 0; c < C; ++c) {
      const float* x = planar[c] + offset;
      float* hb = s.hopBuf.data() + static_cast<size_t>(c) * static_cast<size_t>(s.hopSize) + dst;
      std::memcpy(hb, x, static_cast<size_t>(n) * sizeof(float));

      double rawSum = s.hopRawXX[static_cast<size_t>(c)];
      double kSum = s.hopKXX[static_cast<size_t>(c)];
      double pk = s.hopPeak[static_cast<size_t>(c)];
      KWeightingState& ks = s.kw[static_cast<size_t>(c)];
      for (int i = 0; i < n; ++i) {
        const double v = static_cast<double>(x[i]);
        rawSum += v * v;
        const double kv = ks.process(v);
        kSum += kv * kv;
        const double av = std::fabs(v);
        if (av > pk) pk = av;
      }
      s.hopRawXX[static_cast<size_t>(c)] = rawSum;
      s.hopKXX[static_cast<size_t>(c)] = kSum;
      s.hopPeak[static_cast<size_t>(c)] = pk;
    }

    if (s.computeTruePeakFlag && s.tp) {
      std::vector<const float*> ptrs(static_cast<size_t>(C));
      std::vector<float> tpPeak(static_cast<size_t>(C), 0.0f);
      for (int c = 0; c < C; ++c) ptrs[static_cast<size_t>(c)] = planar[c] + offset;
      s.tp->process(ptrs.data(), n, tpPeak.data());
      for (int c = 0; c < C; ++c)
        if (static_cast<double>(tpPeak[static_cast<size_t>(c)]) > s.hopTP[static_cast<size_t>(c)])
          s.hopTP[static_cast<size_t>(c)] = static_cast<double>(tpPeak[static_cast<size_t>(c)]);
    }

    if (s.computeCorrelationFlag && s.pairs > 0) {
      for (int i = 0; i < C; ++i) {
        const float* xi = planar[i] + offset;
        for (int j = i + 1; j < C; ++j) {
          const float* xj = planar[j] + offset;
          double acc = 0.0;
          for (int k = 0; k < n; ++k) acc += static_cast<double>(xi[k]) * static_cast<double>(xj[k]);
          // pair index = 与 ic::MeterFrame::corrIndex 相同的行优先打包
          const size_t p = static_cast<size_t>(i * C - i * (i + 1) / 2 + (j - i - 1));
          s.hopCD[p] += acc;
        }
      }
    }

    s.hopFill += n;
    offset += n;
    if (s.hopFill == s.hopSize) {
      s.finishHop(out);
      s.hopFill = 0;
      s.clearHopAccum();
      // 重置 hop 级峰值（clearHopAccum 已清零）
    }
  }
}

void Analyzer::flush(std::vector<AnalyzerOutput>& out) {
  Impl& s = *impl_;
  if (s.hopFill <= 0) return;
  const int need = s.hopSize - s.hopFill;
  std::vector<std::vector<float>> zeros(static_cast<size_t>(s.C),
                                        std::vector<float>(static_cast<size_t>(need), 0.0f));
  std::vector<const float*> ptrs(static_cast<size_t>(s.C));
  for (int c = 0; c < s.C; ++c) ptrs[static_cast<size_t>(c)] = zeros[static_cast<size_t>(c)].data();
  const double samplesAt = static_cast<double>(s.samplesEmitted + s.hopFill);
  const int64_t pts =
      s.hasBase ? s.basePtsUs + static_cast<int64_t>(std::llround(samplesAt * 1e6 / static_cast<double>(s.fs))) : 0;
  const int64_t ht =
      s.hasBase ? s.baseHostNs + static_cast<int64_t>(std::llround(samplesAt * 1e9 / static_cast<double>(s.fs))) : 0;
  process(ptrs.data(), need, pts, ht, out);
}

} // namespace ic::analysis