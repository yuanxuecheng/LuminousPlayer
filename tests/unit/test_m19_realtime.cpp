// M19 单测：OpenJOC C ABI 流式实时解码器（真实样片，缺文件/无 ffmpeg 时跳过）
#include "lp/openjoc_stream_decoder.h"

#include "ic/layout.h"
#include "lp/ffprobe_probe.h"

#include "mini_test.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* kRepo = LP_TEST_REPO_ROOT;

bool fileExists(const std::string& p) {
  std::FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  std::fclose(f);
  return true;
}

std::string joinPath(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  if (a.back() == '/' || a.back() == '\\') return a + b;
  return a + "/" + b;
}

struct ReadStats {
  int frames = 0;
  long long firstFrameMs = -1;
  long long totalMs = 0;
  std::vector<double> sumSq;
  std::vector<double> count;
};

// 用流式解码器读取至少 wantSamples 帧（按 12 通道 planar），统计各通道 RMS 与首帧延迟
ReadStats readSome(lp::OpenJocStreamDecoder& dec, int wantSamples, int timeoutMs, bool checkCancel = false) {
  ReadStats rs;
  const int C = dec.outputLayout().channelCount();
  rs.sumSq.assign(static_cast<size_t>(C), 0.0);
  rs.count.assign(static_cast<size_t>(C), 0.0);
  std::vector<std::vector<float>> buf(static_cast<size_t>(C), std::vector<float>(480, 0.0f));
  std::vector<float*> ptrs(static_cast<size_t>(C), nullptr);
  const auto t0 = std::chrono::steady_clock::now();
  (void)checkCancel;
  while (rs.frames < wantSamples) {
    const long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - t0)
                                  .count();
    if (elapsed > timeoutMs) break;
    for (int c = 0; c < C; ++c) ptrs[static_cast<size_t>(c)] = buf[static_cast<size_t>(c)].data();
    const int n = dec.readFrames(ptrs.data(), 480);
    if (n < 0) break;
    if (n == 0) break;
    if (rs.firstFrameMs < 0) {
      rs.firstFrameMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
    }
    rs.frames += n;
    for (int c = 0; c < C; ++c) {
      for (int i = 0; i < n; ++i) {
        const double v = buf[static_cast<size_t>(c)][static_cast<size_t>(i)];
        rs.sumSq[static_cast<size_t>(c)] += v * v;
      }
      rs.count[static_cast<size_t>(c)] += n;
    }
  }
  rs.totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  return rs;
}

double rmsDb(const ReadStats& rs, int ch) {
  if (ch < 0 || ch >= static_cast<int>(rs.sumSq.size()) || rs.count[static_cast<size_t>(ch)] <= 0.0) return -999.0;
  const double ms = rs.sumSq[static_cast<size_t>(ch)] / rs.count[static_cast<size_t>(ch)];
  return 10.0 * std::log10(ms + 1e-30);
}

struct ProbeSetup {
  ic::MediaInfo info;
  ic::TrackInfo track;
  bool ok = false;
};

ProbeSetup probeFile(const std::string& path) {
  ProbeSetup ps;
  if (!fileExists(path)) return ps;
  lp::FfprobeCliProbe prober;
  ps.info = prober.probe(path);
  const ic::TrackInfo* at = ps.info.firstAudio();
  if (!at) return ps;
  ps.track = *at;
  ps.ok = true;
  return ps;
}

} // namespace

TEST_CASE("M19 OpenJOC 流式解码：首帧实时产出，通道标签按语义映射（FL→L，TFL→Ltf，不落到 Ls）") {
  if (!lp::OpenJocStreamDecoder::supported()) return; // 无 C ABI 的构建跳过
  const std::string path =
      joinPath(kRepo, "test-media/atmos/dolby_official_test_tones_7_1_4_TFL_30s_excerpt.mp4");
  ProbeSetup ps = probeFile(path);
  if (!ps.ok) return; // 无样片/ffprobe 的环境跳过

  lp::OpenJocStreamDecoder dec;
  REQUIRE(dec.open(ps.info, ps.track, ic::makeBuiltinLayout("7.1.4")));
  const ic::LayoutTarget& lay = dec.outputLayout();
  REQUIRE(lay.channelCount() == 12);
  CHECK(lay.speakers[0].name == "L");
  CHECK(lay.speakers[1].name == "R");
  CHECK(lay.speakers[2].name == "C");
  CHECK(lay.speakers[3].name == "LFE");
  CHECK(lay.speakers[4].name == "Ls");
  CHECK(lay.speakers[5].name == "Rs");
  CHECK(lay.speakers[6].name == "Lb");
  CHECK(lay.speakers[7].name == "Rb");
  CHECK(lay.speakers[8].name == "Ltf");
  CHECK(lay.speakers[9].name == "Rtf");
  CHECK(lay.speakers[10].name == "Ltr");
  CHECK(lay.speakers[11].name == "Rtr");
  CHECK_EQ(dec.sampleRate(), 48000);

  // 读 1.0 秒：流式解码在打开后应为秒级以内出首帧（不会等待整段 30 秒预渲染）
  const ReadStats rs = readSome(dec, 48000, 6000);
  CHECK(rs.frames >= 48000);
  CHECK(rs.firstFrameMs >= 0 && rs.firstFrameMs < 2000); // 本机实测 ~几十至几百毫秒
  CHECK(rs.totalMs < 5500);
  // OpenJOC 兼容渲染对 Dolby TFL 测试音同时输出 FL(bed) 与 TFL：L（槽 0）与 Ltf（槽 8）都应有信号
  CHECK(rmsDb(rs, 8) > -32.0); // Ltf 实测约 -21.4 dB
  CHECK(rmsDb(rs, 0) > -34.0); // L(bed) 实测约 -23.0 dB
  // 其余通道（尤其 Ls/Rs）必须静音：若标签映射错位，Ls 会错误地收到 TFL 能量
  for (int c : {1, 2, 3, 4, 5, 6, 7, 9, 10, 11}) CHECK(rmsDb(rs, c) < -70.0);

  // 诊断如实标注：流式实时 + 兼容渲染
  auto dg = dec.diagnostics();
  std::string summary, mode;
  {
    std::lock_guard<std::mutex> lk(dg->m);
    summary = dg->summary;
    mode = dg->renderMode;
    CHECK(dg->realtime);
    CHECK_EQ(dg->skippedAccessUnits, 0);
  }
  CHECK(mode == "compatibility");
  CHECK(summary.find("流式实时") != std::string::npos);

  // Seek 10 s：ffmpeg -ss 预卷 0.5 s + 丢弃预卷采样；应迅速出帧且 Ltf 仍有信号
  const auto ts = std::chrono::steady_clock::now();
  dec.seek(10000000);
  const ReadStats rs2 = readSome(dec, 24000, 6000);
  const long long seekMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - ts).count();
  CHECK(rs2.frames >= 24000);
  CHECK(rs2.firstFrameMs >= 0 && rs2.firstFrameMs < 2000);
  CHECK(seekMs < 5500);
  CHECK(rmsDb(rs2, 8) > -32.0);
  CHECK(rmsDb(rs2, 0) > -34.0);
  CHECK(rmsDb(rs2, 4) < -70.0);
}

TEST_CASE("M19 OpenJOC 流式解码：真实 voices 流异常 OAMD 首帧自动 reset 跳过并继续出帧") {
  if (!lp::OpenJocStreamDecoder::supported()) return;
  const std::string path = joinPath(kRepo, "test-media/atmos/dolby_official_voices_ddp_joc_audio.mp4");
  ProbeSetup ps = probeFile(path);
  if (!ps.ok) return;

  lp::OpenJocStreamDecoder dec;
  REQUIRE(dec.open(ps.info, ps.track, ic::makeBuiltinLayout("7.1.4")));
  const ReadStats rs = readSome(dec, 60000, 6000); // 1.25 s（该样片开头约 0.75 s 为数字静音，随后人声进入）
  CHECK(rs.frames >= 60000);
  CHECK(rs.firstFrameMs >= 0 && rs.firstFrameMs < 2000);
  CHECK(dec.skippedAccessUnits() >= 1); // 官方 OTT Kit voices 首 AU 带 reserved OAMD → 类似旧 CLI 跳过
  CHECK(dec.skippedAccessUnits() <= 2);
  bool anyAudio = false;
  for (int c = 0; c < 12; ++c)
    if (rmsDb(rs, c) > -70.0) anyAudio = true;
  CHECK(anyAudio);
  auto dg = dec.diagnostics();
  {
    std::lock_guard<std::mutex> lk(dg->m);
    CHECK(dg->sanitized);
    CHECK(dg->skippedAccessUnits >= 1);
    CHECK(dg->log.find("reset") != std::string::npos);
  }
}