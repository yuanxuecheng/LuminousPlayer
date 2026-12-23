#pragma once
// M1 码流级 / 容器级 JOC 证据解析（PRD §6.1.1 三级交叉验证的第 1、2 步）
//
// 规范依据：
//   - E-AC-3 syncframe 头部 + addbsi 扩展：ETSI TS 102 366 §4.3.2 / §4.4.2.31；
//     JOC 扩展语义：ETSI TS 103 420 §8.3（addbsi 首字节低 1 位 = flag_ec3_extension_type_a，
//     其后 8 位 = complexity_index_type_a，取值 1..16 = bed/ISF/动态对象总数）。
//   - EC3SpecificBox（MP4 'dec3' 盒载荷 / Matroska A_EAC3 CodecPrivate）：
//     ETSI TS 102 366 Annex F + ETSI TS 103 420 Annex C（独立子流条目之后可选
//     flag_ec3_extension_type_a(1) + complexity_index_type_a(8)）。
//
// 说明：解析器只读取每个 syncframe 的头部（bitstream info 段），不做音频数据解码，
// 也不深入 EMDF 载荷（EMDF/OAMD/JOC 重建数据属于自研 LP-JOC 内核的范围）。
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lp {

// ---- EC-3 syncframe 头部（bitstream info 段）----
struct Ec3Header {
  int strmtyp = 0;         // 0 独立子流 / 1 从属子流 / 2 AC-3 转换
  int substreamid = 0;
  int frmsiz = 0;          // 11 bit 原始字段
  int frameSizeBytes = 0;  // (frmsiz + 1) * 2
  int fscod = 0;
  int sampleRate = 0;
  int numBlocks = 0;       // 1 / 2 / 3 / 6
  int acmod = 0;           // 声道模式（bit 0 = 3 front，bit 2 = surround）
  int lfeon = 0;
  int bsid = 0;            // E-AC-3 = 16（本解析器接受 11..16）
  bool addbsie = false;    // 是否存在 additional bitstream information
  int addbsil = 0;         // addbsi 字节数 - 1
  bool flagExtensionTypeA = false; // addbsi 首字节最低位
  bool hasComplexityIndex = false; // 存在 flag 且其后确有 8 bit complexity_index_type_a
  int complexityIndex = -1;        // 0..255；未知 -1
  int addbsiBitOffset = -1;        // addbsie 位在帧内的 bit 偏移（从帧首 MSB 起算）；未到达为 -1
};

// 解析从 data 起始的单个 E-AC-3 syncframe 头部。
// 需要 size >= 6 且完整帧（frameSizeBytes）在缓冲内；成功返回 true。
bool parseEc3SyncframeHeader(const std::uint8_t* data, std::size_t size, Ec3Header& out);

// 在连续的 E-AC-3 字节流（裸流或从容器抽出的若干 access unit）里扫描 syncframe，
// 汇总 JOC 扩展证据。
struct Ec3StreamInfo {
  int syncFramesParsed = 0;
  bool independentHeaderSeen = false; // 是否见到 strmtyp=0 substreamid=0 的帧
  int bsid = 0;
  int acmod = 0;
  int lfeon = 0;
  int sampleRate = 0;
  bool jocFlagSeen = false;        // 任一帧 addbsi 里 flag_ec3_extension_type_a = 1
  bool hasComplexityIndex = false; // 且读到 8 bit 索引
  int complexityIndex = -1;
  bool jocConfirmed = false;       // flag + 索引在 1..16（ETSI TS 103 420 §8.3.2.2）
  bool jocIndexOutOfRange = false; // flag + 索引存在但不在 1..16（畸形/非规范）
  bool jocFlagWithoutIndex = false; // flag=1 但 addbsi 只有 1 字节（FFmpeg 已知误判场景，不判 JOC）
};

Ec3StreamInfo scanEc3Stream(const std::uint8_t* data, std::size_t size, int maxFrames = 96);

// ---- EC3SpecificBox（'dec3' 载荷 / Matroska A_EAC3 CodecPrivate）----
struct Ec3Dec3Substream {
  int fscod = 0;
  int bsid = 0;
  int asvc = 0;
  int bsmod = 0;
  int acmod = 0;
  int lfeon = 0;
  int numDepSub = 0;
  int chanLoc = 0; // numDepSub == 0 时为 0
};

struct Ec3Dec3Box {
  int dataRate = 0;
  int numIndSub = 0;
  std::vector<Ec3Dec3Substream> substreams; // 数量 = numIndSub + 1
  // EC3SpecificBox 末尾可选 2 字节 JOC 扩展：
  //   7 bit reserved(0) + 1 bit flag_ec3_extension_type_a + 8 bit complexity_index_type_a
  bool extensionFlag = false;      // flag_ec3_extension_type_a
  bool hasComplexityIndex = false; // 标志位之后确有 8 bit 索引
  int complexityIndex = -1;
  bool joc = false;                // extensionFlag && 索引在 1..16
  bool flagWithoutIndex = false;   // 畸形：flag=1 但载荷里没有索引字节
};

// 解析 EC3SpecificBox 载荷（不含 8 字节盒头）。数据不足时返回 false。
bool parseEc3SpecificBox(const std::uint8_t* data, std::size_t size, Ec3Dec3Box& out);

// ---- 容器定位（直接读文件，不依赖 FFmpeg）----
// MP4 / MOV：遍历 moov → trak → mdia → minf → stbl → stsd → 'ec-3' 采样条目 → 'dec3' 子盒。
// 返回找到的 dec3 数量（按轨道顺序）。
int findDec3BoxesInMp4(const std::string& path, std::vector<Ec3Dec3Box>& out);

// Matroska：遍历 Tracks → TrackEntry，取 CodecID == "A_EAC3" 的 CodecPrivate（即 EC3SpecificBox 载荷）。
// 返回找到的 CodecPrivate 数量（按轨道顺序）。
int findEac3CodecPrivatesInMkv(const std::string& path, std::vector<std::vector<std::uint8_t>>& out);

} // namespace lp