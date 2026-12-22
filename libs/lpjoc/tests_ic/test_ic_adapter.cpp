// lpjoc_ic_tests：ic::IDecoder 适配器（lpjoc::LpJocIcDecoder）单测。
// 框架宏沿用 tests/lpjoc_test.h；不依赖 OpenJOC 源码/二进制。
// 真实 ES 夹具经环境变量 LPJOC_TEST_ES / LPJOC_TEST_BED 覆盖，缺省回退到
// D:/LPWork/scratch/cand/ 下的样片；找不到时对应用例 [SKIP] 并打印原因，不伪造通过。
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "lpjoc_test.h"
#include "lpjoc/lp_joc_ic_decoder.h"

namespace lpjoc_test {
std::vector<TestReg>& registry() {
  static std::vector<TestReg> r;
  return r;
}
}  // namespace lpjoc_test

namespace {

constexpr int kOutCh = 12;  // 7.1.4
constexpr int kChunk = 1536;

using PlanarF = std::vector<std::vector<float>>;

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

struct Fixture {
  std::string esPath;
  std::vector<uint8_t> esBytes;
  std::string bedPath;
  bool hasBed = false;
};

Fixture resolveFixture() {
  Fixture fx;
  const char* envEs = std::getenv("LPJOC_TEST_ES");
  if (envEs != nullptr && *envEs != '\0') {
    fx.esPath = envEs;
    if (!readFile(fx.esPath, fx.esBytes)) fx.esPath.clear();
    const char* envBed = std::getenv("LPJOC_TEST_BED");
    if (envBed != nullptr && *envBed != '\0') {
      fx.bedPath = envBed;
      fx.hasBed = true;
    }
    return fx;
  }
  struct Candidate {
    const char* es;
    const char* bed;
  };
  const Candidate cands[] = {
      {"oj_joc.ec3", "oj_joc.f32"},
      {"ddpmeta_joc.ec3", "ddpmeta_joc.f32"},
      {"oadec_joc512.ec3", "oadec_joc512.f32"},
      {"harletty_joc_1s.eac3", "harletty_joc_1s.f32"},
      {"oadec_authored.ec3", "oadec_authored.f32"},
  };
  const std::string dir = "D:/LPWork/scratch/cand/";
  for (const auto& c : cands) {
    if (readFile(dir + c.es, fx.esBytes)) {
      fx.esPath = dir + c.es;
      fx.bedPath = dir + c.bed;
      fx.hasBed = true;
      return fx;
    }
  }
  return fx;
}

// 床 PCM：裸 f32le 交错（FFmpeg 口径，FL FR FC LFE SL SR），解交织为 planar。
bool loadBed(const std::string& path, int channels, PlanarF& planar,
             std::vector<const float*>& ptr, int& frames) {
  std::vector<uint8_t> bytes;
  if (!readFile(path, bytes)) return false;
  frames = static_cast<int>(bytes.size() / (4u * static_cast<unsigned>(channels)));
  if (frames <= 0) return false;
  const float* raw = reinterpret_cast<const float*>(bytes.data());
  planar.assign(channels, std::vector<float>(frames, 0.f));
  for (int n = 0; n < frames; ++n) {
    for (int c = 0; c < channels; ++c) {
      planar[c][n] = raw[static_cast<size_t>(n) * channels + c];
    }
  }
  ptr.clear();
  for (int c = 0; c < channels; ++c) ptr.push_back(planar[c].data());
  return true;
}

int renderAll(lpjoc::LpJocDecoder& dec, PlanarF& out) {
  out.assign(kOutCh, {});
  std::vector<float*> bp(kOutCh);
  int total = 0;
  for (;;) {
    std::vector<PlanarF::value_type> buf(kOutCh, std::vector<float>(kChunk, 0.f));
    for (int c = 0; c < kOutCh; ++c) bp[c] = buf[c].data();
    const int got = dec.render(bp.data(), kChunk);
    if (got <= 0) break;
    for (int c = 0; c < kOutCh; ++c) {
      out[c].insert(out[c].end(), buf[c].begin(), buf[c].begin() + got);
    }
    total += got;
  }
  return total;
}

int renderAllAdapter(lpjoc::LpJocIcDecoder& dec, PlanarF& out) {
  out.assign(kOutCh, {});
  std::vector<float*> bp(kOutCh);
  int total = 0;
  for (;;) {
    std::vector<PlanarF::value_type> buf(kOutCh, std::vector<float>(kChunk, 0.f));
    for (int c = 0; c < kOutCh; ++c) bp[c] = buf[c].data();
    const int got = dec.readFrames(bp.data(), kChunk);
    if (got <= 0) break;
    for (int c = 0; c < kOutCh; ++c) {
      out[c].insert(out[c].end(), buf[c].begin(), buf[c].begin() + got);
    }
    total += got;
  }
  return total;
}

// a[ch][0..na) 与 b[ch][offsetB..offsetB+na) 的逐样本最大绝对差。
double maxAbsDiff(const PlanarF& a, const PlanarF& b, int offsetB) {
  double d = 0.0;
  const int na = static_cast<int>(a[0].size());
  const int nb = static_cast<int>(b[0].size());
  const int n = std::min(na, nb - offsetB);
  for (int c = 0; c < kOutCh; ++c) {
    for (int i = 0; i < n; ++i) {
      d = std::max<double>(d, std::fabs(a[c][i] - b[c][i + offsetB]));
    }
  }
  return d;
}

}  // namespace

// ------------------------------- 延迟常量 -------------------------------

LPJOC_TEST(adapter_latency_constant) {
  lpjoc::LpJocIcDecoder d;
  CHECK_EQ(d.latencySamples(), lpjoc::LpJocIcDecoder::kQmfLatencySamples);
  CHECK_EQ(d.latencySamples(), 577);
  d.setLatencyCompensation(true);
  CHECK_EQ(d.latencySamples(), 577);  // 补偿开关不改变延迟查询值
}

// --------------------------- 空 ES 错误路径 ---------------------------

LPJOC_TEST(adapter_open_empty_es_fails) {
  lpjoc::LpJocIcDecoder d;
  ic::MediaInfo info;
  ic::TrackInfo track;
  ic::LayoutTarget target;
  CHECK_FALSE(d.open(info, track, target));
  CHECK_FALSE(d.lastError().empty());
  CHECK_EQ(d.readFrames(nullptr, 1024), -1);
}

// -------------- 真实 ES：适配器与直接解码输出一致（无补偿） --------------

LPJOC_TEST(adapter_matches_direct_real_es) {
  Fixture fx = resolveFixture();
  if (fx.esPath.empty()) {
    std::printf("[SKIP] no real ES fixture found (set LPJOC_TEST_ES to an .ec3/.eac3)\n");
    return;
  }

  int bedCh = 6;
  int bedFrames = 0;
  PlanarF bedPlanar;
  std::vector<const float*> bedPtr;
  if (fx.hasBed && !loadBed(fx.bedPath, bedCh, bedPlanar, bedPtr, bedFrames)) {
    std::printf("[SKIP] bed f32 unreadable: %s (carriers treated as silence)\n",
                fx.bedPath.c_str());
    fx.hasBed = false;
  }

  // 直接调用内核解码器。
  lpjoc::LpJocDecoder direct;
  std::string err;
  CHECK_TRUE(direct.open(fx.esBytes.data(), fx.esBytes.size(), bedPtr, bedCh, bedFrames, 48000,
                         &err));
  PlanarF directOut;
  const int nDirect = renderAll(direct, directOut);
  CHECK_TRUE(nDirect > 0);

  // 适配器（默认不做 lead-in 丢弃）。
  lpjoc::LpJocIcDecoder adapter;
  CHECK_TRUE(adapter.openFromFile(fx.esPath, bedPtr.data(), bedCh, bedFrames, 48000, &err));
  CHECK_EQ(adapter.outputLayout().channelCount(), kOutCh);
  CHECK_EQ(adapter.sampleRate(), 48000);
  if (fx.hasBed) {
    CHECK_NEAR(adapter.durationSec(), static_cast<double>(bedFrames) / 48000.0, 1e-3);
  }
  PlanarF adapterOut;
  const int nAdapter = renderAllAdapter(adapter, adapterOut);
  CHECK_EQ(nAdapter, nDirect);

  const double diff = maxAbsDiff(adapterOut, directOut, 0);
  std::printf("[ADAPTER] es=%s frames=%d maxAbsDiff=%.3e\n", fx.esPath.c_str(), nAdapter, diff);
  CHECK_NEAR(diff, 0.0, 1e-5);
}

// ----------- 真实 ES：577 样本延迟补偿后与床/直接输出对齐 -----------

LPJOC_TEST(adapter_latency_compensation_real_es) {
  Fixture fx = resolveFixture();
  if (fx.esPath.empty()) {
    std::printf("[SKIP] no real ES fixture found (set LPJOC_TEST_ES to an .ec3/.eac3)\n");
    return;
  }

  int bedCh = 6;
  int bedFrames = 0;
  PlanarF bedPlanar;
  std::vector<const float*> bedPtr;
  if (fx.hasBed && !loadBed(fx.bedPath, bedCh, bedPlanar, bedPtr, bedFrames)) {
    fx.hasBed = false;
  }

  lpjoc::LpJocDecoder direct;
  std::string err;
  CHECK_TRUE(direct.open(fx.esBytes.data(), fx.esBytes.size(), bedPtr, bedCh, bedFrames, 48000,
                         &err));
  PlanarF directOut;
  const int nDirect = renderAll(direct, directOut);
  CHECK_TRUE(nDirect > 0);

  lpjoc::LpJocIcDecoder adapter;
  adapter.setLatencyCompensation(true);
  CHECK_TRUE(adapter.openFromFile(fx.esPath, bedPtr.data(), bedCh, bedFrames, 48000, &err));
  PlanarF compOut;
  const int nComp = renderAllAdapter(adapter, compOut);

  // 预热丢弃前 577 个输出样本；补偿后帧数 = 直接帧数 − 577。
  CHECK_EQ(nComp, nDirect - lpjoc::LpJocIcDecoder::kQmfLatencySamples);
  const double diff = maxAbsDiff(compOut, directOut, lpjoc::LpJocIcDecoder::kQmfLatencySamples);
  std::printf("[COMPENSATE] frames=%d direct=%d maxAbsDiff(shift 577)=%.3e\n", nComp, nDirect,
              diff);
  CHECK_NEAR(diff, 0.0, 1e-5);
}

int main() {
  auto& reg = lpjoc_test::registry();
  int failedCases = 0;
  for (auto& t : reg) {
    const int before = lpjoc_test::g_failures;
    std::printf("[ RUN  ] %s\n", t.name);
    t.fn();
    const bool ok = (lpjoc_test::g_failures == before);
    if (!ok) ++failedCases;
    std::printf("[ %s ] %s\n", ok ? " OK " : "FAIL", t.name);
  }
  std::printf("\n== lpjoc_ic_tests: %zu test cases, %d checks, %d failures ==\n", reg.size(),
              lpjoc_test::g_checks, lpjoc_test::g_failures);
  std::printf("-- %zu/%zu cases passed --\n", reg.size() - failedCases, reg.size());
  return failedCases == 0 ? 0 : 1;
}
