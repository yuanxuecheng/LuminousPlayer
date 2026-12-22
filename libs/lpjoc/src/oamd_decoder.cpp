// OAMD payload 解码实现（ETSI TS 103 420 V1.1.1 §5.5 语法 / §5.6 语义）。
// 见 include/lpjoc/oamd_decoder.h。
#include "lpjoc/oamd_decoder.h"
#include "lpjoc/bitreader.h"

#include <algorithm>
#include <cmath>

namespace lpjoc {
namespace {

// §5.5.1 variable_bits_max(n, max_num_groups)。
// 返回解码值；越界时 ok 置 false。
uint32_t variableBitsMax(BitReader& br, int n, int maxGroups) {
  uint32_t value = 0;
  int groups = 1;
  value += br.readBits(n);
  bool more = br.readFlag();
  if (maxGroups > groups && more) {
    value <<= n;
    value += (1u << n);
    while (more) {
      value += br.readBits(n);
      more = br.readFlag();
      if (groups >= maxGroups) break;
      if (more) {
        value <<= n;
        value += (1u << n);
        ++groups;
      }
    }
  }
  return value;
}

// 表 25：intermediate_spatial_format_idx → ISF 对象数。
int isfCount(int idx) {
  static const int kCounts[6] = {4, 8, 10, 14, 15, 30};
  if (idx >= 0 && idx < 6) return kCounts[idx];
  return 0;
}

struct OamdCtx {
  OamdPayload& out;
  bool altPresent = false;
  // 跨 metadata block 复用状态（status_idx 2/3 复用）。
  std::vector<double> prevX{}, prevY{}, prevZ{};
  std::vector<double> prevGainDb{};
  std::vector<double> blkLastGain{};  // §5.6.1.4.1：gain_idx=3 复用「本 metadata update block 前一对象」的增益
  std::vector<bool>   havePrevPos{};
};

// 表 10：标准 bed_channel_assignment_mask（10 个元素，位流元素 0 = 读入 10 位整数的最高位）。
// 每个元素按表 10 列出的 speaker label 顺序展开（0 位双标签，其余 1 或 2 个）。
void expandStandardBedMask(uint32_t mask10, std::vector<int>& labels) {
  struct Entry { int n; int a; int b; };
  static const Entry kTable[10] = {
      {2, kSpkL, kSpkR},       // 0 RC_L/RC_R
      {1, kSpkC, -1},          // 1 RC_C
      {1, kSpkLfe, -1},        // 2 RC_LFE
      {2, kSpkLss, kSpkRss},   // 3 RC_LSS/RC_RSS
      {2, kSpkLrs, kSpkRrs},   // 4 RC_LRS/RC_RRS
      {2, kSpkLfh, kSpkRfh},   // 5 RC_LFH/RC_RFH
      {2, kSpkLtm, kSpkRtm},   // 6 RC_LTM/RC_RTM
      {2, kSpkLrh, kSpkRrh},   // 7 RC_LRH/RC_RRH
      {2, kSpkLw, kSpkRw},     // 8 RC_LW/RC_RW
      {1, kSpkLfe2, -1},       // 9 RC_LFE2
  };
  for (int e = 0; e < 10; ++e) {
    const bool set = ((mask10 >> (9 - e)) & 1u) != 0;
    if (!set) continue;
    labels.push_back(kTable[e].a);
    if (kTable[e].n == 2) labels.push_back(kTable[e].b);
  }
}

// 表 11：非标 bed_channel_assignment_mask（17 个元素，一位一个 speaker label，顺序即枚举）。
void expandNonstdBedMask(uint32_t mask17, std::vector<int>& labels) {
  for (int e = 0; e < 17; ++e) {
    const bool set = ((mask17 >> (16 - e)) & 1u) != 0;
    if (set) labels.push_back(e);
  }
}

void parseProgramAssignment(BitReader& br, OamdCtx& ctx) {
  OamdPayload& o = ctx.out;
  o.dynObjectOnlyProgram = br.readFlag();
  if (!br.ok()) return;
  if (o.dynObjectOnlyProgram) {
    o.lfePresent = br.readFlag();
    return;
  }
  const uint32_t mask = br.readBits(4);
  if (!br.ok()) return;
  if (mask & 0x1u) {
    /* b_bed_object_chan_distribute */ br.readFlag();
    const bool multi = br.readFlag();
    uint32_t bedBits = 0;
    if (multi) bedBits = br.readBits(3);
    o.numBedInstances = multi ? static_cast<int>(bedBits) + 2 : 1;
    for (int b = 0; b < o.numBedInstances; ++b) {
      OamdBedInstance inst;
      inst.lfeOnly = br.readFlag();
      if (inst.lfeOnly) {
        inst.speakerLabels.push_back(kSpkLfe);
      } else {
        inst.standardAssign = br.readFlag();
        if (inst.standardAssign) {
          inst.assignmentMask = br.readBits(10);  // bed_channel_assignment_mask
          expandStandardBedMask(inst.assignmentMask, inst.speakerLabels);
        } else {
          inst.assignmentMask = br.readBits(17);  // nonstd_bed_channel_assignment_mask
          expandNonstdBedMask(inst.assignmentMask, inst.speakerLabels);
        }
      }
      if (!br.ok()) return;
      for (int lbl : inst.speakerLabels) {
        if (lbl == kSpkLfe) o.lfePresent = true;
      }
      o.bedObjectCount += static_cast<int>(inst.speakerLabels.size());
      o.bedInstances.push_back(std::move(inst));
    }
  }
  if (mask & 0x2u) {
    const uint32_t isfIdx = br.readBits(3);
    o.numIsfObjects = isfCount(static_cast<int>(isfIdx));
  }
  if (mask & 0x4u) {
    uint32_t dynBits = br.readBits(5);
    if (dynBits == 0x1Fu) dynBits += br.readBits(7);
    o.numDynamicObjects = static_cast<int>(dynBits) + 1;
  }
  if (mask & 0x8u) {
    const uint32_t reservedBits = br.readBits(4);
    const uint32_t reservedBytes = reservedBits + 1;
    br.skipBits(static_cast<std::size_t>(reservedBytes) * 8u);
    br.alignToByte();
  }
}

void parseBasicInfo(BitReader& br, OamdCtx& ctx, int obj, int blk, int status) {
  OamdPayload& o = ctx.out;
  OamdObject& ob = o.objects[obj];
  uint32_t mask = 0b11u;
  if (status != 0b01u) mask = br.readBits(2);
  if (!br.ok()) return;
  if (mask & 0x1u) {
    const uint32_t gainIdx = br.readBits(2);
    ob.hasGain = true;
    if (gainIdx == 0) {
      ob.gainDb = 0.0;
    } else if (gainIdx == 1) {
      ob.gainDb = -1e30;  // -∞ dB
      ob.muted = true;
    } else if (gainIdx == 2) {
      const uint32_t g = br.readBits(6);
      ob.gainDb = (g <= 14) ? static_cast<double>(15 - g)
                            : static_cast<double>(14 - g);
    } else {  // 3：复用本 block 前一对象的增益，默认 0 dB
      ob.gainDb = (blk >= 0 && blk < static_cast<int>(ctx.blkLastGain.size())) ? ctx.blkLastGain[blk] : 0.0;
    }
  }
  if (mask & 0x2u) {
    const bool bDefault = br.readFlag();
    ob.hasPriority = true;
    if (bDefault) {
      ob.priority = 1;
    } else {
      const uint32_t p = br.readBits(5);
      ob.priority = static_cast<int>(p);
    }
  }
  ctx.prevGainDb[obj] = ob.gainDb;
  if (blk >= 0 && blk < static_cast<int>(ctx.blkLastGain.size())) ctx.blkLastGain[blk] = ob.gainDb;
}

void parseRenderInfo(BitReader& br, OamdCtx& ctx, int obj, int blk, int status) {
  OamdPayload& o = ctx.out;
  OamdObject& ob = o.objects[obj];
  uint32_t mask = 0b1111u;
  if (status != 0b01u) mask = br.readBits(4);
  if (!br.ok()) return;

  // TS 103 420 §5.5.11：obj_render_info 旗标数组 element 0..3 = position/zone/size/screen，
  // 按“element k 对应 n 位掩码的 bit n-1-k”读取：bit3=position, bit2=zone, bit1=size, bit0=screen。
  // 全量状态（status=01）mask=0b1111 时字段顺序不变；混合状态（status=11）必须按此映射，
  // 否则会把 position 误当 screen（oj_lifecycle.ec3 的 blk1 即 mask=0b1000）。
  if (mask & 0x8u) {
    bool diff = false;
    if (blk != 0) diff = br.readFlag();
    double x = 0.5, y = 0.5, z = 0.0;
    if (diff) {
      const int32_t dx = br.readSigned(3);
      const int32_t dy = br.readSigned(3);
      const int32_t dz = br.readSigned(3);
      x = std::max(0.0, std::min(1.0, ctx.prevX[obj] + dx * 62.0 / 31.0 - 1.0));
      y = std::max(0.0, std::min(1.0, ctx.prevY[obj] + dy * 62.0 / 31.0 - 1.0));
      z = std::max(-1.0, std::min(1.0, ctx.prevZ[obj] + dz * 15.0 / 31.0 - 1.0));
    } else {
      const uint32_t xb = br.readBits(6);
      const uint32_t yb = br.readBits(6);
      const uint32_t zSign = br.readBits(1);
      const uint32_t zb = br.readBits(4);
      x = std::min(1.0, xb / 62.0);
      y = std::min(1.0, yb / 62.0);
      z = (zSign == 0 ? -1.0 : 1.0) * (zb / 15.0);
    }
    ob.hasPosition = true;
    ob.positionIsCartesian = true;
    ob.x = x; ob.y = y; ob.z = z;
    ctx.prevX[obj] = x; ctx.prevY[obj] = y; ctx.prevZ[obj] = z;
    ctx.havePrevPos[obj] = true;

    const bool distSpecified = br.readFlag();
    if (distSpecified) {
      const bool inf = br.readFlag();
      if (!inf) br.skipBits(4);  // distance_factor_idx（表 13）
    }
  }
  if (mask & 0x4u) {
    ob.hasZone = true;
    ob.zoneConstraintsIdx = static_cast<int>(br.readBits(3));
    br.skipBits(1);  // b_enable_elevation（表 19）
  }
  if (mask & 0x2u) {
    const uint32_t sizeIdx = br.readBits(2);
    ob.hasSize = true;
    if (sizeIdx == 1) {
      const uint32_t s = br.readBits(5);
      ob.width = ob.depth = ob.height = s / 31.0;
    } else if (sizeIdx == 2) {
      ob.width  = br.readBits(5) / 31.0;
      ob.depth  = br.readBits(5) / 31.0;
      ob.height = br.readBits(5) / 31.0;
    }  // 0 → 0；3 reserved
  }
  if (mask & 0x1u) {
    const bool useScreen = br.readFlag();
    if (useScreen) {
      br.skipBits(3);  // screen_factor_bits
      br.skipBits(2);  // depth_factor_idx（表 14）
    }
  }
  ob.hasChannelLock = br.readFlag();
  ob.channelLock = ob.hasChannelLock ? 1 : 0;
}

void parseObjectInfoBlock(BitReader& br, OamdCtx& ctx, int obj, int blk, int numBlocks) {
  (void)numBlocks;
  const bool notActive = br.readFlag();
  if (!br.ok()) return;
  int basicStatus = 0;
  if (!notActive) {
    basicStatus = (blk == 0) ? 0b01 : static_cast<int>(br.readBits(2));
  }
  int renderStatus = 0;
  if (!notActive) {
    if (!ctx.out.objects[obj].inBedOrIsf) {
      renderStatus = (blk == 0) ? 0b01 : static_cast<int>(br.readBits(2));
    }
  }
  if (basicStatus == 0b01 || basicStatus == 0b11) parseBasicInfo(br, ctx, obj, blk, basicStatus);
  if (renderStatus == 0b01 || renderStatus == 0b11) parseRenderInfo(br, ctx, obj, blk, renderStatus);

  const bool extra = br.readFlag();
  if (extra) {
    const uint32_t sz = br.readBits(4);
    br.skipBits(static_cast<std::size_t>(sz + 1) * 8u);
    br.alignToByte();
  }
}

void parseObjectElement(BitReader& br, OamdCtx& ctx) {
  OamdPayload& o = ctx.out;
  // md_update_info
  const uint32_t offsetCode = br.readBits(2);
  if (offsetCode == 0b01) br.skipBits(2);
  else if (offsetCode == 0b10) br.skipBits(5);
  // §5.6.2.4：num_obj_info_blocks = num_obj_info_blocks_bits + 1。
  const uint32_t numBlocks = br.readBits(3) + 1;
  ctx.blkLastGain.assign(numBlocks, 0.0);
  for (uint32_t blk = 0; blk < numBlocks; ++blk) {
    br.skipBits(6);  // block_offset_factor_bits
    const uint32_t ramp = br.readBits(2);
    if (ramp == 0b11) {
      const bool useIdx = br.readFlag();
      if (useIdx) br.skipBits(4); else br.skipBits(11);
    }
  }
  const bool defaultRatio = br.readFlag();
  if (!defaultRatio) br.skipBits(5);  // ref_screen_ratio_bits

  for (int j = 0; j < o.objectCount; ++j) {
    for (uint32_t blk = 0; blk < numBlocks; ++blk) {
      parseObjectInfoBlock(br, ctx, j, static_cast<int>(blk), static_cast<int>(numBlocks));
    }
  }
}

}  // namespace

bool parseOamdPayload(const uint8_t* data, size_t size, OamdPayload& out) {
  out = OamdPayload();
  OamdCtx ctx{out};
  BitReader br(data, size);

  uint32_t version = br.readBits(2);
  if (version == 0x3u) version += br.readBits(3);
  out.version = static_cast<int>(version);

  uint32_t objBits = br.readBits(5);
  if (objBits == 0x1Fu) objBits += br.readBits(7);
  out.objectCount = static_cast<int>(objBits) + 1;

  parseProgramAssignment(br, ctx);

  ctx.altPresent = br.readFlag();
  uint32_t elemBits = br.readBits(4);
  if (elemBits == 0xFu) elemBits += br.readBits(5);
  out.elementCount = static_cast<int>(elemBits);

  out.objects.assign(out.objectCount, OamdObject());
  ctx.prevX.assign(out.objectCount, 0.5);
  ctx.prevY.assign(out.objectCount, 0.5);
  ctx.prevZ.assign(out.objectCount, 0.0);
  ctx.prevGainDb.assign(out.objectCount, 0.0);
  ctx.havePrevPos.assign(out.objectCount, false);
  for (int j = 0; j < out.objectCount; ++j) out.objects[j].index = j;

  // 按规范 §5.6.4.12 的对象顺序（bed → ISF → dynamic）标注类别。
  // §5.6.1.1.4/§5.6.1.1.5：bed 实例的每个 speaker label 对应一个对象（对象按 label 顺序映射），
  // 因此 bed 前缀长度 = bedObjectCount（dynOnly=0 时来自 bed_channel_assignment）。
  const int bedPrefix = std::min(out.bedObjectCount, out.objectCount);
  const int isfPrefix = std::min(bedPrefix + out.numIsfObjects, out.objectCount);
  int nextBedLabel = 0;
  std::vector<int> flatBedLabels;
  for (const auto& inst : out.bedInstances) {
    for (int lbl : inst.speakerLabels) flatBedLabels.push_back(lbl);
  }
  for (int j = 0; j < out.objectCount; ++j) {
    if (j < bedPrefix) {
      out.objects[j].kind = OamdObjectKind::Bed;
      out.objects[j].inBedOrIsf = true;
      if (nextBedLabel < static_cast<int>(flatBedLabels.size())) {
        out.objects[j].speakerLabel = flatBedLabels[nextBedLabel++];
      }
    } else if (j < isfPrefix) {
      out.objects[j].kind = OamdObjectKind::Isf;
      out.objects[j].inBedOrIsf = true;
    } else {
      out.objects[j].kind = OamdObjectKind::Dynamic;
    }
  }
  // §5.6.3.2：b_dyn_object_only_program 且 b_lfe_present 时，对象 0 为位于 LFE 扬声器的对象，
  // 属扬声器锚定（床）类，无 object_render_info（实测 AU0 位流：跳过 render info 后恰好 394 位收尾）。
  if (out.dynObjectOnlyProgram && out.lfePresent && out.objectCount > 0) {
    out.objects[0].kind = OamdObjectKind::Bed;
    out.objects[0].inBedOrIsf = true;
    out.objects[0].speakerLabel = kSpkLfe;
  }
  if (out.dynObjectOnlyProgram) {
    // dyn-only 程序不送 content_description：bed = 可选 LFE 对象，其余全是动态对象。
    out.bedObjectCount = out.lfePresent ? 1 : 0;
    out.numDynamicObjects = std::max(0, out.objectCount - out.bedObjectCount);
  }

  bool framingOk = true;
  for (int e = 0; e < out.elementCount; ++e) {
    const uint32_t idIdx = br.readBits(4);
    const uint32_t sizeBits = variableBitsMax(br, 4, 4);
    const std::size_t elemBytes = static_cast<std::size_t>(sizeBits) + 1u;
    // §5.5.8 oa_element_md：oa_element_size 从 id/size 字段之后起算，字节数包含
    // alternate id、discard 旗标、元素本体与填充；元素之间以声明字节边界衔接（不是字节对齐）。
    const std::size_t declaredEnd = br.bitPos() + elemBytes * 8u;
    if (ctx.altPresent) br.skipBits(4);       // alternate_object_data_id_idx
    br.readFlag();                            // b_discard_unknown_element
    if (!br.ok()) { framingOk = false; break; }
    const bool isLast = (e + 1 == out.elementCount);
    if (declaredEnd > br.totalBits() && !isLast) { framingOk = false; break; }
    const std::size_t limit = std::min(declaredEnd, br.totalBits());
    if (idIdx == 1u) {
      parseObjectElement(br, ctx);
      if (!br.ok()) break;
      if (br.bitPos() > limit) {
        // 末元素允许声明 size 偏小（真实流首个 payload 偶见），但绝不能越出 payload；
        // 非末元素越界会破坏后续元素边界，按畸形处理。
        if (!isLast) { framingOk = false; break; }
      } else {
        br.skipBits(limit - br.bitPos());     // 跳到声明元素末尾（元素间填充）
      }
    } else {
      // 保留/未知元素：按 oa_element_size 整体跳过（边界为声明末尾，而不是前一元素后的字节对齐）。
      if (!br.seek(limit)) { framingOk = false; break; }
    }
    if (!br.ok()) { framingOk = false; break; }
  }

  out.bitsConsumed = static_cast<int>(br.bitPos());
  out.ok = br.ok() && framingOk;
  if (!out.ok) {
    out.error = framingOk ? "OAMD payload parse failed (bitstream overrun or reserved field)"
                          : "OAMD element framing error (declared size/overrun mismatch)";
  }
  return out.ok;
}

bool oamdSpeakerPosition(int speakerLabel, double& azimuthDeg, double& elevationDeg) {
  // TS 103 420 Annex B 表 B.10：pos3D (x 右, y 前, z 上)，x/y 取 ±1，Lw/Rw 的 y = 0.677419。
  struct Pos { double x, y, z; };
  static const Pos kPos[kSpkCount] = {
      {-1, 1, 0},  {1, 1, 0},            // RC_L, RC_R
      {0, 1, 0},                         // RC_C
      {0, 0, 0},                         // RC_LFE（旁路，无坐标）
      {-1, 0, 0},  {1, 0, 0},            // RC_LSS, RC_RSS
      {-1, -1, 0}, {1, -1, 0},           // RC_LRS, RC_RRS
      {-1, 1, 1},  {1, 1, 1},            // RC_LFH, RC_RFH
      {-1, 0, 1},  {1, 0, 1},            // RC_LTM, RC_RTM
      {-1, -1, 1}, {1, -1, 1},           // RC_LRH, RC_RRH
      {-1, 0.677419, 0}, {1, 0.677419, 0},  // RC_LW, RC_RW
      {0, 0, 0},                         // RC_LFE2（无坐标）
  };
  if (speakerLabel < 0 || speakerLabel >= kSpkCount) return false;
  if (speakerLabel == kSpkLfe || speakerLabel == kSpkLfe2) return false;
  const Pos& p = kPos[speakerLabel];
  const double az = std::atan2(-p.x, p.y) * 180.0 / 3.14159265358979323846;
  double el = 0.0;
  if (p.z != 0.0) {
    const double r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    el = std::asin(p.z / r) * 180.0 / 3.14159265358979323846;
  }
  azimuthDeg = az;
  elevationDeg = el;
  return true;
}

}  // namespace lpjoc
