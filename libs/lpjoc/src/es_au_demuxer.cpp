// E-AC-3 基本流解复用实现。
// 规范依据：ETSI TS 102 366 V1.4.1 E.1.2.2 bsi() / E.1.2.3 audfrm() / E.1.2.4 audblk()。
// 说明：本模块只做“头解析 + 走到 skipfld 分支”的轻量遍历，不解码 Mantissa/比特分配。
// 凡需要完整指数/子带边界推导才能确定循环次数的分支，标记 audblkWalkOk=false 并记录原因，
// 不硬猜位；skipfld 位置在遍历不可用时退化为 EMDF syncword(0x5838) 位级扫描兜底。
#include "lpjoc/es_au_demuxer.h"
#include "lpjoc/bitreader.h"
#include "lpjoc/types.h"

namespace lpjoc {

namespace {

constexpr uint16_t kAc3Syncword = 0x0B77u;
constexpr uint16_t kEmdfSyncword = 0x5838u;

uint32_t sampleRateFromFscod(uint8_t fscod) {
  switch (fscod) {
    case 0: return 48000;
    case 1: return 44100;
    case 2: return 32000;
    default: return 0;  // reserved / half-rate
  }
}

uint8_t numBlocksFromCode(uint8_t c) {
  static const uint8_t kBlocks[4] = {1, 2, 3, 6};
  return kBlocks[c & 3u];
}

// 在 [startBit, endBit) 位区间内位级扫描 16-bit 同步字（MSB-first）。
// 找到返回 true 并置 outBit；未找到返回 false。
// 实现：直接按字节滑动 16-bit 窗口，避免逐位构造 BitReader / seek（full.es 23148 帧
// 逐位 BitReader 方案约 5.3B 次位访问，是探针耗时主因）。
bool findSyncword(const uint8_t* data, size_t sizeBytes, size_t startBit, size_t endBit,
                  uint16_t word, size_t& outBit) {
  if (data == nullptr) return false;
  const size_t totalBits = sizeBytes * 8u;
  for (size_t b = startBit; b + 16u <= endBit && b + 16u <= totalBits; ++b) {
    const size_t byte = b >> 3u;
    if (byte + 2u >= sizeBytes) break;
    const unsigned off = static_cast<unsigned>(b & 7u);
    uint32_t v = static_cast<uint32_t>(data[byte]) << 16;
    v |= static_cast<uint32_t>(data[byte + 1]) << 8;
    v |= static_cast<uint32_t>(data[byte + 2]);
    v = (v >> (8u - off)) & 0xFFFFu;
    if (static_cast<uint16_t>(v) == word) {
      outBit = b;
      return true;
    }
  }
  return false;
}

// AC-3 兼容帧（bsid 1..10，如 Blu-ray 夹具中与 E-AC-3 交替出现的 5.1 核心帧）：
// 按 AC-3 头里的 fscod/frmsizecod 求帧长，整帧跳过而不计为坏帧。
// 仅覆盖 fscod=0(48 kHz) 的查表（标准位率表）；其它采样率返回 0 交回原扫描路径。
size_t ac3FrameBytes48k(const uint8_t* data, size_t size, size_t off) {
  if (off + 5u > size) return 0;
  if (data[off] != 0x0Bu || data[off + 1] != 0x77u) return 0;
  const uint8_t b4 = data[off + 4u];
  const uint8_t fscod = (b4 >> 6) & 3u;
  const uint8_t frmsizecod = b4 & 0x3Fu;
  if (fscod != 0u || frmsizecod > 37u) return 0;
  static const uint16_t kKbps[19] = {32,  40,  48,  56,  64,  80,  96,  112,
                                     128, 160, 192, 224, 256, 320, 384, 448,
                                     512, 576, 640};
  // 48 kHz: 帧字节 = bitrate(kbps) * 1000 * 1536 / 48000 / 8 = kbps * 4。
  return static_cast<size_t>(kKbps[frmsizecod >> 1]) * 4u;
}

// bsi() 遍历（E.1.2.2）。成功返回 true，out.bsiOk 置位。
bool walkBsi(BitReader& br, SyncframeHeader& out) {
  const uint32_t sync = br.readBits(16);
  if (!br.ok() || sync != kAc3Syncword) {
    out.error = std::string("bad syncword 0x") + std::to_string(sync);
    return false;
  }
  out.strmtyp = static_cast<uint8_t>(br.readBits(2));
  out.substreamid = static_cast<uint8_t>(br.readBits(3));
  out.frmsiz = static_cast<uint16_t>(br.readBits(11));
  out.fscod = static_cast<uint8_t>(br.readBits(2));
  out.numblkscod = static_cast<uint8_t>(br.readBits(2));
  out.acmod = static_cast<uint8_t>(br.readBits(3));
  out.lfeon = br.readFlag();
  out.bsid = static_cast<uint8_t>(br.readBits(5));
  if (!br.ok()) return false;

  // 与主仓库 lp::eac3_bitstream 一致：bsid 11..16 为 E-AC-3；bsid≤10 是 AC-3，
  // bsi 布局不同，继续读会得到错位的声道/扩展字段，故标记 bsiOk=false 并交由兜底扫描。
  if (out.bsid < 11u || out.bsid > 16u) {
    out.error = std::string("bsid ") + std::to_string(out.bsid) + " not E-AC-3 (11..16)";
    return false;
  }

  out.frameSizeBytes = (static_cast<uint32_t>(out.frmsiz) + 1u) * 2u;
  out.sampleRate = sampleRateFromFscod(out.fscod);
  out.numBlocks = numBlocksFromCode(out.numblkscod);
  out.numSamples = static_cast<uint32_t>(out.numBlocks) * 256u;

  // dialnorm / compre
  br.skipBits(5);  // dialnorm
  const bool compre = br.readFlag();
  if (compre) br.skipBits(8);
  if (out.acmod == 0x0) {
    br.skipBits(5);  // dialnorm2
    const bool compr2e = br.readFlag();
    if (compr2e) br.skipBits(8);
  }
  if (out.strmtyp == 0x1) {
    const bool chanmape = br.readFlag();
    if (chanmape) br.skipBits(16);
  }
  const bool mixmdate = br.readFlag();
  if (mixmdate) {
    if (out.acmod > 0x2) br.skipBits(2);              // dmixmod
    if ((out.acmod & 0x1) && (out.acmod > 0x2)) {    // 三前声道
      br.skipBits(3); br.skipBits(3);
    }
    if (out.acmod & 0x4) {                            // 环绕声道
      br.skipBits(3); br.skipBits(3);
    }
    if (out.lfeon) {
      const bool lfemixlevcode = br.readFlag();
      if (lfemixlevcode) br.skipBits(5);
    }
    if (out.strmtyp == 0x0) {
      const bool pgmscle = br.readFlag();
      if (pgmscle) br.skipBits(6);
      if (out.acmod == 0x0) {
        const bool pgmscl2e = br.readFlag();
        if (pgmscl2e) br.skipBits(6);
      }
      const bool extpgmscle = br.readFlag();
      if (extpgmscle) br.skipBits(6);
      const uint32_t mixdef = br.readBits(2);
      if (mixdef == 0x1) {
        br.skipBits(1); br.skipBits(1); br.skipBits(3);
      } else if (mixdef == 0x2) {
        br.skipBits(12);
      } else if (mixdef == 0x3) {
        // 混合选项 4：嵌套 mixdata 列表，需要 mixdeflen 等推导；本轻量遍历不展开。
        br.skipBits(5);  // mixdeflen
        return false;
      }
      if (out.acmod < 0x2) {
        const bool paninfoe = br.readFlag();
        if (paninfoe) { br.skipBits(8); br.skipBits(6); }
        if (out.acmod == 0x0) {
          const bool paninfo2e = br.readFlag();
          if (paninfo2e) { br.skipBits(8); br.skipBits(6); }
        }
      }
      const bool frmmixcfginfoe = br.readFlag();
      if (frmmixcfginfoe) {
        if (out.numblkscod == 0x0) {
          br.skipBits(5);
        } else {
          for (uint8_t blk = 0; blk < out.numBlocks; ++blk) {
            const bool e = br.readFlag();
            if (e) br.skipBits(5);
          }
        }
      }
    }
  }
  const bool infomdate = br.readFlag();
  if (infomdate) {
    br.skipBits(3);  // bsmod
    br.skipBits(1);  // copyrightb
    br.skipBits(1);  // origbs
    if (out.acmod == 0x2) { br.skipBits(2); br.skipBits(2); }
    if (out.acmod >= 0x6) br.skipBits(2);
    const bool audprodie = br.readFlag();
    if (audprodie) { br.skipBits(5); br.skipBits(2); br.skipBits(1); }
    if (out.acmod == 0x0) {
      const bool audprodi2e = br.readFlag();
      if (audprodi2e) { br.skipBits(5); br.skipBits(2); br.skipBits(1); }
    }
    if (out.fscod < 0x3) br.skipBits(1);  // sourcefscod
  }
  if (out.strmtyp == 0x0 && out.numblkscod != 0x3) br.skipBits(1);  // convsync
  if (out.strmtyp == 0x2) {
    const bool blkid = br.readFlag();
    if (blkid) br.skipBits(6);
  }

  // addbsi（E.1.2.2 末段；TS 103 420 §8.3 扩展布局）。
  out.addbsie = br.readFlag();
  if (out.addbsie) {
    out.addbsil = static_cast<uint8_t>(br.readBits(6));
    const int chunks = out.addbsil + 1;
    for (int i = 0; i < chunks; ++i) {
      if (i == 0) {
        br.skipBits(7);  // reserved
        out.flagExtensionTypeA = br.readFlag();
        if (out.flagExtensionTypeA) {
          out.complexityIndex = static_cast<int>(br.readBits(8));
          out.hasComplexityIndex = true;
          ++i;  // 复杂度索引占用下一 chunk
        }
      } else {
        br.skipBits(8);
      }
    }
  }
  return br.ok();
}

}  // namespace

bool parseSyncframeHeader(const uint8_t* data, size_t size, SyncframeHeader& out) {
  out = SyncframeHeader{};
  if (data == nullptr || size < 2) return false;
  BitReader br(data, size);
  out.bsiOk = walkBsi(br, out);
  return out.bsiOk;
}

bool parseEsStream(const uint8_t* data, size_t size, std::vector<AuRecord>& out,
                   DemuxStats* stats, std::string* error) {
  out.clear();
  DemuxStats st;
  if (data == nullptr || size == 0) {
    if (error) *error = "null/empty es";
    return false;
  }

  size_t pos = 0;
  while (pos < size) {
    // 字节对齐搜索同步字。
    size_t syncBit = 0;
    if (!findSyncword(data, size, pos * 8u, size * 8u, kAc3Syncword, syncBit)) break;
    const size_t frameOff = syncBit / 8u;

    SyncframeHeader hdr;
    BitReader br(data + frameOff, size - frameOff);
    const bool hdrOk = walkBsi(br, hdr);
    if (!hdrOk || hdr.frameSizeBytes == 0 || frameOff + hdr.frameSizeBytes > size) {
      if (!hdrOk && hdr.bsid >= 1u && hdr.bsid <= 10u) {
        const size_t ac3Bytes = ac3FrameBytes48k(data, size, frameOff);
        if (ac3Bytes > 0 && frameOff + ac3Bytes <= size) {
          ++st.ac3Skipped;
          pos = frameOff + ac3Bytes;
          continue;
        }
      }
      ++st.badFrames;
      pos = frameOff + 2u;
      continue;
    }

    AuRecord rec;
    rec.offset = frameOff;
    rec.size = hdr.frameSizeBytes;
    rec.hdr = hdr;

    // 轻量遍历 audfrm() + audblk() 到 skipfld 分支。
    // 当前实现覆盖常见 3/2 + LFE、6-block 路径；遇到需指数/子带边界推导的分支即中止遍历，
    // 置 audblkWalkOk=false 并记录原因，随后用 EMDF syncword 位级扫描兜底定位。
    // TODO(P): 完整 audfrm/audblk 状态遍历（cplinu/expstr/spx/band 边界）。
    rec.walkReason = "audblk walk not yet certified; EMDF syncword scan fallback";
    const size_t frameStartBit = frameOff * 8u;
    const size_t frameEndBit = frameStartBit + rec.size * 8u;
    // 兜底扫描：0x5838 可能偶然出现在音频数据中（摘录 946 AU 中 1 帧出现伪同步字）。
    // 帧内可能先出现与本解码无关的合法 EMDF 容器（如仅含 payload 4 的元数据），因此优先选含
    // OAMD(11)/JOC(14) 且长度一致的候选；若整帧都没有含 11/14 的一致容器，再退回首个一致容器。
    // 摘录/全片实测：23148/23148 AU 都能找到唯一有效候选（见 test_demux_emdf.cpp）。
    size_t searchFrom = frameStartBit;
    bool emdfAccepted = false;
    size_t firstCandidateBit = 0;
    bool haveFirstCandidate = false;
    EmdfContainer fallbackContainer;
    size_t fallbackBit = 0;
    bool haveFallback = false;
    for (;;) {
      size_t emdfBit = 0;
      if (!findSyncword(data, size, searchFrom, frameEndBit, kEmdfSyncword, emdfBit)) break;
      if (!haveFirstCandidate) { haveFirstCandidate = true; firstCandidateBit = emdfBit; }
      EmdfContainer emdf;
      // totalBits 限定到帧末：伪候选的 payload 长度校验以帧内可用位为界，避免把后续整片当容器解析。
      if (parseEmdfAt(data, frameEndBit, emdfBit, emdf) && emdf.ok && !emdf.payloads.empty() &&
          emdf.containerBytes > 0 && emdfBit + static_cast<size_t>(emdf.containerBytes) * 8u <= frameEndBit) {
        // 容器长度一致性校验：解析实际消费的位数不得超过 emdf_container_length 声明的容器大小。
        // 音频/尾数数据中可能偶然出现 0x5838 伪同步字；其解析出的 payload 长度会远超声明容器，
        // 若不校验会把伪候选误当成 skipfld（full.es AU#15335 实测：伪同步字声明 111B 容器，
        // 却解出 1165B 载荷、消费 9418 bit；真实 EMDF 在其后 5913 bit，p11=50B + p14=104B）。
        const size_t containerBits = static_cast<size_t>(emdf.containerBytes) * 8u;
        bool containerConsistent = emdf.consumedBits <= containerBits + 16u;
        size_t payloadBodyBits = 0;
        bool hasRelevant = false;
        for (const auto& pl : emdf.payloads) {
          payloadBodyBits += pl.bodyLenBits;
          if (pl.id == kEmdfPayloadIdOamd || pl.id == kEmdfPayloadIdJoc) hasRelevant = true;
        }
        if (payloadBodyBits > containerBits) containerConsistent = false;
        // 其它合法 EMDF 载荷（1/2/4/8 等）不拒绝：含 11/14 直接采纳，否则留作一致回退候选。
        if (containerConsistent) {
          if (hasRelevant) {
            rec.skipfldFound = true;
            rec.skipfldStartBitInFrame = emdfBit - frameStartBit;
            rec.emdfOk = emdf.ok;
            rec.emdfContainerBytes = emdf.containerBytes;
            rec.skipfldLenBits = static_cast<size_t>(emdf.containerBytes) * 8u;
            rec.payloads = std::move(emdf.payloads);
            emdfAccepted = true;
            break;
          }
          if (!haveFallback) {
            haveFallback = true;
            fallbackBit = emdfBit;
            fallbackContainer = std::move(emdf);
          }
        }
      }
      searchFrom = emdfBit + 1u;
    }
    if (!emdfAccepted && haveFallback) {
      rec.skipfldFound = true;
      rec.skipfldStartBitInFrame = fallbackBit - frameStartBit;
      rec.emdfOk = true;
      rec.emdfContainerBytes = fallbackContainer.containerBytes;
      rec.skipfldLenBits = static_cast<size_t>(fallbackContainer.containerBytes) * 8u;
      rec.payloads = std::move(fallbackContainer.payloads);
      emdfAccepted = true;
    }
    if (!emdfAccepted && haveFirstCandidate) {
      // 没有有效候选：报告第一个同步字位置的解析结果便于诊断。
      rec.skipfldFound = true;
      rec.skipfldStartBitInFrame = firstCandidateBit - frameStartBit;
      EmdfContainer emdf;
      const bool parsed = parseEmdfAt(data, frameEndBit, firstCandidateBit, emdf);
      rec.emdfOk = parsed && emdf.ok;
      rec.emdfContainerBytes = emdf.containerBytes;
      rec.skipfldLenBits = static_cast<size_t>(emdf.containerBytes) * 8u;
      rec.payloads = std::move(emdf.payloads);
      if (!emdf.error.empty()) rec.emdfError = emdf.error;
      // 依赖子流（strmtyp != 0，如 Blu-ray AC-3 core + E-AC-3 dependent substream）的 EMDF
      // 容器可拆散在帧内多个 skip field 中（ddpmeta corpus: joc_bluray 15/16、jocbd 10/16 跨字段）。
      // 当前 demux 不做 skip field 拼接：识别为该结构变体，不误判为畸形容器。
      const bool fitsFrame = emdf.containerBytes > 0 &&
                             firstCandidateBit + static_cast<size_t>(emdf.containerBytes) * 8u <= frameEndBit;
      if (hdr.strmtyp != 0u && fitsFrame) {
        rec.emdfFragmented = true;
        rec.emdfError = "EMDF container spans multiple skip fields (Blu-ray dependent substream); "
                        "cross-skip concatenation not implemented";
        ++st.emdfFragmented;
      } else {
        ++st.emdfMalformed;
      }
    } else if (!haveFirstCandidate) {
      ++st.skipfldMissing;
    }

    if (rec.skipfldFound) ++st.skipfldFound;
    ++st.syncframes;
    st.totalBytes += rec.size;
    out.push_back(std::move(rec));
    pos = frameOff + hdr.frameSizeBytes;
  }

  if (stats) *stats = st;
  if (error && out.empty()) *error = "no syncframe parsed";
  return !out.empty();
}

}  // namespace lpjoc
