#pragma once
// E-AC-3 基本流解复用：按 syncword/frmsiz 切帧，解析 bsi 头，
// 对 skipflde=1 的帧沿 audfrm()/audblk() 语法走到 skipfld 分支并解析其中的 EMDF container。
// 规范依据：ETSI TS 102 366 V1.4.1 E.1.2.2（bsi）/ E.1.2.3（audfrm）/ E.1.2.4（audblk）/ Annex H。
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "lpjoc/emdf_parser.h"

namespace lpjoc {

struct SyncframeHeader {
  uint8_t strmtyp = 0, substreamid = 0;
  uint16_t frmsiz = 0;
  uint32_t frameSizeBytes = 0;
  uint8_t fscod = 0;
  uint32_t sampleRate = 0;
  uint8_t numblkscod = 0, numBlocks = 0;
  uint32_t numSamples = 0;
  uint8_t acmod = 0;
  bool lfeon = false;
  uint8_t bsid = 0;
  bool addbsie = false;
  uint8_t addbsil = 0;
  bool flagExtensionTypeA = false;
  bool hasComplexityIndex = false;
  int complexityIndex = -1;
  bool skipflde = false;                 // bsi/audfrm E.1.3.2.10
  bool bsiOk = false;
  std::string error;                     // 头解析失败原因（bsiOk=false 时填写）
};

struct AuRecord {
  size_t offset = 0, size = 0;           // 在 ES 中的字节偏移/长度
  SyncframeHeader hdr;
  bool skipfldFound = false;
  size_t skipfldStartBitInFrame = 0;     // 相对该帧首 bit 的偏移（MSB-first）
  size_t skipfldLenBits = 0;             // skipl*8
  bool emdfOk = false;
  bool emdfFragmented = false;           // Blu-ray dependent substream: 容器跨多个 skip field，尚未支持拼接
  std::string emdfError;
  int emdfContainerBytes = 0;
  std::vector<EmdfPayload> payloads;     // 按出现顺序
  int blocksWalked = 0;
  bool audblkWalkOk = false;
  std::string walkReason;                // 未覆盖/失败分支说明（audblkWalkOk=false 时填写）
};

struct DemuxStats {
  size_t syncframes = 0, badFrames = 0, totalBytes = 0;
  size_t skipfldFound = 0, skipfldMissing = 0, emdfMalformed = 0;
  size_t emdfFragmented = 0;  // 依赖子流中跨多个 skip field 的 EMDF（已识别但未拼接，不按畸形计）
  size_t ac3Skipped = 0;  // 扫描中遇到并按其帧长跳过的 AC-3(bsid 1..10) 兼容帧
};

// 解析单个 syncframe 的 bsi 头（不走进 audblk）。成功置 bsiOk=true。
bool parseSyncframeHeader(const uint8_t* data, size_t size, SyncframeHeader& out);

// 解析整段 E-AC-3 基本流；按 syncword/frmsiz 切帧；对 skipflde=1 的帧走 audblk() 语法
// （TS 102 366 E.1.2.3/E.1.2.2，只走到 skipflde 分支读 skiple/skipl/skipfld），
// 从 skipfld 起始位解析 EMDF container。
bool parseEsStream(const uint8_t* data, size_t size, std::vector<AuRecord>& out,
                   DemuxStats* stats = nullptr, std::string* error = nullptr);

}  // namespace lpjoc
