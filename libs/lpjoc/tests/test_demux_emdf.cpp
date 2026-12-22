// P 子线硬验证点：EMDF 夹具 + ES 解复用（AU0/AU1 位偏移/长度/bsi/顺序/健壮性）。
// 规范依据：ETSI TS 102 366 V1.4.1 E.1.2 / Annex H。
#include "lpjoc_test.h"

#include "lpjoc/emdf_parser.h"
#include "lpjoc/es_au_demuxer.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

// ---- 极简 SHA-256（测试用，不依赖外部库）----
struct Sha256 {
  uint32_t h[8];
  uint64_t bitLen = 0;
  uint8_t buf[64];
  size_t bufLen = 0;
  static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }
  Sha256() {
    static const uint32_t kH[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::memcpy(h, kH, sizeof(h));
  }
  void block(const uint8_t* p) {
    static const uint32_t k[64] = {
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
      w[i] = (uint32_t(p[i*4]) << 24) | (uint32_t(p[i*4+1]) << 16) |
             (uint32_t(p[i*4+2]) << 8) | uint32_t(p[i*4+3]);
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
      uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
      w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + k[i] + w[i];
      uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
      uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + mj;
      hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
  }
  void update(const uint8_t* data, size_t n) {
    bitLen += n * 8;
    for (size_t i = 0; i < n; ) {
      const size_t take = 64 - bufLen;
      const size_t cp = std::min(take, n - i);
      std::memcpy(buf + bufLen, data + i, cp);
      bufLen += cp; i += cp;
      if (bufLen == 64) { block(buf); bufLen = 0; }
    }
  }
  std::string finish() {
    uint8_t pad[64] = {0x80};
    uint64_t bl = bitLen;
    size_t padLen = (bufLen < 56) ? (56 - bufLen) : (120 - bufLen);
    update(pad, padLen);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = uint8_t(bl >> (56 - i*8));
    update(len, 8);
    char out[65];
    for (int i = 0; i < 8; ++i)
      std::snprintf(out + i*8, 9, "%08x", h[i]);
    out[64] = '\0';
    return std::string(out);
  }
};

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  std::streamoff n = f.tellg();
  f.seekg(0, std::ios::beg);
  out.resize(static_cast<size_t>(n));
  if (n > 0) f.read(reinterpret_cast<char*>(out.data()), n);
  return true;
}

std::string fixturePath(const std::string& name) {
  const char* root = std::getenv("LPJOC_REPO_ROOT");
  if (root && *root) return std::string(root) + "/libs/lpjoc/tests/fixtures/" + name;
  return "libs/lpjoc/tests/fixtures/" + name;
}

std::string excerptPath() {
  const char* env = std::getenv("LPJOC_EXCERPT_ES");
  if (env && *env) return env;
  return "D:/LPWork/scratch/excerpt.es";
}

const char* kP11Sha = "67c6a78e2f6dd62b6c9f79bb8903daf130230624b4e5195d9daee18d0502556d";

}  // namespace

LPJOC_TEST(emdf_fixture_p11_body_sha256) {
  std::vector<uint8_t> body;
  if (!readFile(fixturePath("au000000_p11.bin"), body)) {
    std::printf("  [SKIP] p11 fixture missing\n"); return;
  }
  CHECK_EQ(body.size(), size_t(50));
  Sha256 s; s.update(body.data(), body.size());
  CHECK_EQ(s.finish(), std::string(kP11Sha));
}

LPJOC_TEST(emdf_fixture_p14_lengths) {
  std::vector<uint8_t> p14au0, p14au1;
  const bool ok0 = readFile(fixturePath("au000000_p14.bin"), p14au0);
  const bool ok1 = readFile(fixturePath("au000001_p14.bin"), p14au1);
  if (!ok0 || !ok1) { std::printf("  [SKIP] p14 fixtures missing\n"); return; }
  CHECK_EQ(p14au0.size(), size_t(109));
  CHECK_EQ(p14au1.size(), size_t(115));
}

LPJOC_TEST(es_excerpt_au0_au1_hardpoints) {
  std::vector<uint8_t> es;
  if (!readFile(excerptPath(), es)) {
    std::printf("  [SKIP] excerpt.es not found: %s\n", excerptPath().c_str());
    return;
  }
  CHECK_EQ(es.size(), size_t(946) * 1792u);

  std::vector<lpjoc::AuRecord> aus;
  lpjoc::DemuxStats st;
  std::string err;
  CHECK_TRUE(parseEsStream(es.data(), es.size(), aus, &st, &err));
  CHECK_GE(aus.size(), size_t(2));
  CHECK_EQ(st.badFrames, size_t(0));

  const lpjoc::AuRecord& au0 = aus[0];
  CHECK_EQ(au0.size, size_t(1792));
  CHECK_EQ(au0.skipfldStartBitInFrame, size_t(5887));
  CHECK_EQ(au0.skipfldLenBits, size_t(1424));
  CHECK_EQ(au0.emdfContainerBytes, 178);
  CHECK_TRUE(au0.emdfOk);
  CHECK_EQ(au0.payloads.size(), size_t(2));
  CHECK_EQ(au0.payloads[0].id, 11);
  CHECK_EQ(au0.payloads[1].id, 14);

  const lpjoc::EmdfPayload& p11 = au0.payloads[0];
  CHECK_EQ(p11.data.size(), size_t(50));
  CHECK_EQ(p11.bodyLenBits, size_t(400));
  Sha256 s11; s11.update(p11.data.data(), p11.data.size());
  CHECK_EQ(s11.finish(), std::string(kP11Sha));
  CHECK_FALSE(p11.codecdatae);  // ETSI strict 偏差复现

  const lpjoc::EmdfPayload& p14 = au0.payloads[1];
  CHECK_EQ(p14.data.size(), size_t(109));
  CHECK_EQ(p14.bodyLenBits, size_t(872));
  CHECK_FALSE(p14.codecdatae);

  // bsi 硬验证点
  const lpjoc::SyncframeHeader& h0 = au0.hdr;
  CHECK_EQ(h0.strmtyp, uint8_t(0));
  CHECK_EQ(h0.substreamid, uint8_t(0));
  CHECK_EQ(h0.acmod, uint8_t(7));
  CHECK_TRUE(h0.lfeon);
  CHECK_EQ(h0.bsid, uint8_t(16));
  CHECK_EQ(h0.fscod, uint8_t(0));
  CHECK_EQ(h0.numblkscod, uint8_t(3));
  CHECK_EQ(h0.numBlocks, uint8_t(6));
  CHECK_TRUE(h0.addbsie);
  CHECK_TRUE(h0.flagExtensionTypeA);
  CHECK_TRUE(h0.hasComplexityIndex);
  CHECK_EQ(h0.complexityIndex, 12);

  const lpjoc::AuRecord& au1 = aus[1];
  CHECK_EQ(au1.skipfldStartBitInFrame, size_t(5845));
  CHECK_EQ(au1.skipfldLenBits, size_t(1472));
  CHECK_EQ(au1.emdfContainerBytes, 184);
  CHECK_EQ(au1.payloads.size(), size_t(2));
  CHECK_EQ(au1.payloads[0].id, 11);
  CHECK_EQ(au1.payloads[1].id, 14);
  CHECK_EQ(au1.payloads[1].data.size(), size_t(115));
  CHECK_EQ(au1.payloads[1].bodyLenBits, size_t(920));
}

LPJOC_TEST(es_truncated_stream_no_crash) {
  std::vector<uint8_t> es;
  if (!readFile(excerptPath(), es)) {
    std::printf("  [SKIP] excerpt.es not found\n");
    return;
  }
  // 逐次截断到 1..N 字节，解析器不得崩溃；badFrames 为非负计数。
  for (size_t n = 1; n <= es.size(); n = std::max<size_t>(n + 1, n * 2)) {
    std::vector<lpjoc::AuRecord> aus;
    lpjoc::DemuxStats st;
    std::string err;
    parseEsStream(es.data(), n, aus, &st, &err);
    CHECK_GE(st.badFrames, size_t(0));
    CHECK_EQ(st.syncframes, aus.size());
  }
  // 全零畸形缓冲：不崩溃、返回 false、badFrames 计数合理。
  std::vector<uint8_t> zeros(1792, 0);
  std::vector<lpjoc::AuRecord> aus;
  lpjoc::DemuxStats st;
  std::string err;
  const bool ok = parseEsStream(zeros.data(), zeros.size(), aus, &st, &err);
  CHECK_FALSE(ok);
  CHECK_GE(st.badFrames, size_t(0));
}

// 回归：伪同步字候选解出天文数字 payload_size 时不得按该长度 resize（曾致 probe 卡 80+ 秒）。
LPJOC_TEST(emdf_spurious_candidate_huge_body_rejected) {
  std::vector<uint8_t> bytes;
  size_t nbits = 0;
  auto pushBits = [&](uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) {
      const int bit = static_cast<int>((v >> i) & 1u);
      if ((nbits % 8) == 0) bytes.push_back(0);
      if (bit) bytes.back() |= static_cast<uint8_t>(0x80u >> (nbits % 8));
      ++nbits;
    }
  };
  pushBits(0x5838u, 16);   // emdf_sync
  pushBits(16u, 16);       // container length field
  pushBits(0, 2);          // version
  pushBits(0, 3);          // key_id
  pushBits(14, 5);         // payload_id = JOC
  pushBits(0, 1);          // smploffste
  pushBits(0, 1);          // duratione
  pushBits(0, 1);          // groupide
  pushBits(0, 1);          // codecdatae
  pushBits(1, 1);          // discardUnknownPayload -> 跳过对齐位域
  pushBits(0xFFu, 8); pushBits(1u, 1);   // variable_bits(8)：首组 0xFF 且 read_more=1
  pushBits(0xFFu, 8); pushBits(1u, 1);   // 次组 0xFF 且 read_more=1
  pushBits(0xFFu, 8); pushBits(0u, 1);   // 末组 0xFF 且 read_more=0 → 巨大长度（远超剩余位数）
  lpjoc::EmdfContainer emdf;
  const bool ok = parseEmdfAt(bytes.data(), bytes.size() * 8u, 0, emdf);
  CHECK_FALSE(ok);
  CHECK_FALSE(emdf.ok);
  CHECK_TRUE(emdf.error.find("exceeds") != std::string::npos);
}
