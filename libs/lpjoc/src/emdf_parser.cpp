// EMDF container 解析实现（ETSI TS 102 366 V1.4.1 Annex H）。
#include "lpjoc/emdf_parser.h"
#include "lpjoc/bitreader.h"

namespace lpjoc {

namespace {

// H.2.2.4.1 / H.2.2.4.2：protection_length 编码 → 保护位数。
// 00 = Reserved（按 0 位处理）；01 = 8；10 = 32；11 = 128。
int protectionBitsLen(uint32_t code) {
  switch (code) {
    case 1: return 8;
    case 2: return 32;
    case 3: return 128;
    default: return 0;
  }
}

}  // namespace

bool parseEmdfAt(const uint8_t* bytes, size_t totalBits, size_t startBit, EmdfContainer& out) {
  out = EmdfContainer{};
  if (bytes == nullptr && totalBits != 0) {
    out.error = "null data";
    return false;
  }
  BitReader br;
  br.resetBits(bytes, totalBits);
  if (!br.seek(startBit)) {
    out.error = "startBit out of range";
    return false;
  }

  // H.2.1.1 emdf_sync()
  const uint32_t syncword = br.readBits(16);
  if (!br.ok()) { out.error = "truncated syncword"; return false; }
  if (syncword != 0x5838u) {
    out.error = "bad syncword 0x" + std::to_string(syncword);
    return false;
  }
  // 实测（Dolby 官方 7.1.4 样片 AU0/AU1 对 OpenJOC 取证）：emdf_container_length 字段
  // 计的是 4 字节 emdf_sync()（syncword 2B + length 2B）之后的容器字节数；整容器 = 字段值 + 4。
  // AU0: 字段=174 → 容器 178 B（取证 1424 bit）；AU1: 字段=180 → 容器 184 B（取证 1472 bit）。
  const int containerLenField = static_cast<int>(br.readBits(16));
  if (!br.ok()) { out.error = "truncated container length"; return false; }
  out.containerBytes = containerLenField + 4;

  // H.2.1.2.0 emdf_container()
  out.version = static_cast<int>(br.readBits(2));
  if (out.version == 3) {
    out.version += static_cast<int>(br.readVariableBits(2));
  }
  out.keyId = static_cast<int>(br.readBits(3));
  if (out.keyId == 7) {
    out.keyId += static_cast<int>(br.readVariableBits(3));
  }
  if (!br.ok()) { out.error = "truncated container header"; return false; }

  for (;;) {
    uint32_t pid = br.readBits(5);
    if (!br.ok()) { out.error = "truncated payload id"; return false; }
    if (pid == 0) break;  // 0x0 = Container End（H.2.2.2.4），其后无 config/size/body
    if (pid == 0x1Fu) {
      pid += br.readVariableBits(5);
    }
    if (!br.ok()) { out.error = "truncated payload id extension"; return false; }

    EmdfPayload pl;
    pl.id = static_cast<int>(pid);
    pl.version = out.version;
    pl.keyId = out.keyId;

    // H.2.1.3 / H.2.2.3 emdf_payload_config()
    pl.smploffste = br.readFlag();
    if (pl.smploffste) {
      pl.smploffst = static_cast<uint16_t>(br.readBits(11));
      br.skipBits(1);  // reserved 1 bit
    }
    pl.duratione = br.readFlag();
    if (pl.duratione) {
      pl.duration = br.readVariableBits(11);
    }
    pl.groupide = br.readFlag();
    if (pl.groupide) {
      pl.groupid = br.readVariableBits(2);
    }
    pl.codecdatae = br.readFlag();
    if (pl.codecdatae) {
      pl.codecdataReserved = static_cast<uint8_t>(br.readBits(8));
    }
    pl.discardUnknownPayload = br.readFlag();
    if (!pl.discardUnknownPayload) {
      if (!pl.smploffste) {
        pl.payloadFrameAligned = br.readFlag();
        if (pl.payloadFrameAligned) {
          pl.createDuplicate = br.readFlag();
          pl.removeDuplicate = br.readFlag();
        }
      }
      if (pl.smploffste || pl.payloadFrameAligned) {
        pl.priority = static_cast<uint8_t>(br.readBits(5));
        pl.procAllowed = static_cast<uint8_t>(br.readBits(2));
      }
    }
    if (!br.ok()) { out.error = "truncated payload config"; return false; }

    // H.2.2.2.5 emdf_payload_size = variable_bits(8)，单位字节。
    const uint32_t bodyBytes = br.readVariableBits(8);
    if (!br.ok()) { out.error = "truncated payload size"; return false; }

    const size_t bodyStart = br.bitPos() - startBit;
    // 防御：伪同步字候选（音频数据中的 0x5838）会让 variable_bits(8) 解出天文数字长度；
    // 先按剩余位数与已声明的容器长度校验，超界直接报错返回，避免对巨大长度 resize /
    // 逐位读取（曾使全片 probe/render 的 demux 阶段卡 45~70 s）。
    const size_t bodyBits = static_cast<size_t>(bodyBytes) * 8u;
    if (bodyBits > br.bitsLeft()) {
      out.error = "payload body exceeds remaining bits";
      return false;
    }
    if (out.containerBytes > 0 &&
        bodyStart + bodyBits > static_cast<size_t>(out.containerBytes) * 8u) {
      out.error = "payload body exceeds container length";
      return false;
    }
    pl.data.resize(bodyBytes);
    for (uint32_t i = 0; i < bodyBytes; ++i) {
      pl.data[i] = static_cast<uint8_t>(br.readBits(8));
    }
    if (!br.ok()) { out.error = "truncated payload body"; return false; }
    pl.bodyStartBit = bodyStart;
    pl.bodyLenBits = static_cast<size_t>(bodyBytes) * 8u;

    out.payloads.push_back(std::move(pl));
  }

  // H.2.1.4 emdf_protection()
  const uint32_t plCode = br.readBits(2);
  const uint32_t slCode = br.readBits(2);
  if (!br.ok()) { out.error = "truncated protection length"; return false; }
  out.protectionLengthPrimary = protectionBitsLen(plCode);
  out.protectionLengthSecondary = protectionBitsLen(slCode);
  br.skipBits(static_cast<size_t>(out.protectionLengthPrimary));
  br.skipBits(static_cast<size_t>(out.protectionLengthSecondary));
  if (!br.ok()) { out.error = "truncated protection bits"; return false; }

  out.consumedBits = br.bitPos() - startBit;
  out.ok = true;
  return true;
}

}  // namespace lpjoc
