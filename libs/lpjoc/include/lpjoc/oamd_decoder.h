#pragma once
// OAMD（object audio metadata）payload 解码。
// 规范依据：ETSI TS 103 420 V1.1.1 §5.5（位流语法）/ §5.6（语义）。
// 对应 EMDF payload_id = 11（见 lpjoc/types.h kEmdfPayloadIdOamd）。
//
// 解码约定：纯 C++20，不抛异常；任何越界读取都把 ok 置 false，已填字段保持默认/上次值。
#include <cstdint>
#include <string>
#include <vector>

namespace lpjoc {

enum class OamdObjectKind : uint8_t { Unknown = 0, Bed = 1, Isf = 2, Dynamic = 3 };

// TS 103 420 表 10/11 的 speaker label 顺序（§4.4 enum speaker_labels 去掉非标项后与本枚举一致）。
enum OamdSpeakerLabel : int {
  kSpkL = 0, kSpkR, kSpkC, kSpkLfe, kSpkLss, kSpkRss, kSpkLrs, kSpkRrs,
  kSpkLfh, kSpkRfh, kSpkLtm, kSpkRtm, kSpkLrh, kSpkRrh, kSpkLw, kSpkRw, kSpkLfe2,
  kSpkCount
};

struct OamdBedInstance {
  bool lfeOnly = false;          // b_lfe_only
  bool standardAssign = true;    // b_standard_chan_assign
  uint32_t assignmentMask = 0;   // 10 位（标准）或 17 位（非标），按位流顺序 MSB=元素 0 存为整数
  // 本实例包含的扬声器标签（按 §5.6.1.1.4/§5.6.1.1.5 顺序；每个标签对应一个 OAMD 对象）。
  std::vector<int> speakerLabels;
};

struct OamdObject {
  int index = 0;
  OamdObjectKind kind = OamdObjectKind::Unknown;
  int speakerLabel = -1;               // kind==Bed 时有效：OamdSpeakerLabel（LFE 对象据此识别）
  bool hasPosition = false;
  bool positionIsCartesian = false;   // true: x=right,y=front,z=up 归一化[-1,1]；false: azimuth/elevation 度
  double x = 0.0, y = 0.0, z = 0.0;
  double azimuthDeg = 0.0, elevationDeg = 0.0;
  bool hasSize = false; double width = 0.0, depth = 0.0, height = 0.0;   // 归一化
  bool hasGain = false; double gainDb = 0.0;
  bool hasPriority = false; int priority = 0;
  bool hasChannelLock = false; int channelLock = 0;
  bool hasZone = false; int zoneConstraintsIdx = 0;
  bool inBedOrIsf = false;             // b_object_in_bed_or_ISF
  bool muted = false;
};

struct OamdPayload {
  bool ok = false;
  std::string error;
  int version = 0;
  int objectCount = 0;                 // OAMD 对象槽位数（样片=12）
  int elementCount = 0;
  bool dynObjectOnlyProgram = false;
  bool lfePresent = false;             // dynOnly=1：b_lfe_present；dynOnly=0：由 bed 分配中的 RC_LFE 推出
  int numBedInstances = 0, numDynamicObjects = 0, numIsfObjects = 0;
  std::vector<OamdBedInstance> bedInstances;  // dynOnly=1 时为空
  int bedObjectCount = 0;              // 所有 bed 实例的 speaker label 总数（= bed 对象数）
  int bitsConsumed = 0;
  std::vector<OamdObject> objects;     // size == objectCount（解析放不下的保留默认值）
};

// TS 103 420 §5.5/§5.6 OAMD payload（payload_id 11）解码。
// data/size 为 EMDF body（MSB-first 打包）。失败不抛异常：ok=false + error。
bool parseOamdPayload(const uint8_t* data, size_t size, OamdPayload& out);

// 表 B.10 的 room-anchored 扬声器位置 → 本实现球坐标（az: 0=前，+左；el: 0=水平，+上）。
// LFE/LFE2/越界标签返回 false。
bool oamdSpeakerPosition(int speakerLabel, double& azimuthDeg, double& elevationDeg);

}  // namespace lpjoc