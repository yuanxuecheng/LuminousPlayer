// M1 码流级 / 容器级 JOC 证据解析单测（EC-3 syncframe 头部 + addbsi + EC3SpecificBox）
#include "lp/eac3_bitstream.h"
#include "lp/ffprobe_probe.h"

#include "ic/media_info.h"

#include "mini_test.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace lp;

namespace {

struct BitWriter {
  std::vector<std::uint8_t> bytes;
  int bitPos = 0;
  void write(std::uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) {
      if (bitPos % 8 == 0) bytes.push_back(0);
      if ((v >> i) & 1u) bytes.back() |= static_cast<std::uint8_t>(1u << (7 - (bitPos % 8)));
      ++bitPos;
    }
  }
  void padToBytes() { while (bitPos % 8 != 0) write(0, 1); }
};

// 合成一个最小 E-AC-3 独立子流 syncframe 头部（音频数据区全 0，仅用于头部解析测试）
// addbsi 模式：0 = addbsie=0；1 = flag=1 + complexity 索引（正常）；2 = flag=1 但只有 1 字节（畸形）；
//              3 = addbsie=1 但 flag=0
std::vector<std::uint8_t> makeFrame(int strmtyp, int substreamid, int acmod, int lfeon, int addbsiMode,
                                    int complexityIndex, int frameSizeBytes = 128) {
  BitWriter w;
  w.write(0x0B77, 16);
  w.write(static_cast<std::uint32_t>(strmtyp), 2);
  w.write(static_cast<std::uint32_t>(substreamid), 3);
  w.write(static_cast<std::uint32_t>(frameSizeBytes / 2 - 1), 11);
  w.write(0, 2); // fscod = 0 → 48 kHz
  w.write(3, 2); // numblkscod = 3 → 6 blocks
  w.write(static_cast<std::uint32_t>(acmod), 3);
  w.write(static_cast<std::uint32_t>(lfeon), 1);
  w.write(16, 5); // bsid = 16（E-AC-3）
  w.write(0, 5);  // dialnorm
  w.write(0, 1);  // compre = 0
  if (strmtyp == 1) w.write(0, 1); // chanmape = 0
  w.write(0, 1);  // mixmdate = 0
  w.write(0, 1);  // infomdate = 0
  if (addbsiMode == 0) {
    w.write(0, 1); // addbsie = 0
  } else if (addbsiMode == 1) {
    w.write(1, 1); // addbsie
    w.write(1, 6); // addbsil = 1 → 2 字节
    w.write(0x01, 8); // 7 reserved + flag_ec3_extension_type_a = 1
    w.write(static_cast<std::uint32_t>(complexityIndex), 8);
  } else if (addbsiMode == 2) {
    w.write(1, 1);
    w.write(0, 6); // addbsil = 0 → 仅 1 字节
    w.write(0x01, 8); // flag=1 但没有索引字节
  } else {
    w.write(1, 1);
    w.write(1, 6);
    w.write(0x00, 8); // flag=0
    w.write(0x00, 8);
  }
  w.padToBytes();
  w.bytes.resize(static_cast<std::size_t>(frameSizeBytes), 0);
  return w.bytes;
}

// ---- 位流补丁工具：向真实 E-AC-3 帧的 addbsi 位置注入 JOC 扩展，同时保持音频数据位不变 ----
inline int getBit(const std::uint8_t* p, std::size_t bit) {
  return (p[bit >> 3] >> (7 - (bit & 7))) & 1;
}

void appendBit(std::vector<std::uint8_t>& out, std::size_t& bitPos, int bit) {
  if (bitPos % 8 == 0) out.push_back(0);
  if (bit) out.back() |= static_cast<std::uint8_t>(1u << (7 - (bitPos % 8)));
  ++bitPos;
}

void appendBits(std::vector<std::uint8_t>& out, std::size_t& bitPos, const std::uint8_t* src, std::size_t fromBit,
                std::size_t count) {
  for (std::size_t i = 0; i < count; ++i) appendBit(out, bitPos, getBit(src, fromBit + i));
}

std::vector<std::uint8_t> readWholeFile(const std::filesystem::path& p) {
  std::vector<std::uint8_t> out;
  std::FILE* f = nullptr;
#ifdef _WIN32
  if (fopen_s(&f, p.string().c_str(), "rb") != 0) f = nullptr;
#else
  f = std::fopen(p.string().c_str(), "rb");
#endif
  if (!f) return out;
  std::fseek(f, 0, SEEK_END);
  const long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (n > 0) {
    out.resize(static_cast<std::size_t>(n));
    out.resize(std::fread(out.data(), 1, out.size(), f));
  }
  std::fclose(f);
  return out;
}

// 把一帧改写成「addbsi 带 JOC 扩展（flag=1, complexity_index=index）」的帧；帧长 +4 字节（frmsiz 同步更新）
std::vector<std::uint8_t> patchFrameWithJoc(const std::uint8_t* frame, int frameBytes, const Ec3Header& h,
                                            int complexityIndex) {
  const int newBytes = frameBytes + 4;
  std::vector<std::uint8_t> out;
  out.reserve(static_cast<std::size_t>(newBytes));
  std::size_t bitPos = 0;
  const std::size_t totalBits = static_cast<std::size_t>(frameBytes) * 8;
  // 0..20：sync(16) + strmtyp(2) + substreamid(3)；21..31：frmsiz(11)
  appendBits(out, bitPos, frame, 0, 21);
  const int newFrmsiz = newBytes / 2 - 1;
  for (int i = 10; i >= 0; --i) appendBit(out, bitPos, (newFrmsiz >> i) & 1);
  // 原始：addbsie 位位于 h.addbsiBitOffset（值为 0）；其后是音频数据
  const std::size_t addbsiePos = static_cast<std::size_t>(h.addbsiBitOffset);
  appendBits(out, bitPos, frame, 32, addbsiePos - 32);
  // 新 addbsi：addbsie=1(1) + addbsil=1(6) + 0x01(8) + complexityIndex(8) = 23 bit
  appendBit(out, bitPos, 1);
  for (int i = 5; i >= 0; --i) appendBit(out, bitPos, (1 >> i) & 1); // addbsil = 1 → 2 字节
  for (int i = 7; i >= 0; --i) appendBit(out, bitPos, (0x01 >> i) & 1);
  for (int i = 7; i >= 0; --i) appendBit(out, bitPos, (complexityIndex >> i) & 1);
  // 原帧音频数据（原 addbsie 位之后直到原帧末尾）
  appendBits(out, bitPos, frame, addbsiePos + 1, totalBits - (addbsiePos + 1));
  // 补齐到新帧长（尾部多出的 10 bit 补 0）
  while (out.size() < static_cast<std::size_t>(newBytes)) out.push_back(0);
  out.resize(static_cast<std::size_t>(newBytes));
  return out;
}

} // namespace

TEST_CASE("M1 / EC-3 syncframe：独立子流头部字段 + addbsi JOC 扩展") {
  const auto frame = makeFrame(0, 0, 7, 1, 1, 12);
  Ec3Header h;
  REQUIRE(parseEc3SyncframeHeader(frame.data(), frame.size(), h));
  CHECK_EQ(h.strmtyp, 0);
  CHECK_EQ(h.substreamid, 0);
  CHECK_EQ(h.frameSizeBytes, 128);
  CHECK_EQ(h.sampleRate, 48000);
  CHECK_EQ(h.numBlocks, 6);
  CHECK_EQ(h.acmod, 7);
  CHECK_EQ(h.lfeon, 1);
  CHECK_EQ(h.bsid, 16);
  CHECK(h.addbsie);
  CHECK_EQ(h.addbsil, 1);
  CHECK(h.flagExtensionTypeA);
  CHECK(h.hasComplexityIndex);
  CHECK_EQ(h.complexityIndex, 12);
}

TEST_CASE("M1 / EC-3 syncframe：无 addbsi / flag=0 / 单字节 addbsi 不判 JOC") {
  {
    const auto frame = makeFrame(0, 0, 7, 1, 0, 0);
    Ec3Header h;
    REQUIRE(parseEc3SyncframeHeader(frame.data(), frame.size(), h));
    CHECK(!h.addbsie);
    CHECK(!h.flagExtensionTypeA);
    CHECK(!h.hasComplexityIndex);
  }
  {
    const auto frame = makeFrame(0, 0, 7, 1, 3, 0);
    Ec3Header h;
    REQUIRE(parseEc3SyncframeHeader(frame.data(), frame.size(), h));
    CHECK(h.addbsie);
    CHECK(!h.flagExtensionTypeA);
  }
  {
    // FFmpeg 已修复的误判场景：addbsi 只有 1 字节且低位为 1，不应读成对象数量
    const auto frame = makeFrame(0, 0, 7, 1, 2, 0);
    Ec3Header h;
    REQUIRE(parseEc3SyncframeHeader(frame.data(), frame.size(), h));
    CHECK(h.flagExtensionTypeA);
    CHECK(!h.hasComplexityIndex);
    CHECK_EQ(h.complexityIndex, -1);
  }
}

TEST_CASE("M1 / scanEc3Stream：跨多帧（独立 + 从属 + 噪声字节）汇总 JOC 证据") {
  std::vector<std::uint8_t> stream;
  stream.push_back(0x00); // 非同步字节
  const auto f0 = makeFrame(0, 0, 7, 1, 0, 0);          // 独立子流 I0，无扩展
  const auto f1 = makeFrame(1, 0, 7, 1, 0, 0);          // 从属子流，无扩展
  const auto f2 = makeFrame(0, 0, 7, 1, 1, 13);         // 独立子流 I0，JOC complexity=13
  stream.insert(stream.end(), f0.begin(), f0.end());
  stream.insert(stream.end(), f1.begin(), f1.end());
  stream.insert(stream.end(), f2.begin(), f2.end());

  const Ec3StreamInfo info = scanEc3Stream(stream.data(), stream.size());
  CHECK_EQ(info.syncFramesParsed, 3);
  CHECK(info.independentHeaderSeen);
  CHECK_EQ(info.bsid, 16);
  CHECK_EQ(info.acmod, 7);
  CHECK_EQ(info.lfeon, 1);
  CHECK(info.jocFlagSeen);
  CHECK(info.hasComplexityIndex);
  CHECK(info.jocConfirmed);
  CHECK_EQ(info.complexityIndex, 13);
  CHECK(!info.jocIndexOutOfRange);
  CHECK(!info.jocFlagWithoutIndex);
}

TEST_CASE("M1 / scanEc3Stream：索引越界（>16）与单字节 addbsi 告警标记") {
  {
    const auto f = makeFrame(0, 0, 7, 1, 1, 17);
    const Ec3StreamInfo info = scanEc3Stream(f.data(), f.size());
    CHECK_EQ(info.syncFramesParsed, 1);
    CHECK(info.jocFlagSeen);
    CHECK(info.hasComplexityIndex);
    CHECK(info.jocIndexOutOfRange);
    CHECK(!info.jocConfirmed);
  }
  {
    const auto f = makeFrame(0, 0, 7, 1, 2, 0);
    const Ec3StreamInfo info = scanEc3Stream(f.data(), f.size());
    CHECK_EQ(info.syncFramesParsed, 1);
    CHECK(info.jocFlagSeen);
    CHECK(info.jocFlagWithoutIndex);
    CHECK(!info.jocConfirmed);
  }
}

TEST_CASE("M1 / EC3SpecificBox（dec3）：标准 5.1 无扩展 / TS 103 420 JOC 扩展") {
  {
    BitWriter w;
    w.write(192, 13); // data_rate
    w.write(0, 3);    // num_ind_sub = 0
    w.write(0, 2);    // fscod
    w.write(16, 5);   // bsid
    w.write(0, 1);    // reserved
    w.write(0, 1);    // asvc
    w.write(0, 3);    // bsmod
    w.write(7, 3);    // acmod = 3/2
    w.write(1, 1);    // lfeon
    w.write(0, 3);    // reserved
    w.write(0, 4);    // num_dep_sub = 0
    w.write(0, 1);    // reserved
    w.padToBytes();
    CHECK_EQ(w.bytes.size(), static_cast<std::size_t>(5));
    Ec3Dec3Box box;
    REQUIRE(parseEc3SpecificBox(w.bytes.data(), w.bytes.size(), box));
    CHECK_EQ(box.dataRate, 192);
    CHECK_EQ(box.numIndSub, 0);
    REQUIRE(box.substreams.size() == 1);
    CHECK_EQ(box.substreams[0].bsid, 16);
    CHECK_EQ(box.substreams[0].acmod, 7);
    CHECK_EQ(box.substreams[0].lfeon, 1);
    CHECK_EQ(box.substreams[0].numDepSub, 0);
    CHECK(!box.extensionFlag);
    CHECK(!box.joc);
    CHECK_EQ(box.complexityIndex, -1);
  }
  {
    // Dolby 公开样例形态：JOC 扩展 flag=1 + complexity_index_type_a=16（载荷 7 字节，盒总长 15）
    BitWriter w;
    w.write(192, 13);
    w.write(0, 3);
    w.write(0, 2);
    w.write(16, 5);
    w.write(0, 1);
    w.write(0, 1);
    w.write(0, 3);
    w.write(7, 3);
    w.write(1, 1);
    w.write(0, 3);
    w.write(0, 4);
    w.write(0, 1);
    w.write(0, 7);  // reserved（扩展首字节高 7 位）
    w.write(1, 1);  // flag_ec3_extension_type_a
    w.write(16, 8); // complexity_index_type_a
    w.padToBytes();
    CHECK_EQ(w.bytes.size(), static_cast<std::size_t>(7));
    Ec3Dec3Box box;
    REQUIRE(parseEc3SpecificBox(w.bytes.data(), w.bytes.size(), box));
    CHECK(box.extensionFlag);
    CHECK(box.hasComplexityIndex);
    CHECK_EQ(box.complexityIndex, 16);
    CHECK(box.joc);
  }
  {
    // Dolby 官方样例《ChID_voices_Atmos_6ch_640kbps_ddp_joc.mp4》的真实 dec3 载荷（7 字节）
    const std::uint8_t raw[] = {0x14, 0x00, 0x20, 0x0F, 0x00, 0x01, 0x10};
    Ec3Dec3Box box;
    REQUIRE(parseEc3SpecificBox(raw, sizeof(raw), box));
    CHECK_EQ(box.dataRate, 640);
    CHECK_EQ(box.numIndSub, 0);
    REQUIRE(box.substreams.size() == 1);
    CHECK_EQ(box.substreams[0].bsid, 16);
    CHECK_EQ(box.substreams[0].acmod, 7);
    CHECK_EQ(box.substreams[0].lfeon, 1);
    CHECK(box.extensionFlag);
    CHECK(box.hasComplexityIndex);
    CHECK_EQ(box.complexityIndex, 16);
    CHECK(box.joc);
  }
  {
    // 带从属子流（5.1.2：num_dep_sub=1，chan_loc 9 bit）后接 JOC 扩展
    BitWriter w;
    w.write(768, 13);
    w.write(0, 3);
    w.write(0, 2);
    w.write(16, 5);
    w.write(0, 1);
    w.write(0, 1);
    w.write(0, 3);
    w.write(7, 3);
    w.write(1, 1);
    w.write(0, 3);
    w.write(1, 4);    // num_dep_sub = 1
    w.write(0x100, 9); // chan_loc（9 bit，顶置）
    w.write(0, 7);    // reserved
    w.write(1, 1);    // flag
    w.write(10, 8);   // complexity_index_type_a = 10
    w.padToBytes();
    Ec3Dec3Box box;
    REQUIRE(parseEc3SpecificBox(w.bytes.data(), w.bytes.size(), box));
    REQUIRE(box.substreams.size() == 1);
    CHECK_EQ(box.substreams[0].numDepSub, 1);
    CHECK_EQ(box.substreams[0].chanLoc, 0x100);
    CHECK(box.joc);
    CHECK_EQ(box.complexityIndex, 10);
  }
}

TEST_CASE("M1 / FfprobeCliProbe：真实 E-AC-3 裸流帧头注入 JOC 扩展 → 码流级确认 hasJOC") {
  const std::string ffmpeg = locateFfmpeg();
  if (ffmpeg.empty()) {
    std::cout << "  (skip: ffmpeg not found in PATH)\n";
    return;
  }
  auto quote = [](const std::string& s) {
    return (s.find(' ') == std::string::npos) ? s : (std::string("\"") + s + "\"");
  };
  const auto dir = std::filesystem::temp_directory_path();
  const auto src = dir / "lp_test_eac3_src.eac3";
  const auto patchedPath = dir / "lp_test_eac3_joc_patched.eac3";
  // 用 ffmpeg 生成一段真实、可解码的 5.1 E-AC-3 裸流（264 kB 左右）
  const std::string gen = quote(ffmpeg) +
                          " -v error -y -f lavfi -i sine=frequency=440:duration=0.4:sample_rate=48000 "
                          "-ac 6 -c:a eac3 -b:a 264k -f eac3 " +
                          quote(src.string());
  if (std::system(gen.c_str()) != 0) {
    std::cout << "  (skip: ffmpeg could not generate reference E-AC-3)\n";
    return;
  }
  const std::vector<std::uint8_t> es = readWholeFile(src);
  REQUIRE(!es.empty());

  // 逐帧注入 JOC addbsi（flag=1, complexity_index_type_a=12）
  std::vector<std::uint8_t> patched;
  std::size_t pos = 0;
  int frameCount = 0;
  while (pos + 6 <= es.size()) {
    Ec3Header h;
    if (!parseEc3SyncframeHeader(es.data() + pos, es.size() - pos, h)) break;
    if (h.addbsiBitOffset > 32 && (h.strmtyp == 0 || h.strmtyp == 2)) {
      const auto pf = patchFrameWithJoc(es.data() + pos, h.frameSizeBytes, h, 12);
      patched.insert(patched.end(), pf.begin(), pf.end());
      // 自检：改写过后的帧仍可被本解析器连续解析
      Ec3Header h2;
      REQUIRE(parseEc3SyncframeHeader(pf.data(), pf.size(), h2));
      CHECK_EQ(h2.frameSizeBytes, h.frameSizeBytes + 4);
      CHECK(h2.flagExtensionTypeA);
      CHECK(h2.hasComplexityIndex);
      CHECK_EQ(h2.complexityIndex, 12);
      pos += static_cast<std::size_t>(h.frameSizeBytes);
      ++frameCount;
    } else {
      // 其余帧原样保留
      patched.insert(patched.end(), es.begin() + static_cast<long>(pos),
                     es.begin() + static_cast<long>(pos + h.frameSizeBytes));
      pos += static_cast<std::size_t>(h.frameSizeBytes);
    }
  }
  REQUIRE(frameCount > 0);
  {
    std::FILE* out = nullptr;
#ifdef _WIN32
    if (fopen_s(&out, patchedPath.string().c_str(), "wb") != 0) out = nullptr;
#else
    out = std::fopen(patchedPath.string().c_str(), "wb");
#endif
    REQUIRE(out != nullptr);
    std::fwrite(patched.data(), 1, patched.size(), out);
    std::fclose(out);
  }

  // 先确认本解析器对补齐后的流给出 JOC 确认
  const Ec3StreamInfo s = scanEc3Stream(patched.data(), patched.size());
  CHECK_EQ(s.syncFramesParsed, frameCount);
  CHECK(s.jocConfirmed);
  CHECK_EQ(s.complexityIndex, 12);

  // 端到端：FfprobeCliProbe = ffprobe 容器/编码参数 + ffmpeg 抽流 + 码流级 addbsi 解析
  FfprobeCliProbe probe;
  const ic::MediaInfo info = probe.probe(patchedPath.string());
  std::error_code ec;
  std::filesystem::remove(src, ec);
  std::filesystem::remove(patchedPath, ec);

  const ic::TrackInfo* a = info.firstAudio();
  REQUIRE(a != nullptr);
  CHECK(a->codec == ic::Codec::Eac3);
  CHECK(a->jocBitstreamChecked);
  CHECK(a->jocBitstreamJoc);
  CHECK(a->hasJOC);
  CHECK_EQ(a->jocComplexityIndex, 12);
  CHECK(!a->jocDec3Present);    // 裸流无容器级 dec3
  CHECK(!a->jocCrossVerified);  // 缺容器级交叉 → 不给 HIGH
  CHECK(info.conf != ic::ProbeConfidence::High);
}