#pragma once
// lp-joc 对象渲染器（对象 essence PCM + OAMD 位置 → 目标布局 planar PCM）。
// 说明：TS 103 420 未规定 panning law；本实现为自定简化 VBAP / 幅度声像，
// 规则、归一化与 LFE 旁路口径见 src/object_renderer.cpp 文件头注释及交付报告。
#include <array>
#include <string>
#include <vector>

#include "lpjoc/oamd_decoder.h"

namespace lpjoc {

struct RenderSpeaker {
  std::string name;
  float azimuthDeg = 0.f;    // 0=正前方，正值=左，负值=右
  float elevationDeg = 0.f;  // 0=水平面，正值=上方
  bool isLfe = false;
};

struct RenderTarget {
  std::string name;
  std::vector<RenderSpeaker> speakers;
};

// 7.1.4 输出布局（声道顺序对齐 openjoc render-joc：
// FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR）；
// 角度沿用仓库 libs/immersive-core/src/layout.cpp 的 7.1.4 约定（只读核对）。
RenderTarget makeDefault714();

class ObjectRenderer {
 public:
  explicit ObjectRenderer(const RenderTarget& target = makeDefault714());

  // 把 numObjects 个对象 PCM（objectPcm[obj] 指向 numFrames 样本，可为 nullptr=静音）
  // 按 OAMD 位置（meta[obj]）渲染叠加到 outPlanar[ch][0..numFrames)。
  // 进入时函数先清零全部目标声道；LFE 通道不参与对象声像（对象永不写入 LFE）。
  // 床/ISF 对象带位置（表 B.10 名义方向，由解码器填充）时与动态对象同路渲染；
  // 位置缺失对象、静音对象在此跳过。
  void render(const std::vector<const float*>& objectPcm, int numFrames,
              const std::vector<OamdObject>& meta,
              float* const* outPlanar) const;

  const RenderTarget& target() const;

 private:
  RenderTarget target_;
  std::vector<std::array<float, 3>> vecs_;  // 各扬声器单位向量（右/前/上）
};

}  // namespace lpjoc
