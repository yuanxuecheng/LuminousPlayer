#pragma once
// lp-joc 离线/逐帧编排解码器（ES + 床 PCM → 7.1.4 planar PCM）。
// 流程：demux/EMDF → OAMD/JOC 边信息 → QMF 分析 5 载波 → 矩阵重建对象 →
// 各对象 QMF 综合 → 对象渲染；床载波直连对应扬声器，LFE 直通。
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lpjoc/types.h"
#include "lpjoc/es_au_demuxer.h"
#include "lpjoc/oamd_decoder.h"
#include "lpjoc/joc_side_info.h"
#include "lpjoc/qmf_bank.h"
#include "lpjoc/reconstructor.h"
#include "lpjoc/object_renderer.h"

namespace lpjoc {

struct LpJocDiagnostics {
  int ausParsed = 0;
  int ausDecoded = 0;
  int ausSkipped = 0;
  int numObjects = 0;
  int numCarriers = 0;
  int numOamdObjects = 0;
  int profileIndex = -1;
  int complexityIndex = -1;
  // OAMD b_dyn_object_only_program（1=仅动态对象 + 可选 LFE 对象，无 bed 实例/ISF；0=含 bed/ISF）。
  int dynObjectOnlyProgram = -1;
  int passthroughChannels = 0;  // 最近一帧直通到成品的通道数：只可能是 LFE（0 或 1）
  int jocRows = 0;              // JOC 重建行数（joc_num_objects）
  int mappedObjects = 0;        // 最近一帧映射到 JOC 行的 OAMD 对象数（= 非 LFE 对象数）
  int emdfMalformed = 0;       // 解复用阶段 EMDF 畸形帧计数（DemuxStats.emdfMalformed 只读副本）
  // 重建域诊断：逐对象（JOC 重建行）时域平方和与帧数（objectEnergy.size()==numObjects）。
  std::vector<double> objectEnergy;
  int objectEnergyFrames = 0;
  std::string lastError;
};

// 逐对象导出（可选诊断/离线导出；默认不挂回调，解码/渲染数值与路径完全不变）。
// 每个成功解码的 AU 回调一次，rows.size()==jocRows；pcm 为该行重建时域 essence（单声道，
// 每 AU 1536 样本），与 diagnostics().objectEnergy 同一域（声像增益渲染之前）。
struct ObjectExportRow {
  int row = -1;                 // JOC 重建行号 0..nObj-1
  int oamdObjectIndex = -1;     // 映射到的 OAMD 对象下标（jocRowObjectMapping）
  OamdObjectKind kind = OamdObjectKind::Unknown;
  int speakerLabel = -1;         // Bed 对象的 OamdSpeakerLabel；其余为 -1
  double azimuthDeg = 0.0;       // 床/ISF 对象取表 B.10 名义方位（解码器填充）
  double elevationDeg = 0.0;
  bool hasGain = false;
  double gainDb = 0.0;
  bool positionIsCartesian = false;  // true: x/y/z 房间锚定坐标；false: az/el 球坐标
  double x = 0.0, y = 0.0, z = 0.0;
  std::vector<float> pcm;        // 单声道 essence（本 AU 1536 样本）
};
using ObjectExporterCb =
    std::function<void(const std::vector<ObjectExportRow>& rows, int auIndex)>;

// 载波直通策略（TS 103 420 §4.3 / §4.4 / §6.1 / §8.1），解码器与单测共用：
//   无论 dynObjectOnlyProgram 取何值，E-AC-3 解出的 5.1 都只是 channel-based downmix（JOC 载波），
//   §4.3 的唯一音频通路是「下混 → QMF → JOC 重建对象 essence → PCM 对象」，§4.4 的解码器接口输出的是
//   对象 essence 而非 5.1 声道；因此 5.1 载波在任何情况下都不得直通成品 FL/FR/FC/Ls/Rs（否则与 JOC 重建行
//   重复计入对象能量、并让 bed 行混入对象下混）。carrierPass 恒为 false。
//   LFE 不参与 JOC（§6.3.2.2 表 32 NOTE：「not processed by the JOC decoder, but bypassed only」），
//   lfePass = lfePresent（dynOnly=1 来自 b_lfe_present；dynOnly=0 由 bed_channel_assignment 的 RC_LFE 推出）。
struct JocPassthroughPolicy { bool carrierPass = false; bool lfePass = false; };
JocPassthroughPolicy jocPassthroughPolicy(bool dynObjectOnlyProgram, bool lfePresent);

// JOC 重建行 ↔ OAMD 对象映射（§4.3 第 3/6 步、§5.6.4.12 对象顺序 bed→ISF→dynamic）：
//   JOC 输出 joc_num_objects 条对象 essence；OAMD 的 object_count 含所有对象（bed 实例每个 speaker label
//   一个对象 + ISF + dynamic）。LFE 床对象由核心 LFE 旁路，不占 JOC 行；其余对象（bed 非 LFE 通道、ISF、
//   dynamic）按 OAMD 顺序一一对应 JOC 重建行。sample 实测 dynOnly=1：objectCount(12) = LFE(1) + JOC rows(11)。
//   rowToObject[r] = OAMD objects 下标；返回 false 表示行数与非 LFE 对象数不一致（调用方应跳帧并计数）。
bool jocRowObjectMapping(const OamdPayload& oamd, int numJocRows, std::vector<int>& rowToObject);

// 离线/逐帧编排器：
//   open(): 接收整段 ES + 已解码床 PCM（planar：bedPcm[ch][0..bedFrames)，
//           5.1 顺序按 FFmpeg 解码约定 FL FR FC LFE SL SR），按 sampleRate/派生 7.1.4 目标；逐 AU 解码。
//   render(): 输出下一个 chunk 的 7.1.4 planar float（target.channelCount() 通道）到 outPlanar
//             （写 maxFrames 帧）。返回写入帧数（0=EOF，<0=错误）。
class LpJocDecoder {
 public:
  LpJocDecoder();
  ~LpJocDecoder();
  void setTarget(const RenderTarget& target);
  void setUiObjectIndex(int idx);  // 可选：诊断用，只保留某个对象的贡献（默认 -1=全部）
  // 可选：挂接逐对象 essence 回调（传 nullptr 复位）。仅在回调非空时复制每行 PCM，
  // 默认路径不产生额外拷贝、不改变任何解码/渲染数值。
  void setObjectExporter(ObjectExporterCb cb);
  bool open(const uint8_t* es, size_t esSize,
            const std::vector<const float*>& bedPlanar, int bedChannels,
            int bedFrames, int sampleRate, std::string* error = nullptr);
  int render(float* const* outPlanar, int maxFrames);
  const LpJocDiagnostics& diagnostics() const;
  void reset();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace lpjoc
