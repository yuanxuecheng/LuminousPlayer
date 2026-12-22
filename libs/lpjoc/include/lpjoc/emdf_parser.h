#pragma once
// EMDF (E-AC-3 metadata container) 解析器。
// 规范依据：ETSI TS 102 366 V1.4.1 Annex H（H.2.1 语法 / H.2.2 语义）。
// 容器结构：emdf_sync(16 syncword + 16 length) → emdf_container(version/key_id/载荷循环)
//           → emdf_protection。载荷配置 emdf_payload_config() 字段全量解析。
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lpjoc {

struct EmdfPayload {
  int id = 0;                 // 11=OAMD, 14=JOC（其它值也保留，原样报告）
  int version = 0;           // emdf_version（0）
  int keyId = 0;
  bool smploffste = false;
  uint16_t smploffst = 0;
  bool duratione = false;
  uint32_t duration = 0;
  bool groupide = false;
  uint32_t groupid = 0;
  bool codecdatae = false;
  uint8_t codecdataReserved = 0;
  bool discardUnknownPayload = false;
  bool payloadFrameAligned = false;
  bool createDuplicate = false, removeDuplicate = false;
  uint8_t priority = 0, procAllowed = 0;
  std::vector<uint8_t> data;  // payload body（emdf_payload_size 字节，MSB-first 打包）
  size_t bodyStartBit = 0;    // 相对 EMDF container 起点（含 sync）的位偏移（可选）
  size_t bodyLenBits = 0;
};

struct EmdfContainer {
  bool ok = false;
  std::string error;
  int containerBytes = 0;                 // emdf_container_length
  int version = 0, keyId = 0;
  std::vector<EmdfPayload> payloads;
  int protectionLengthPrimary = 0, protectionLengthSecondary = 0; // 单位：bit
  size_t consumedBits = 0;                // 从 container 起点消费的总位数（含 32-bit sync）
};

// 从 bytes[totalBits]（MSB-first）的 startBit 开始解析一个 EMDF container
// （syncword 0x5838 + emdf_container_length + emdf_container + emdf_protection）。
// 失败不抛异常：ok=false + error。
bool parseEmdfAt(const uint8_t* bytes, size_t totalBits, size_t startBit, EmdfContainer& out);

}  // namespace lpjoc
