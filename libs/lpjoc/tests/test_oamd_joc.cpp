// OAMD / JOC 解码单元测试（夹具 + 健壮性 + 表结构不变量）。
// 夹具：tests/fixtures/au000000_p11.bin / au000000_p14.bin / au000001_p14.bin（见 README.md）。
#include "lpjoc/oamd_decoder.h"
#include "lpjoc/joc_side_info.h"
#include "lpjoc/lp_joc_decoder.h"
#include "lpjoc/object_renderer.h"
#include "lpjoc/types.h"
#include "lpjoc_test.h"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

std::vector<uint8_t> readFixture(const std::string& name) {
  std::string path = std::string(LPJOC_SOURCE_DIR) + "/tests/fixtures/" + name;
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool allFiniteBounded(const std::vector<float>& v, double bound) {
  for (float x : v) {
    if (!std::isfinite(x)) return false;
    if (std::fabs(x) > bound) return false;
  }
  return true;
}

}  // namespace

LPJOC_TEST(oamd_fixture_au0) {
  const auto raw = readFixture("au000000_p11.bin");
  if (raw.empty()) { std::printf("  SKIP oamd_fixture_au0: fixture missing\n"); return; }
  CHECK_EQ(raw.size(), 50u);
  lpjoc::OamdPayload p;
  CHECK_TRUE(lpjoc::parseOamdPayload(raw.data(), raw.size(), p));
  CHECK_TRUE(p.ok);
  CHECK_EQ(p.objectCount, 12);
  CHECK_EQ(p.elementCount, 1);
  // 硬验证：消费位数 ≈ 400（允许 ≤7 位 padding）。
  CHECK_GE(p.bitsConsumed, 400 - 7);
  CHECK_LE(p.bitsConsumed, 400 + 7);
  CHECK_EQ((int)p.objects.size(), p.objectCount);
  for (const auto& o : p.objects) {
    CHECK_TRUE(o.index >= 0 && o.index < p.objectCount);
  }
  // 本样片 OAMD 程序标志：dyn_only=1 + LFE，对象 0 = LFE 床对象，其余 11 个为动态对象。
  CHECK_TRUE(p.dynObjectOnlyProgram);
  CHECK_TRUE(p.lfePresent);
  CHECK_EQ(p.numBedInstances, 0);
  CHECK_EQ(p.bedObjectCount, 1);
  CHECK_EQ(p.numDynamicObjects, 11);
  CHECK_EQ(p.numIsfObjects, 0);
  CHECK_EQ(p.objects[0].speakerLabel, (int)lpjoc::kSpkLfe);
  for (int j = 1; j < p.objectCount; ++j) CHECK_TRUE(p.objects[j].kind == lpjoc::OamdObjectKind::Dynamic);
  // JOC rows(11) = objectCount(12) − LFE(1)。
  std::vector<int> rows;
  CHECK_TRUE(lpjoc::jocRowObjectMapping(p, 11, rows));
  CHECK_EQ(rows.size(), 11u);
  CHECK_EQ(rows[0], 1);
  CHECK_EQ(rows[10], 11);
  CHECK_FALSE(lpjoc::jocRowObjectMapping(p, 12, rows));
}

// 合成 dyn_object_only_program=0 的 OAMD payload：1 个 5.1 bed 实例（6 个 speaker label：L,R,C,LFE,LSS,RSS）
// + 3 个动态对象 = 8 个对象；验证 bed_channel_assignment_mask 展开、对象顺序（bed→dynamic）、LFE 推出与 JOC 行映射。
LPJOC_TEST(oamd_bed_program_assignment_parsing) {
  struct Bits {
    std::vector<uint8_t> bytes;
    int n = 0;
    void put(uint32_t v, int w) {
      for (int i = w - 1; i >= 0; --i) {
        if (n % 8 == 0) bytes.push_back(0);
        if ((v >> i) & 1u) bytes.back() |= uint8_t(1u << (7 - (n % 8)));
        ++n;
      }
    }
  } b;
  b.put(0, 2);      // oa_md_version_bits = 0
  b.put(8, 5);      // object_count_bits = 8 → object_count = 9（6 bed + 3 dynamic）
  b.put(0, 1);      // b_dyn_object_only_program = 0
  b.put(0b0101, 4); // content_description_mask: bit0 bed、bit2 dynamic
  b.put(0, 1);      // b_bed_object_chan_distribute = 0
  b.put(0, 1);      // b_multiple_bed_instances_present = 0 → 1 个 bed 实例
  b.put(0, 1);      // b_lfe_only = 0
  b.put(1, 1);      // b_standard_chan_assign = 1
  b.put(0b1111000000, 10);  // elements 0..3 = L/R, C, LFE, LSS/RSS → 6 labels
  b.put(2, 5);      // num_dynamic_objects_bits = 2 → 3 个动态对象
  b.put(0, 1);      // reserved_data 位 = 0
  b.put(0, 1);      // b_alternate_object_data_present = 0
  b.put(0, 4);      // oa_element_count_bits = 0（无元素，仅验证 program assignment）
  lpjoc::OamdPayload p;
  CHECK_TRUE(lpjoc::parseOamdPayload(b.bytes.data(), b.bytes.size(), p));
  CHECK_FALSE(p.dynObjectOnlyProgram);
  CHECK_TRUE(p.lfePresent);
  CHECK_EQ(p.objectCount, 9);
  CHECK_EQ(p.numBedInstances, 1);
  CHECK_EQ(p.bedObjectCount, 6);
  CHECK_EQ(p.numDynamicObjects, 3);
  CHECK_EQ(p.numIsfObjects, 0);
  CHECK_EQ((int)p.objects.size(), 9);
  static const int kLabels[6] = {lpjoc::kSpkL, lpjoc::kSpkR, lpjoc::kSpkC,
                                 lpjoc::kSpkLfe, lpjoc::kSpkLss, lpjoc::kSpkRss};
  for (int j = 0; j < 6; ++j) {
    CHECK_TRUE(p.objects[j].kind == lpjoc::OamdObjectKind::Bed);
    CHECK_TRUE(p.objects[j].inBedOrIsf);
    CHECK_EQ(p.objects[j].speakerLabel, kLabels[j]);
    CHECK_FALSE(p.objects[j].hasPosition);  // 床对象无 render info，位置由表 B.10 名义方向补
  }
  for (int j = 6; j < 9; ++j) CHECK_TRUE(p.objects[j].kind == lpjoc::OamdObjectKind::Dynamic);
  // JOC 行 = 非 LFE 对象：bed 的 L,R,C,LSS,RSS（5）+ dynamic（3）= 8 行；LFE（下标 3）旁路。
  std::vector<int> rows;
  CHECK_TRUE(lpjoc::jocRowObjectMapping(p, 8, rows));
  CHECK_EQ(rows.size(), 8u);
  static const int kExpectRows[8] = {0, 1, 2, 4, 5, 6, 7, 8};
  for (int r = 0; r < 8; ++r) CHECK_EQ(rows[r], kExpectRows[r]);
  CHECK_FALSE(lpjoc::jocRowObjectMapping(p, 7, rows));
  CHECK_FALSE(lpjoc::jocRowObjectMapping(p, 9, rows));
}

// 表 B.10 名义方向 → 球坐标；床对象渲染时与目标布局同位硬吸附（单位增益，不泄漏到邻近扬声器）。
LPJOC_TEST(oamd_speaker_positions_and_bed_render) {
  double az = 0, el = 0;
  CHECK_TRUE(lpjoc::oamdSpeakerPosition(lpjoc::kSpkLss, az, el));
  CHECK_NEAR(az, 90.0, 1e-6); CHECK_NEAR(el, 0.0, 1e-6);
  CHECK_TRUE(lpjoc::oamdSpeakerPosition(lpjoc::kSpkLrs, az, el));
  CHECK_NEAR(az, 135.0, 1e-6);
  CHECK_TRUE(lpjoc::oamdSpeakerPosition(lpjoc::kSpkLfh, az, el));
  CHECK_NEAR(az, 45.0, 1e-6); CHECK_NEAR(el, 35.26438968, 1e-4);
  CHECK_TRUE(lpjoc::oamdSpeakerPosition(lpjoc::kSpkL, az, el));
  CHECK_NEAR(az, 45.0, 1e-6);
  CHECK_FALSE(lpjoc::oamdSpeakerPosition(lpjoc::kSpkLfe, az, el));
  CHECK_FALSE(lpjoc::oamdSpeakerPosition(99, az, el));

  // 5.1 bed：L（表 B.10 名义 az=45°，与 7.1.4 FL 30° 点积 cos15°=0.966≥0.94）→ 仅 FL 有输出、增益 1。
  lpjoc::RenderTarget t = lpjoc::makeDefault714();
  lpjoc::ObjectRenderer r(t);
  lpjoc::OamdObject bedL;
  bedL.kind = lpjoc::OamdObjectKind::Bed;
  bedL.inBedOrIsf = true;
  bedL.speakerLabel = lpjoc::kSpkL;
  bedL.hasPosition = true;
  bedL.positionIsCartesian = false;
  CHECK_TRUE(lpjoc::oamdSpeakerPosition(bedL.speakerLabel, bedL.azimuthDeg, bedL.elevationDeg));
  std::vector<float> pcm(16, 0.5f);
  std::vector<std::vector<float>> out(t.speakers.size(), std::vector<float>(16, 0.f));
  std::vector<float*> optr;
  for (auto& v : out) optr.push_back(v.data());
  std::vector<const float*> pptr = {pcm.data()};
  std::vector<lpjoc::OamdObject> meta = {bedL};
  r.render(pptr, 16, meta, optr.data());
  CHECK_NEAR(out[0][0], 0.5, 1e-6);  // FL
  for (size_t ch = 1; ch < out.size(); ++ch) CHECK_NEAR(out[ch][0], 0.0, 1e-7);
}

LPJOC_TEST(joc_fixture_au0) {
  const auto raw = readFixture("au000000_p14.bin");
  if (raw.empty()) { std::printf("  SKIP joc_fixture_au0: fixture missing\n"); return; }
  CHECK_EQ(raw.size(), 109u);
  lpjoc::JocFrame f;
  CHECK_TRUE(lpjoc::parseJocPayload(raw.data(), raw.size(), f));
  CHECK_TRUE(f.ok);
  CHECK_EQ(f.header.dmxConfigIdx, 3);
  CHECK_EQ(f.header.numChannels, 5);
  CHECK_EQ(f.header.numObjects, 11);
  CHECK_EQ(f.header.extConfigIdx, 0);
  CHECK_LE(f.bitsConsumed, 872);
  CHECK_EQ((int)f.objects.size(), f.header.numObjects);
}

LPJOC_TEST(joc_fixture_au1) {
  const auto raw = readFixture("au000001_p14.bin");
  if (raw.empty()) { std::printf("  SKIP joc_fixture_au1: fixture missing\n"); return; }
  CHECK_EQ(raw.size(), 115u);
  lpjoc::JocFrame f;
  CHECK_TRUE(lpjoc::parseJocPayload(raw.data(), raw.size(), f));
  CHECK_TRUE(f.ok);
  CHECK_EQ(f.header.numChannels, 5);
  CHECK_EQ(f.header.numObjects, 11);
}

LPJOC_TEST(joc_decoder_frame_values) {
  const auto raw = readFixture("au000000_p14.bin");
  if (raw.empty()) { std::printf("  SKIP joc_decoder_frame_values: fixture missing\n"); return; }
  lpjoc::JocSideInfoDecoder dec;
  std::vector<float> out;
  lpjoc::JocFrame f;
  CHECK_TRUE(dec.decodeFrame(raw.data(), raw.size(), lpjoc::kMaxQmfTimeslotsPerFrame, out, &f));
  // 11 obj × 5 ch × 24 ts × 64 sb = 84 480 float。
  const std::size_t expect = static_cast<std::size_t>(f.header.numObjects) *
                             f.header.numChannels * lpjoc::kMaxQmfTimeslotsPerFrame *
                             lpjoc::kQmfSubbands;
  CHECK_EQ(out.size(), expect);
  CHECK_EQ(out.size(), 84480u);
  CHECK_TRUE(allFiniteBounded(out, 10.0));
}

LPJOC_TEST(oamd_robustness) {
  std::vector<uint8_t> zeros(64, 0x00), ff(64, 0xFF);
  for (const auto* raw : {&zeros, &ff}) {
    for (std::size_t n = 1; n <= raw->size(); ++n) {
      lpjoc::OamdPayload p;
      lpjoc::parseOamdPayload(raw->data(), n, p);  // 不得崩溃/越界
      CHECK_TRUE(p.objects.size() <= static_cast<std::size_t>(p.objectCount) || p.objectCount == 0);
    }
  }
}

LPJOC_TEST(joc_robustness) {
  std::vector<uint8_t> zeros(64, 0x00), ff(64, 0xFF);
  for (const auto* raw : {&zeros, &ff}) {
    for (std::size_t n = 1; n <= raw->size(); ++n) {
      lpjoc::JocFrame f;
      lpjoc::parseJocPayload(raw->data(), n, f);  // 不得崩溃/越界
      lpjoc::JocSideInfoDecoder dec;
      std::vector<float> out;
      dec.decodeFrame(raw->data(), n, lpjoc::kMaxQmfTimeslotsPerFrame, out);
      for (float x : out) CHECK_TRUE(std::isfinite(x));
    }
  }
}

LPJOC_TEST(table39_mapping_covers_all_subbands) {
  static const int kBands[8] = {1, 3, 5, 7, 9, 12, 15, 23};
  for (int bands : kBands) {
    for (int sb = 0; sb < lpjoc::kQmfSubbands; ++sb) {
      const int pb = lpjoc::detail::sbToParameterBand(bands, sb);
      CHECK_TRUE(pb >= 0 && pb < bands);
    }
  }
}
