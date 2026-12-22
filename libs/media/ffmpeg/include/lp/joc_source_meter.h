#pragma once
// DD+JOC（E-AC-3 JOC）源侧电平快照：直接来自 LP-JOC 内核的 OAMD 对象映射与对象 essence，
// 而不是最终 7.1.4 扬声器混音。声床 = OAMD Bed 行 + 5.1 床 PCM 六声道（FL/FR/FC/LFE/SL/SR）；
// 对象 = ISF / 动态对象行。每帧对应一个 E-AC-3 AU（1536 样本，48 kHz 下 32 ms），随 LP-JOC 渲染缓存
// 一起写成 .mtr 边车，播放时按输出帧号取样，因此与声画同步且不增加播放期解码开销。
#include <cstdint>
#include <vector>

namespace lp {

enum class JocMeterRowKind : uint8_t {
  Bed = 1,      // OAMD Bed 对象 / 5.1 床 PCM 声道（FL FR FC LFE SL SR）
  Isf = 2,      // 中间空间格式对象
  Dynamic = 3,  // 动态对象
};

struct JocSourceMeterRow {
  JocMeterRowKind kind = JocMeterRowKind::Dynamic;
  int speakerLabel = -1;   // kind==Bed：OAMD speaker label（0=L,1=R,2=C,3=LFE,4=Lss,5=Rss,6=Lrs,7=Rrs,...）
  int objectIndex = -1;    // OAMD 对象下标
  float rmsDb = -120.0f;   // 本 AU 1536 样本对象 essence RMS（dBFS）
  float peakDb = -120.0f;
  bool hasPosition = false;
  bool positionIsCartesian = false;
  float azimuthDeg = 0.0f; // 0=前，+左
  float elevationDeg = 0.0f;
  float x = 0.0f, y = 0.0f, z = 0.0f; // OAMD 房间锚定坐标原值：x∈[0,1] 左→右，y∈[0,1] 前→后，z∈[-1,1] 下→上
  bool hasGain = false;
  float gainDb = 0.0f;
};

struct JocSourceMeterFrame {
  bool valid = false;
  uint64_t startSample = 0;
  uint32_t sampleCount = 0;
  std::vector<JocSourceMeterRow> rows;
};

inline const char* jocSpeakerLabelName(int label) {
  switch (label) {
    case 0: return "L";
    case 1: return "R";
    case 2: return "C";
    case 3: return "LFE";
    case 4: return "Lss";
    case 5: return "Rss";
    case 6: return "Lrs";
    case 7: return "Rrs";
    case 8: return "Lfh";
    case 9: return "Rfh";
    case 10: return "Ltm";
    case 11: return "Rtm";
    case 12: return "Lrh";
    case 13: return "Rrh";
    case 14: return "Lw";
    case 15: return "Rw";
    case 16: return "LFE2";
    default: return "?";
  }
}

}  // namespace lp