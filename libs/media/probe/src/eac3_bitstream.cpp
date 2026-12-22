#include "lp/eac3_bitstream.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace lp {
namespace {

#ifdef _WIN32
// 内部路径为 UTF-8：宽字符打开，支持含中文/空格等路径的 dec3 盒解析。
std::FILE* openUtf8File(const std::string& path, const wchar_t* mode) {
  if (path.empty()) return nullptr;
  const int n = MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0);
  if (n <= 0) return nullptr;
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), w.data(), n);
  return _wfopen(w.c_str(), mode);
}
#else
std::FILE* openUtf8File(const std::string& path, const char* mode) {
  return path.empty() ? nullptr : std::fopen(path.c_str(), mode);
}
#endif

// MSB-first 位读取器（E-AC-3 / EC3SpecificBox 均按 MSB-first 打包）
class BitReader {
public:
  BitReader(const std::uint8_t* data, std::size_t byteCount)
      : data_(data), totalBits_(byteCount * 8u) {}

  std::uint32_t read(int n) {
    if (n <= 0) return 0;
    if (n > 32) n = 32;
    if (pos_ + static_cast<std::size_t>(n) > totalBits_) {
      ok_ = false;
      pos_ = totalBits_;
      return 0;
    }
    std::uint32_t v = 0;
    for (int i = 0; i < n; ++i) {
      const std::size_t bit = pos_ + static_cast<std::size_t>(i);
      v = (v << 1) | ((data_[bit >> 3] >> (7 - (bit & 7))) & 1u);
    }
    pos_ += static_cast<std::size_t>(n);
    return v;
  }

  void skip(std::size_t n) {
    if (pos_ + n > totalBits_) {
      ok_ = false;
      pos_ = totalBits_;
    } else {
      pos_ += n;
    }
  }

  std::size_t remaining() const { return totalBits_ - pos_; }
  std::size_t tell() const { return pos_; }
  bool ok() const { return ok_; }

private:
  const std::uint8_t* data_;
  std::size_t totalBits_;
  std::size_t pos_ = 0;
  bool ok_ = true;
};

std::uint32_t rd32be(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

bool typeIs(const std::uint8_t* fourcc, const char* name) {
  return std::memcmp(fourcc, name, 4) == 0;
}

// ============================ MP4 / MOV 盒遍历 ============================

bool forEachBox(const std::uint8_t* p, std::size_t n,
                const std::function<bool(const std::uint8_t* type, const std::uint8_t* payload,
                                         std::size_t payloadSize)>& fn) {
  std::size_t off = 0;
  while (off + 8 <= n) {
    std::uint64_t size = rd32be(p + off);
    const std::uint8_t* type = p + off + 4;
    std::size_t header = 8;
    if (size == 1) {
      if (off + 16 > n) break;
      size = (static_cast<std::uint64_t>(rd32be(p + off + 8)) << 32) | rd32be(p + off + 12);
      header = 16;
    } else if (size == 0) {
      size = n - off;
    }
    if (size < header || off + size > n) break; // 截断/损坏 → 停止
    if (!fn(type, p + off + header, static_cast<std::size_t>(size - header))) break;
    off += static_cast<std::size_t>(size);
  }
  return true;
}

void collectDec3FromStsdPayload(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  // stsd 是 FullBox：4 字节 version/flags + 4 字节 entry_count，随后是 sample entry 盒
  if (n < 8) return;
  forEachBox(p + 8, n - 8, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (!typeIs(type, "ec-3")) return true;
    if (size < 28) return true;
    // AudioSampleEntry：8 字节 SampleEntry 头 + 8 字节 version/revision/vendor + 12 字节固定字段
    const std::uint16_t version = static_cast<std::uint16_t>((payload[8] << 8) | payload[9]);
    std::size_t childOffset = 28;
    if (version == 1) childOffset += 16;
    else if (version == 2) childOffset += 36;
    if (size <= childOffset) return true;
    forEachBox(payload + childOffset, size - childOffset,
               [&out](const std::uint8_t* t2, const std::uint8_t* p2, std::size_t s2) {
                 if (typeIs(t2, "dec3")) {
                   Ec3Dec3Box box;
                   if (parseEc3SpecificBox(p2, s2, box)) out.push_back(box);
                 }
                 return true;
               });
    return true;
  });
}

void walkStbl(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  forEachBox(p, n, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (typeIs(type, "stsd")) collectDec3FromStsdPayload(payload, size, out);
    return true;
  });
}

void walkMinf(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  forEachBox(p, n, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (typeIs(type, "stbl")) walkStbl(payload, size, out);
    return true;
  });
}

void walkMdia(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  forEachBox(p, n, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (typeIs(type, "minf")) walkMinf(payload, size, out);
    return true;
  });
}

void walkTrak(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  forEachBox(p, n, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (typeIs(type, "mdia")) walkMdia(payload, size, out);
    return true;
  });
}

void walkMoov(const std::uint8_t* p, std::size_t n, std::vector<Ec3Dec3Box>& out) {
  forEachBox(p, n, [&out](const std::uint8_t* type, const std::uint8_t* payload, std::size_t size) {
    if (typeIs(type, "trak")) walkTrak(payload, size, out);
    return true;
  });
}

// ============================ Matroska / EBML ============================

struct EbmlHeader {
  std::uint32_t id = 0;
  std::uint64_t size = 0;
  bool unknownSize = false;
  std::size_t headerBytes = 0;
};

bool parseEbmlHeader(const std::uint8_t* p, std::size_t n, EbmlHeader& h) {
  if (n < 2) return false;
  // ID：保留 marker 位，1..4 字节
  const std::uint8_t b0 = p[0];
  int idLen = 1;
  std::uint8_t mask = 0x80;
  while (idLen <= 4 && (b0 & mask) == 0) { ++idLen; mask >>= 1; }
  if (idLen > 4 || static_cast<std::size_t>(idLen) >= n) return false;
  std::uint32_t id = 0;
  for (int i = 0; i < idLen; ++i) id = (id << 8) | p[i];

  // Size：去掉 marker 位，1..8 字节
  const std::uint8_t s0 = p[idLen];
  int sizeLen = 1;
  mask = 0x80;
  while (sizeLen <= 8 && (s0 & mask) == 0) { ++sizeLen; mask >>= 1; }
  if (sizeLen > 8 || static_cast<std::size_t>(idLen + sizeLen) > n) return false;
  std::uint64_t size = s0 & static_cast<std::uint64_t>(mask - 1);
  std::uint64_t maxValue = static_cast<std::uint64_t>(mask - 1);
  for (int i = 1; i < sizeLen; ++i) {
    size = (size << 8) | p[idLen + i];
    maxValue = (maxValue << 8) | 0xFF;
  }
  const bool allOnes = (size == maxValue);

  h.id = id;
  h.size = size;
  h.unknownSize = allOnes;
  h.headerBytes = static_cast<std::size_t>(idLen + sizeLen);
  return true;
}

void parseTracksPayload(const std::uint8_t* p, std::size_t n, std::vector<std::vector<std::uint8_t>>& out) {
  std::size_t off = 0;
  while (off + 2 <= n) {
    EbmlHeader h;
    if (!parseEbmlHeader(p + off, n - off, h) || h.unknownSize) break;
    const std::size_t payloadOff = off + h.headerBytes;
    if (payloadOff + h.size > n) break;
    if (h.id == 0xAE) { // TrackEntry
      std::string codecId;
      std::vector<std::uint8_t> priv;
      const std::uint8_t* tp = p + payloadOff;
      const std::size_t tn = static_cast<std::size_t>(h.size);
      std::size_t to = 0;
      while (to + 2 <= tn) {
        EbmlHeader e;
        if (!parseEbmlHeader(tp + to, tn - to, e) || e.unknownSize) break;
        const std::size_t po = to + e.headerBytes;
        if (po + e.size > tn) break;
        if (e.id == 0x86) { // CodecID
          codecId.assign(reinterpret_cast<const char*>(tp + po), static_cast<std::size_t>(e.size));
        } else if (e.id == 0x63A2) { // CodecPrivate
          priv.assign(tp + po, tp + po + static_cast<std::size_t>(e.size));
        }
        to = po + static_cast<std::size_t>(e.size);
      }
      if (codecId == "A_EAC3" && !priv.empty()) out.push_back(std::move(priv));
    }
    off = payloadOff + static_cast<std::size_t>(h.size);
  }
}

} // namespace

// ============================ E-AC-3 syncframe ============================

bool parseEc3SyncframeHeader(const std::uint8_t* data, std::size_t size, Ec3Header& out) {
  out = Ec3Header{};
  out.complexityIndex = -1;
  if (!data || size < 6) return false;
  BitReader br(data, size);

  if (br.read(16) != 0x0B77) return false;
  out.strmtyp = static_cast<int>(br.read(2));
  if (out.strmtyp == 3) return false; // 保留值
  out.substreamid = static_cast<int>(br.read(3));
  out.frmsiz = static_cast<int>(br.read(11));
  out.frameSizeBytes = (out.frmsiz + 1) * 2;
  if (out.frameSizeBytes < 8 || size < static_cast<std::size_t>(out.frameSizeBytes)) return false;

  static constexpr int kRateTable[4] = {48000, 44100, 32000, 0};
  static constexpr int kBlocks[4] = {1, 2, 3, 6};
  static constexpr int kFallbackRate[4] = {48000, 44100, 32000, 0};
  out.fscod = static_cast<int>(br.read(2));
  int numblkscod = 3;
  if (out.fscod == 3) {
    const int fscod2 = static_cast<int>(br.read(2));
    if (fscod2 == 3) return false;
    out.sampleRate = kFallbackRate[fscod2] / 2;
  } else {
    out.sampleRate = kRateTable[out.fscod];
    numblkscod = static_cast<int>(br.read(2));
  }
  out.numBlocks = kBlocks[numblkscod];
  out.acmod = static_cast<int>(br.read(3));
  out.lfeon = static_cast<int>(br.read(1));
  out.bsid = static_cast<int>(br.read(5));
  if (out.bsid < 11 || out.bsid > 16) return false; // 非 E-AC-3（AC-3 的 bsid ≤ 10 走另一套语法）
  if (!br.ok()) return false;

  const int channelsForDialnorm = (out.acmod == 0) ? 2 : 1; // 双单声道读两遍对白归一化

  br.read(5); // dialnorm
  if (br.read(1)) br.skip(8); // compre / compr
  if (channelsForDialnorm == 2) {
    br.read(5); // dialnorm2
    if (br.read(1)) br.skip(8); // compr2e / compr2
  }

  if (out.strmtyp == 1) { // 从属子流：chanmape / chanmap
    if (br.read(1)) br.skip(16);
  }

  // ---- mixing metadata（mixmdate）----
  if (br.read(1)) {
    if (out.acmod > 2) {
      br.skip(2); // dmixmod / preferred downmix
      if (out.acmod & 1) br.skip(6); // center mix levels (3 + 3)
      if (out.acmod & 4) br.skip(6); // surround mix levels (3 + 3)
    }
    if (out.lfeon && br.read(1)) br.skip(5); // lfemixlevcode / lfemixlev
    if (out.strmtyp == 0) {                  // 仅独立子流带以下字段
      for (int i = 0; i < channelsForDialnorm; ++i)
        if (br.read(1)) br.skip(6); // program scale factor
      if (br.read(1)) br.skip(6);   // external program scale factor
      const std::uint32_t mix = br.read(2);
      if (mix == 1) br.skip(5);
      else if (mix == 2) br.skip(12);
      else if (mix == 3) {
        const int bytes = (static_cast<int>(br.read(5)) + 2) * 8;
        br.skip(static_cast<std::size_t>(bytes));
      }
      if (out.acmod < 2) { // 单声道/双单声道：pan 信息
        for (int i = 0; i < channelsForDialnorm; ++i)
          if (br.read(1)) br.skip(14); // panmean 8 + paninfo 6
      }
      if (br.read(1)) { // mixing configuration
        for (int i = 0; i < out.numBlocks; ++i)
          if (out.numBlocks == 1 || br.read(1)) br.skip(5);
      }
    }
  }

  // ---- informational metadata（infomdate）----
  if (br.read(1)) {
    br.skip(3); // bsmod
    br.skip(2); // copyrightb, origbs
    if (out.acmod == 2) br.skip(4);  // dsurmod(2) + dheadphone(2)
    if (out.acmod >= 6) br.skip(2);  // dolby_surround_ex_mode（2/2 与 3/2）
    for (int i = 0; i < channelsForDialnorm; ++i)
      if (br.read(1)) br.skip(8); // mixlevel / roomtyp / adconvtyp
    if (out.fscod != 3) br.skip(1); // source sample rate code
    if (out.strmtyp == 0 && out.numBlocks != 6) br.skip(1); // converter sync flag
    if (out.strmtyp == 2 && (out.numBlocks == 6 || br.read(1))) br.skip(6); // original frame size code
  }
  if (!br.ok()) return false;

  // ---- additional bitstream information（addbsi）----
  // ETSI TS 102 366 §4.4.2.31 / TS 103 420 §8.3：
  //   addbsie(1) → 若为 1：addbsil(6) = 字节数-1；随后 addbsi 字节：
  //   首字节 = 7 bit reserved + flag_ec3_extension_type_a(1)；
  //   若 flag=1 且还有下一字节：complexity_index_type_a(8)。
  out.addbsiBitOffset = static_cast<int>(br.tell());
  if (br.read(1)) {
    out.addbsie = true;
    out.addbsil = static_cast<int>(br.read(6));
    const int addbsiBytes = out.addbsil + 1;
    const int first = static_cast<int>(br.read(8));
    out.flagExtensionTypeA = (first & 1) != 0;
    if (out.flagExtensionTypeA && addbsiBytes >= 2) {
      out.complexityIndex = static_cast<int>(br.read(8));
      out.hasComplexityIndex = true;
    }
    // 其余 addbsi 字节与音频数据无关，无需继续读取
  }
  return br.ok();
}

Ec3StreamInfo scanEc3Stream(const std::uint8_t* data, std::size_t size, int maxFrames) {
  Ec3StreamInfo info;
  if (!data || size < 6) return info;
  std::size_t pos = 0;
  int frames = 0;
  while (pos + 6 <= size && frames < maxFrames) {
    if (!(data[pos] == 0x0B && data[pos + 1] == 0x77)) {
      ++pos;
      continue;
    }
    Ec3Header h;
    if (!parseEc3SyncframeHeader(data + pos, size - pos, h)) {
      ++pos; // 伪同步字或截断帧
      continue;
    }
    ++frames;
    ++info.syncFramesParsed;
    if (h.strmtyp == 0 && h.substreamid == 0 && !info.independentHeaderSeen) {
      info.independentHeaderSeen = true;
      info.bsid = h.bsid;
      info.acmod = h.acmod;
      info.lfeon = h.lfeon;
      info.sampleRate = h.sampleRate;
    }
    if (h.flagExtensionTypeA) {
      info.jocFlagSeen = true;
      if (h.hasComplexityIndex) {
        info.hasComplexityIndex = true;
        info.complexityIndex = h.complexityIndex;
        if (h.complexityIndex >= 1 && h.complexityIndex <= 16) info.jocConfirmed = true;
        else info.jocIndexOutOfRange = true;
      } else {
        info.jocFlagWithoutIndex = true;
      }
    }
    pos += static_cast<std::size_t>(h.frameSizeBytes);
  }
  return info;
}

// ============================ EC3SpecificBox ============================

bool parseEc3SpecificBox(const std::uint8_t* data, std::size_t size, Ec3Dec3Box& out) {
  out = Ec3Dec3Box{};
  out.complexityIndex = -1;
  if (!data || size < 2) return false;
  BitReader br(data, size);
  out.dataRate = static_cast<int>(br.read(13));
  out.numIndSub = static_cast<int>(br.read(3));
  for (int i = 0; i <= out.numIndSub; ++i) {
    Ec3Dec3Substream s;
    s.fscod = static_cast<int>(br.read(2));
    s.bsid = static_cast<int>(br.read(5));
    br.skip(1); // reserved（应为 0）
    s.asvc = static_cast<int>(br.read(1));
    s.bsmod = static_cast<int>(br.read(3));
    s.acmod = static_cast<int>(br.read(3));
    s.lfeon = static_cast<int>(br.read(1));
    br.skip(3); // reserved
    s.numDepSub = static_cast<int>(br.read(4));
    if (s.numDepSub > 0) s.chanLoc = static_cast<int>(br.read(9));
    else br.skip(1); // reserved（对应 chan_loc 位的占位）
    if (!br.ok()) return false;
    out.substreams.push_back(s);
  }
  // 可选 JOC 扩展（2 字节，Dolby 官方 DASH/CMAF 流实际布局）：
  //   7 bit reserved（0） + 1 bit flag_ec3_extension_type_a + 8 bit complexity_index_type_a
  // 注意：不是 1+8 直接紧排；官方样例《ChID_voices_Atmos_6ch_640kbps_ddp_joc.mp4》
  // 的 dec3 载荷 7 字节为 14 00 20 0F 00 01 10，末尾 01 10 即 reserved7=0
  // + flag=1 + complexity=16。按 1+8 读会把 flag 误读成 0。
  if (br.remaining() >= 8) {
    br.skip(7);
    out.extensionFlag = br.read(1) != 0;
    if (out.extensionFlag) {
      if (br.remaining() >= 8) {
        out.complexityIndex = static_cast<int>(br.read(8));
        out.hasComplexityIndex = true;
      } else {
        out.flagWithoutIndex = true; // 只有 flag 字节、缺复杂度索引
      }
    }
  }
  out.joc = out.extensionFlag && out.hasComplexityIndex && out.complexityIndex >= 1 && out.complexityIndex <= 16;
  return true;
}

// ============================ 容器定位 ============================

int findDec3BoxesInMp4(const std::string& path, std::vector<Ec3Dec3Box>& out) {
  out.clear();
#ifdef _WIN32
  std::FILE* f = openUtf8File(path, L"rb");
#else
  std::FILE* f = openUtf8File(path, "rb");
#endif
  if (!f) return 0;
  bool ok = false;
  std::uint8_t hdr[16];
  while (true) {
    const long pos = std::ftell(f);
    if (pos < 0) break;
    const std::size_t got = std::fread(hdr, 1, 8, f);
    if (got < 8) break;
    std::uint64_t boxSize = rd32be(hdr);
    const std::uint8_t* type = hdr + 4;
    std::size_t headerSize = 8;
    if (boxSize == 1) {
      if (std::fread(hdr + 8, 1, 8, f) < 8) break;
      boxSize = (static_cast<std::uint64_t>(rd32be(hdr + 8)) << 32) | rd32be(hdr + 12);
      headerSize = 16;
    } else if (boxSize == 0) {
      break; // 一直延伸到文件末尾：不是 moov 就直接结束
    }
    if (boxSize < headerSize) break;
    if (typeIs(type, "moov")) {
      const std::uint64_t payload = boxSize - headerSize;
      constexpr std::uint64_t kMaxMoov = 512ull * 1024ull * 1024ull;
      if (payload > kMaxMoov) break;
      std::vector<std::uint8_t> buf(static_cast<std::size_t>(payload));
      if (std::fread(buf.data(), 1, buf.size(), f) == buf.size()) {
        walkMoov(buf.data(), buf.size(), out);
        ok = true;
      }
      break;
    }
    // 跳到下一个顶层盒
    if (std::fseek(f, pos + static_cast<long>(boxSize), SEEK_SET) != 0) break;
  }
  std::fclose(f);
  (void)ok;
  return static_cast<int>(out.size());
}

int findEac3CodecPrivatesInMkv(const std::string& path, std::vector<std::vector<std::uint8_t>>& out) {
  out.clear();
#ifdef _WIN32
  std::FILE* f = openUtf8File(path, L"rb");
#else
  std::FILE* f = openUtf8File(path, "rb");
#endif
  if (!f) return 0;

  auto readAt = [f](long off, std::uint8_t* dst, std::size_t n) -> bool {
    if (std::fseek(f, off, SEEK_SET) != 0) return false;
    return std::fread(dst, 1, n, f) == n;
  };

  std::fseek(f, 0, SEEK_END);
  const long fileSize = std::ftell(f);
  if (fileSize <= 0) { std::fclose(f); return 0; }

  long pos = 0;
  bool foundTracks = false;
  while (pos < fileSize) {
    std::uint8_t buf[12];
    const std::size_t want = static_cast<std::size_t>(std::min<long>(sizeof(buf), fileSize - pos));
    if (want < 2 || !readAt(pos, buf, want)) break;
    EbmlHeader h;
    if (!parseEbmlHeader(buf, want, h)) break;
    const long payloadPos = pos + static_cast<long>(h.headerBytes);
    if (h.id == 0x1A45DFA3 || h.id == 0x114D9B74) { // EBML 头 / SeekHead：直接跳过
      if (h.unknownSize || payloadPos + static_cast<long>(h.size) > fileSize) break;
      pos = payloadPos + static_cast<long>(h.size);
      continue;
    }
    if (h.id == 0x18538067) { // Segment：进入子元素遍历
      pos = payloadPos;
      continue;
    }
    if (h.id == 0x1654AE6B) { // Tracks
      if (h.unknownSize) break;
      constexpr std::uint64_t kMaxTracks = 64ull * 1024ull * 1024ull;
      if (h.size > kMaxTracks || payloadPos + static_cast<long>(h.size) > fileSize) break;
      std::vector<std::uint8_t> tracks(static_cast<std::size_t>(h.size));
      if (!readAt(payloadPos, tracks.data(), tracks.size())) break;
      parseTracksPayload(tracks.data(), tracks.size(), out);
      foundTracks = true;
      break;
    }
    if (h.id == 0x1F43B675) break; // 先遇到 Cluster 仍未找到 Tracks：放弃（避免流式大文件扫描）
    if (h.unknownSize) break;
    const long next = payloadPos + static_cast<long>(h.size);
    if (next <= pos || next > fileSize) break;
    pos = next;
  }
  std::fclose(f);
  return foundTracks ? static_cast<int>(out.size()) : 0;
}

} // namespace lp