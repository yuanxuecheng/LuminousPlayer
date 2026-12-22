// lp-joc 对象渲染器实现。
//
// 【panning law 口径（自定实现，TS 103 420 未规定）】
// 1. 坐标：右手系，+x=右、+y=前、+z=上；方位角 azimuth 0=正前，正值=左，负值=右；
//    仰角 elevation 0=水平面，正值=上方。
// 2. 对象方向单位向量：
//    - 笛卡尔位置（positionIsCartesian）：直接 (x, y, z) 归一化；
//    - 球坐标：v = (−cos(el)·sin(az), cos(el)·cos(az), sin(el))。
// 3. 候选扬声器：仅非 LFE 扬声器；取对象方向与扬声器方向点积最大的最多 2 只。
//    - 两只候选点积均 > 0：简化 VBAP 幅度声像，能量归一化
//        g_a = d_a / √(d_a² + d_b²)，g_b = d_b / √(d_a² + d_b²)（Σg² = 1）；
//    - 仅一只候选，或全部点积 ≤ 0（对象落在后方半球）：兜底最近扬声器，增益 1。
// 4. 对象增益：hasGain 时取 10^(gainDb/20)，否则 1。
// 5. 归一化：按扬声器通道能量归一化；不做跨对象的动态归一化（多对象叠加可能 >1，
//    由下游限幅，本函数不削波、不静音）。
// 6. LFE 旁路：LFE 扬声器不参与对象声像，任何对象都不写入 LFE 通道。
// 7. 床对象（按表 B.10 名义方向）/ ISF 对象与动态对象走同一声像路径（硬吸附保证布局内单位增益）；
//    只有位置缺失对象 / 静音对象在此跳过，其直连兜底在解码器内完成。
#include "lpjoc/object_renderer.h"

#include <cmath>

namespace lpjoc {
namespace {
constexpr double kPi = 3.14159265358979323846;

void SpeakerVec(float azDeg, float elDeg, float v[3]) {
  const double az = azDeg * kPi / 180.0;
  const double el = elDeg * kPi / 180.0;
  v[0] = static_cast<float>(-(std::cos(el) * std::sin(az)));
  v[1] = static_cast<float>(std::cos(el) * std::cos(az));
  v[2] = static_cast<float>(std::sin(el));
}

void Normalize(float v[3]) {
  const double n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (n > 1e-12) {
    v[0] = static_cast<float>(v[0] / n);
    v[1] = static_cast<float>(v[1] / n);
    v[2] = static_cast<float>(v[2] / n);
  }
}
}  // namespace

RenderTarget makeDefault714() {
  RenderTarget t;
  t.name = "7.1.4";
  // 声道顺序对齐 openjoc render-joc：FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR。
  // 角度为标准 ITU/Atmos 7.1.4 参考位；交付前与仓库
  // libs/immersive-core/src/layout.cpp 的 7.1.4 约定逐只只读核对。
  t.speakers = {
      {"FL",  30.f,   0.f, false},
      {"FR", -30.f,   0.f, false},
      {"FC",   0.f,   0.f, false},
      {"LFE",  0.f,   0.f, true},
      {"Lb", 135.f,   0.f, false},
      {"Rb",-135.f,   0.f, false},
      {"Ls",  90.f,   0.f, false},
      {"Rs", -90.f,   0.f, false},
      {"TFL", 45.f,  45.f, false},   // 对齐 libs/immersive-core/src/layout.cpp: Ltf/Rtf = ±45° az, 45° el
      {"TFR",-45.f,  45.f, false},
      {"TBL",135.f,  45.f, false},
      {"TBR",-135.f, 45.f, false},
  };
  return t;
}

ObjectRenderer::ObjectRenderer(const RenderTarget& target)
    : target_(target), vecs_(target.speakers.size()) {
  for (size_t i = 0; i < target_.speakers.size(); ++i) {
    SpeakerVec(target_.speakers[i].azimuthDeg, target_.speakers[i].elevationDeg,
               vecs_[i].data());
  }
}

const RenderTarget& ObjectRenderer::target() const { return target_; }

void ObjectRenderer::render(const std::vector<const float*>& objectPcm,
                            int numFrames, const std::vector<OamdObject>& meta,
                            float* const* outPlanar) const {
  const int nCh = static_cast<int>(target_.speakers.size());
  // 先清零全部目标声道（含 LFE；对象随后不写 LFE）。
  for (int ch = 0; ch < nCh; ++ch) {
    std::fill(outPlanar[ch], outPlanar[ch] + numFrames, 0.f);
  }

  const int nObj = static_cast<int>(objectPcm.size());
  for (int obj = 0; obj < nObj; ++obj) {
    const float* pcm = objectPcm[obj];
    if (pcm == nullptr) continue;
    if (obj >= static_cast<int>(meta.size())) continue;
    const OamdObject& m = meta[obj];
    if (m.muted) continue;
    // 床/ISF 对象不再一律跳过：解码器把 JOC 重建行按 OAMD 对象顺序（bed→ISF→dynamic）映射后，
    // 床对象的扬声器标签已换算为表 B.10 名义方向（decoder 填充 azimuth/elevation），
    // 与目标布局同位时被硬吸附到对应扬声器（单位增益），不在布局内的标签按普通对象声像分布。
    if (!m.hasPosition) continue;

    float vo[3];
    if (m.positionIsCartesian) {
      // OAMD 房间锚定坐标（TS 103 420 §5.6.1.1）：x∈[0,1] 左→右(0.5=中)，y∈[0,1] 前→后(0.5=侧)，
      // z∈[-1,1] 下→上。转为方向向量（右/前/上）：dx=(x-0.5)*2，dy=(0.5-y)*2，dz=z。
      vo[0] = static_cast<float>((m.x - 0.5) * 2.0);
      vo[1] = static_cast<float>((0.5 - m.y) * 2.0);
      vo[2] = static_cast<float>(m.z);
      Normalize(vo);
    } else {
      SpeakerVec(static_cast<float>(m.azimuthDeg), static_cast<float>(m.elevationDeg), vo);
    }

    const float objGain =
        m.hasGain ? static_cast<float>(std::pow(10.0, m.gainDb / 20.0)) : 1.f;

    // 点积选候选（LFE 不参与）。
    int c1 = -1, c2 = -1;
    float d1 = -1e30f, d2 = -1e30f;
    for (int ch = 0; ch < nCh; ++ch) {
      if (target_.speakers[ch].isLfe) continue;
      const float d = vo[0] * vecs_[ch][0] + vo[1] * vecs_[ch][1] +
                      vo[2] * vecs_[ch][2];
      if (d > d1) {
        d2 = d1; c2 = c1;
        d1 = d;  c1 = ch;
      } else if (d > d2) {
        d2 = d;  c2 = ch;
      }
    }

    std::vector<float> g(nCh, 0.f);
    // 最近扬声器角距 ≤ ~20°（cos≥0.94）时硬吸附到该扬声器：对象与布局位对齐时单扬声器隔离
    // （官方 7.1.4 测试音 11 个对象位置：地板位角距 ≤15°、顶置位 ≈10°，次近扬声器 ≥38°）。
    constexpr float kSnapCos = 0.94f;
    if (c1 >= 0) {
      if (d1 >= kSnapCos) {
        g[c1] = 1.f;
      } else if (d1 <= 0.f || c2 < 0 || d2 <= 0.f) {
        g[c1] = 1.f;  // 后方半球/单候选兜底：最近扬声器
      } else {
        const float norm = std::sqrt(d1 * d1 + d2 * d2);
        g[c1] = d1 / norm;
        g[c2] = d2 / norm;
      }
    }

    for (int n = 0; n < numFrames; ++n) {
      const float s = pcm[n] * objGain;
      for (int ch = 0; ch < nCh; ++ch) {
        if (g[ch] != 0.f) outPlanar[ch][n] += g[ch] * s;
      }
    }
  }
}

}  // namespace lpjoc
