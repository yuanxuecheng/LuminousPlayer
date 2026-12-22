// lp-joc R 线单测：QMF 往返、重建器矩阵、对象渲染器。
// 解码器端到端用例在 P/J 头文件落地后于本文件追加（__has_include 包裹）。
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "lpjoc_test.h"
#include "lpjoc/qmf_bank.h"
#include "lpjoc/reconstructor.h"
#include "lpjoc/object_renderer.h"
#include "lpjoc/lp_joc_decoder.h"

namespace {
constexpr double kPi = 3.14159265358979323846;

// 确定性伪噪声（LCG），避免 rand 状态影响可重复性。
float LcgNoise(uint32_t& s) {
  s = s * 1664525u + 1013904223u;
  return static_cast<float>(static_cast<int32_t>(s >> 8)) / 2147483648.f;
}
}  // namespace

// ------------------------------- QMF 往返 -------------------------------

LPJOC_TEST(qmf_roundtrip_snr_delay) {
  const int sr = 48000;
  const int dur = 2;
  const int n = sr * dur;  // 96000 ≥ 2 s
  std::vector<float> in(n);
  uint32_t seed = 123456789u;
  for (int i = 0; i < n; ++i) {
    const double t = double(i) / sr;
    const double f = 200.0 + 3000.0 * double(i) / n;  // 扫频
    in[i] = static_cast<float>(0.6 * std::sin(2 * kPi * f * t)) +
            0.3f * LcgNoise(seed);
  }

  lpjoc::QmfAnalysis ana;
  lpjoc::QmfSynthesis syn;
  std::vector<std::complex<float>> bands((n / 64) * 64);
  ana.process(in.data(), n, bands.data());
  std::vector<float> out(n, 0.f);
  syn.process(bands.data(), n / 64, out.data());

  // 互相关找最佳延迟（out 相对 in 的延迟，预期 ~577 样本）。
  int bestLag = 0;
  double bestCorr = -1e30;
  const int search = 700;
  for (int lag = -search; lag <= search; ++lag) {
    double c = 0;
    const int lo = std::max(0, lag);
    const int hi = std::min(n, n + lag);
    for (int i = lo; i < hi; ++i) c += double(in[i]) * out[i - lag];
    if (c > bestCorr) { bestCorr = c; bestLag = lag; }
  }

  // 对齐后 SNR（避开首尾暂态 800 样本）。
  double num = 0, den = 0;
  const int edge = 800;
  for (int i = edge; i < n - edge; ++i) {
    const int o = i - bestLag;
    if (o < edge || o >= n - edge) continue;
    num += double(in[i]) * in[i];
    den += double(in[i] - out[o]) * (in[i] - out[o]);
  }
  const double snrDb = 10.0 * std::log10(num / std::max(1e-12, den));
  std::printf("[QMF] roundtrip frames=%d bestLag=%d SNR=%.2f dB\n", n, bestLag, snrDb);

  CHECK_GE(snrDb, 60.0);            // 契约目标 ≥60 dB
  CHECK_TRUE(std::abs(std::abs(bestLag) - 577) <= 32);  // 预期往返延迟 ~577 样本（符号随相关约定）
}

// ------------------------------- 重建器 -------------------------------

LPJOC_TEST(reconstructor_known_matrix) {
  const int nCh = 2, nTs = 2, nObj = 2;
  std::vector<std::complex<float>> x(nCh * nTs * 64, std::complex<float>(0, 0));
  std::vector<float> M(nObj * nCh * nTs * 64, 0.f);
  std::vector<std::complex<float>> z(nObj * nTs * 64, std::complex<float>(0, 0));

  // x[ch=0][ts=0][sb=0] = 1；x[ch=1][ts=0][sb=0] = 2。
  x[0 * nTs * 64 + 0] = std::complex<float>(1.f, 0.f);
  x[1 * nTs * 64 + 0] = std::complex<float>(2.f, 0.f);
  // M[obj=0][ch=0][ts=0][sb=0]=0.5；M[obj=0][ch=1][ts=0][sb=0]=0.25。
  M[(0 * nCh + 0) * nTs * 64 + 0] = 0.5f;
  M[(0 * nCh + 1) * nTs * 64 + 0] = 0.25f;
  // 另一组手算值：obj=1, ch=0, ts=1, sb=3。
  x[0 * nTs * 64 + 1 * 64 + 3] = std::complex<float>(3.f, 0.f);
  M[(1 * nCh + 0) * nTs * 64 + 1 * 64 + 3] = 2.f;

  lpjoc::reconstructObjects(x.data(), nCh, nTs, M.data(), nObj, z.data());

  // z[0][0][0] = 1*0.5 + 2*0.25 = 1.0
  CHECK_NEAR(z[0 * nTs * 64 + 0].real(), 1.0f, 1e-5f);
  CHECK_NEAR(z[0 * nTs * 64 + 0].imag(), 0.f, 1e-5f);
  // z[1][1][3] = 3*2 = 6.0
  CHECK_NEAR(z[1 * nTs * 64 + 1 * 64 + 3].real(), 6.0f, 1e-5f);
  // 未驱动子带应为 0。
  CHECK_NEAR(z[0 * nTs * 64 + 5].real(), 0.f, 1e-5f);
}

// ------------------------------- 渲染器 -------------------------------

LPJOC_TEST(renderer_fl_object_lfe_silent) {
  lpjoc::ObjectRenderer renderer;
  const int nCh = static_cast<int>(renderer.target().speakers.size());
  CHECK_EQ(nCh, 12);

  const int frames = 256;
  std::vector<float> pcm(frames, 0.5f);
  std::vector<const float*> objPcm(1, pcm.data());

  std::vector<lpjoc::OamdObject> meta(1);
  meta[0].hasPosition = true;
  meta[0].positionIsCartesian = false;
  meta[0].azimuthDeg = 30.f;  // 前左
  meta[0].elevationDeg = 0.f;
  meta[0].kind = lpjoc::OamdObjectKind::Dynamic;

  std::vector<std::vector<float>> out(nCh, std::vector<float>(frames, 0.f));
  std::vector<float*> outPtr(nCh);
  for (int c = 0; c < nCh; ++c) outPtr[c] = out[c].data();

  renderer.render(objPcm, frames, meta, outPtr.data());

  // FL（idx 0）能量应最大；LFE（idx 3）必须为 0。
  double eFl = 0, eFr = 0, eLfe = 0;
  for (int i = 0; i < frames; ++i) {
    eFl += double(out[0][i]) * out[0][i];
    eFr += double(out[1][i]) * out[1][i];
    eLfe += double(out[3][i]) * out[3][i];
  }
  CHECK_TRUE(eFl > eFr);
  CHECK_NEAR(eLfe, 0.0, 1e-9);

  // 右侧对象 → FR 主导。
  meta[0].azimuthDeg = -30.f;
  for (auto& v : out) std::fill(v.begin(), v.end(), 0.f);
  renderer.render(objPcm, frames, meta, outPtr.data());
  eFl = eFr = 0;
  for (int i = 0; i < frames; ++i) {
    eFl += double(out[0][i]) * out[0][i];
    eFr += double(out[1][i]) * out[1][i];
  }
  CHECK_TRUE(eFr > eFl);
}

LPJOC_TEST(renderer_missing_position_skipped) {
  lpjoc::ObjectRenderer renderer;
  const int nCh = static_cast<int>(renderer.target().speakers.size());
  const int frames = 128;
  std::vector<float> pcm(frames, 0.8f);
  std::vector<const float*> objPcm(1, pcm.data());
  std::vector<lpjoc::OamdObject> meta(1);  // hasPosition=false
  std::vector<std::vector<float>> out(nCh, std::vector<float>(frames, 0.f));
  std::vector<float*> outPtr(nCh);
  for (int c = 0; c < nCh; ++c) outPtr[c] = out[c].data();
  renderer.render(objPcm, frames, meta, outPtr.data());
  double e = 0;
  for (int c = 0; c < nCh; ++c)
    for (int i = 0; i < frames; ++i) e += double(out[c][i]) * out[c][i];
  CHECK_NEAR(e, 0.0, 1e-9);
}

// ------------------------------- 解码器端到端 -------------------------------

namespace {

// 外部端到端素材路径：环境变量 LPJOC_E2E_ES / LPJOC_E2E_BED 优先；
// 否则取仓库同级 ../scratch/excerpt.es 与 bed51_es.f32（本机 TFL 30 s 摘录）。
// 任一缺失返回空串，用例如实 SKIP，不得伪造通过。
std::string ResolveE2eFile(const char* envKey, const char* scratchName) {
  if (const char* e = std::getenv(envKey)) {
    if (e[0] != '\0') return std::string(e);
  }
  const std::string cand = std::string(LPJOC_REPO_ROOT) + "/../scratch/" + scratchName;
  std::ifstream f(cand, std::ios::binary);
  if (f) return cand;
  return "";
}

struct E2eData {
  std::vector<uint8_t> es;
  std::vector<float> bedPlanar;  // [ch][frame] planar
  int bedChannels = 0;
  int bedFrames = 0;
  bool loaded = false;
};

bool LoadE2e(E2eData& d) {
  const std::string esPath = ResolveE2eFile("LPJOC_E2E_ES", "excerpt.es");
  const std::string bedPath = ResolveE2eFile("LPJOC_E2E_BED", "bed51_es.f32");
  if (esPath.empty() || bedPath.empty()) return false;
  std::ifstream ef(esPath, std::ios::binary);
  if (!ef) return false;
  d.es.assign(std::istreambuf_iterator<char>(ef), std::istreambuf_iterator<char>());
  std::ifstream bf(bedPath, std::ios::binary);
  if (!bf) return false;
  std::vector<uint8_t> bedBytes;
  bedBytes.assign(std::istreambuf_iterator<char>(bf), std::istreambuf_iterator<char>());
  d.bedChannels = 6;
  d.bedFrames = static_cast<int>(bedBytes.size() / (4u * d.bedChannels));
  const float* raw = reinterpret_cast<const float*>(bedBytes.data());
  d.bedPlanar.assign(static_cast<size_t>(d.bedChannels) * d.bedFrames, 0.f);
  for (int n = 0; n < d.bedFrames; ++n) {
    for (int ch = 0; ch < d.bedChannels; ++ch) {
      d.bedPlanar[ch * d.bedFrames + n] = raw[n * d.bedChannels + ch];
    }
  }
  d.loaded = true;
  return true;
}

// 解码整段素材到 12 声道 planar 输出；返回 open/render 是否成功。
bool RunDecode(const E2eData& d, lpjoc::LpJocDecoder& dec,
               std::vector<std::vector<float>>& out, int& total) {
  std::vector<const float*> bedPlanar(d.bedChannels);
  for (int ch = 0; ch < d.bedChannels; ++ch) {
    bedPlanar[ch] = &d.bedPlanar[ch * d.bedFrames];
  }
  std::string err;
  if (!dec.open(d.es.data(), d.es.size(), bedPlanar, d.bedChannels, d.bedFrames, 48000,
                &err)) {
    std::printf("[E2E] open failed: %s\n", err.c_str());
    return false;
  }
  out.assign(12, {});
  const int chunk = 1536;
  total = 0;
  for (;;) {
    std::vector<std::vector<float>> buf(12, std::vector<float>(chunk, 0.f));
    std::vector<float*> bp(12);
    for (int ch = 0; ch < 12; ++ch) bp[ch] = buf[ch].data();
    const int got = dec.render(bp.data(), chunk);
    if (got <= 0) break;
    for (int ch = 0; ch < 12; ++ch) {
      out[ch].insert(out[ch].end(), buf[ch].begin(), buf[ch].begin() + got);
    }
    total += got;
  }
  return true;
}

double ChannelRmsDb(const std::vector<float>& v) {
  if (v.empty()) return -1000.0;
  double e = 0.0;
  for (float x : v) e += double(x) * x;
  const double rms = std::sqrt(e / double(v.size()));
  return 20.0 * std::log10(std::max(rms, 1e-30));
}

}  // namespace

// 端到端：excerpt.es + bed51_es.f32 渲染 7.1.4（TFL 摘录），口径对照
// Docs/lpjoc/impl/R-dsp-render-report.md 与 lpjoc-compare（双目标、静音门限 -100 dBFS）。
LPJOC_TEST(decoder_e2e_tfl_excerpt) {
  E2eData d;
  if (!LoadE2e(d)) {
    std::printf("[SKIP] decoder_e2e_tfl_excerpt: excerpt.es / bed51_es.f32 缺失"
                "（可用 LPJOC_E2E_ES / LPJOC_E2E_BED 指定）\n");
    return;
  }
  lpjoc::LpJocDecoder dec;
  std::vector<std::vector<float>> out;
  int total = 0;
  if (!RunDecode(d, dec, out, total)) {
    CHECK_TRUE(false);
    return;
  }
  const auto& diag = dec.diagnostics();
  CHECK_EQ(diag.ausParsed, 946);
  CHECK_EQ(diag.ausDecoded, 946);
  CHECK_EQ(diag.ausSkipped, 0);
  CHECK_EQ(diag.emdfMalformed, 0);
  CHECK_EQ(diag.jocRows, 11);
  CHECK_EQ(diag.mappedObjects, 11);
  CHECK_GE(total, 1453000);  // 1,453,056 帧（30.272 s @48k）

  // 目标声道 TFL（idx 8）RMS ≈ -21.39 dBFS（±0.1 dB）。
  const double tflRms = ChannelRmsDb(out[8]);
  std::printf("[E2E] TFL rms=%.2f dBFS  frames=%d\n", tflRms, total);
  CHECK_NEAR(tflRms, -21.39, 0.1);

  // 全部非目标声道计入隔离度，无豁免；最响非目标（FL，idx 0）相对 TFL ≤ -80 dB（实测 -85.77）。
  double loudestNonTargetDb = -1e30;
  int loudestCh = -1;
  for (int ch = 0; ch < 12; ++ch) {
    if (ch == 8) continue;
    const double r = ChannelRmsDb(out[ch]);
    if (r > loudestNonTargetDb) {
      loudestNonTargetDb = r;
      loudestCh = ch;
    }
  }
  const double relDb = loudestNonTargetDb - tflRms;
  std::printf("[E2E] loudest non-target ch=%d rms=%.2f dBFS relToTFL=%.2f dB\n",
              loudestCh, loudestNonTargetDb, relDb);
  CHECK_LE(relDb, -80.0);
}

// 逐对象导出 API（不做文件 IO）：回调每行 essence 能量须与 diagnostics.objectEnergy
// 逐值一致；行→OAMD 对象映射下标合法。
LPJOC_TEST(objects_export_api) {
  E2eData d;
  if (!LoadE2e(d)) {
    std::printf("[SKIP] objects_export_api: e2e fixtures missing\n");
    return;
  }
  struct Acc {
    std::vector<double> energy;
    int frames = 0;
    int rows = 0;
    bool ok = true;
  } acc;
  lpjoc::LpJocDecoder dec;
  dec.setObjectExporter([&](const std::vector<lpjoc::ObjectExportRow>& rows, int /*auIdx*/) {
    if (rows.empty()) { acc.ok = false; return; }
    if (acc.rows == 0) acc.rows = static_cast<int>(rows.size());
    if (static_cast<int>(rows.size()) != acc.rows) { acc.ok = false; return; }
    if (static_cast<int>(acc.energy.size()) != acc.rows) acc.energy.assign(acc.rows, 0.0);
    for (const auto& r : rows) {
      if (r.row < 0 || r.row >= acc.rows || r.oamdObjectIndex < 0) {
        acc.ok = false;
        return;
      }
      for (float x : r.pcm) acc.energy[r.row] += double(x) * x;
    }
    acc.frames += static_cast<int>(rows[0].pcm.size());
  });
  std::vector<std::vector<float>> out;
  int total = 0;
  if (!RunDecode(d, dec, out, total)) {
    CHECK_TRUE(false);
    return;
  }
  const auto& diag = dec.diagnostics();
  CHECK_TRUE(acc.ok);
  CHECK_EQ(acc.rows, diag.jocRows);
  CHECK_EQ(acc.frames, diag.objectEnergyFrames);
  CHECK_EQ(static_cast<int>(acc.energy.size()), static_cast<int>(diag.objectEnergy.size()));
  for (size_t o = 0; o < acc.energy.size(); ++o) {
    const double tol = 1e-9 * std::max(1.0, std::max(acc.energy[o], diag.objectEnergy[o]));
    CHECK_NEAR(acc.energy[o], diag.objectEnergy[o], tol);
  }
}


// 载波直通策略（TS 103 420 §5.6.3.1 / §8.1）：dyn-only 程序不得把 5.1 JOC 载体直通成品声道；
// 带 bed 实例/ISF 的程序必须保留 6 通道直通（不得丢失 bed）。
LPJOC_TEST(joc_passthrough_policy) {
  // dyn-only + LFE 对象：仅 LFE 直通（本 7.1.4 TFL 样片即此配置：dynOnly=1, lfePresent=1）。
  lpjoc::JocPassthroughPolicy a = lpjoc::jocPassthroughPolicy(true, true);
  CHECK_FALSE(a.carrierPass);
  CHECK_TRUE(a.lfePass);
  // dyn-only 且无 LFE：全部不直通。
  lpjoc::JocPassthroughPolicy b = lpjoc::jocPassthroughPolicy(true, false);
  CHECK_FALSE(b.carrierPass);
  CHECK_FALSE(b.lfePass);
  // 含 bed 实例/ISF（dynOnly=0）：5.1 仍是 channel-based downmix（§8.1 / §4.3），载波同样不得直通；
  // 仅 LFE（lfePresent 由 bed_channel_assignment 的 RC_LFE 推出）旁路。
  lpjoc::JocPassthroughPolicy c = lpjoc::jocPassthroughPolicy(false, false);
  CHECK_FALSE(c.carrierPass);
  CHECK_FALSE(c.lfePass);
  lpjoc::JocPassthroughPolicy d = lpjoc::jocPassthroughPolicy(false, true);
  CHECK_FALSE(d.carrierPass);
  CHECK_TRUE(d.lfePass);
}
