#include "LuminousVizView.h"
#include "VideoPreview.h"

#include "GlBackend.h"
#include "RenderCoreGl.h"
#include "VizIsaMapper.h"

#include <luminous/Geometry.h>

#include <algorithm>
#include <cmath>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr float kMinCameraDistance = 2.0f;
constexpr float kMaxCameraDistance = 14.0f;
constexpr float kMinCameraPitch = -0.25f;  // 约 -14°
constexpr float kMaxCameraPitch = 1.25f;   // 约 72°

float wrapYaw(float yaw) {
  constexpr float twoPi = juce::MathConstants<float>::twoPi;
  while (yaw > juce::MathConstants<float>::pi) yaw -= twoPi;
  while (yaw < -juce::MathConstants<float>::pi) yaw += twoPi;
  return yaw;
}

float envFloat(const char* name, float fallback) {
  const auto text = juce::SystemStats::getEnvironmentVariable(name, {});
  if (text.isEmpty()) return fallback;
  return text.getFloatValue();
}

// 与 fillSpeakersFromLayout 相同的遍历顺序：把每个扬声器槽位对到 12 槽位 ISA 通道。
void fillSpeakerIsaSlots(const luminous::SpeakerLayout& layout,
                         const luminous::render::VolumeParams& params,
                         std::array<int, luminous::render::kMaxSpeakers>& slots) {
  slots.fill(-1);
  const auto& channels = layout.channels();
  for (int i = 0; i < params.speakerCount && i < luminous::render::kMaxSpeakers; ++i) {
    const int ch = params.speakerChannel[static_cast<std::size_t>(i)];
    if (ch < 0 || ch >= static_cast<int>(channels.size())) continue;
    slots[static_cast<std::size_t>(i)] = lp::isaSlotForVizChannel(channels[static_cast<std::size_t>(ch)].name);
  }
}

// ---- M21：逐扬声器谱质心（真实 31 子带能量 × 通道占比）----
std::array<float, luminous::render::kMaxSpeakers> computeSpeakerFreq(
    const luminous::AudioVisualData& frame, const luminous::render::VolumeParams& params) {
  std::array<float, luminous::render::kMaxSpeakers> out{};
  out.fill(juce::jlimit(0.0f, 1.0f, params.freq));
  constexpr float kFreqLo = 40.0f;
  constexpr float kFreqHi = 16000.0f;
  const float denom = std::log2(kFreqHi / kFreqLo);
  for (int i = 0; i < params.speakerCount && i < luminous::render::kMaxSpeakers; ++i) {
    const int ch = params.speakerChannel[static_cast<std::size_t>(i)];
    if (ch < 0 || ch >= luminous::kMaxChannels) continue;
    double wSum = 0.0, fSum = 0.0;
    for (int b = 0; b < luminous::kNumSubBands; ++b) {
      const float e = frame.subBands[b].energy;
      const float share = frame.subBandChannelShare[b][ch];
      const float hz = frame.subBands[b].centerHz;
      if (!(e > 0.0f) || !(share > 0.0f) || !(hz > 1.0f)) continue;
      const float w = static_cast<double>(e) * static_cast<double>(share);
      const float f = std::log2(hz / kFreqLo) / denom;
      wSum += w;
      fSum += w * static_cast<double>(juce::jlimit(0.0f, 1.0f, f));
    }
    if (wSum > 1e-7) {
      out[static_cast<std::size_t>(i)] =
          juce::jlimit(0.0f, 1.0f, static_cast<float>(fSum / wSum));
    }
  }
  return out;
}

// ---- M21：金丝声弦 CPU 投影（与 volume.frag 的相机/投影公式严格同构）----
struct VizVec3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
VizVec3 vAdd(const VizVec3& a, const VizVec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
VizVec3 vSub(const VizVec3& a, const VizVec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
VizVec3 vMul(const VizVec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float vDot(const VizVec3& a, const VizVec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
VizVec3 vCross(const VizVec3& a, const VizVec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
VizVec3 vNorm(const VizVec3& a) {
  const float len = std::sqrt(std::max(1e-12f, vDot(a, a)));
  return vMul(a, 1.0f / len);
}

bool projectVizPoint(const VizVec3& wp, const VizVec3& ro, const VizVec3& fwd,
                     const VizVec3& right, const VizVec3& up, float aspect,
                     float& outX, float& outY) {
  const VizVec3 v = vSub(wp, ro);
  const float z = vDot(v, fwd);
  if (z <= 0.02f) return false;
  const float ux = vDot(v, right) / (z * 0.55f * aspect);
  const float uy = vDot(v, up) / (z * 0.55f);
  outX = ux * 0.5f + 0.5f;
  outY = uy * 0.5f + 0.5f;
  return true;
}

void buildStringSegments(luminous::render::VolumeParams& params, float aspect, double time) {
  params.stringSegCount = 0;
  if (params.vizStyle != luminous::render::VizStyle::Strings) return;
  const int speakerCount = juce::jlimit(0, luminous::render::kMaxSpeakers, params.speakerCount);
  if (speakerCount <= 0) return;
  const int segsPerString = 16;  // 最多 16 只 × 16 段 = 256 段（几何 pass，无逐像素循环）

  const float cp = std::cos(params.cameraPitch);
  const float camDirX = std::sin(params.cameraYaw) * cp;
  const float camDirY = std::sin(params.cameraPitch);
  const float camDirZ = -std::cos(params.cameraYaw) * cp;
  const VizVec3 ro = vMul({camDirX, camDirY, camDirZ}, params.cameraDistance);
  const VizVec3 fwd = vNorm(vMul(ro, -1.0f));
  const VizVec3 right = vNorm(vCross({0.0f, 1.0f, 0.0f}, fwd));
  const VizVec3 up = vCross(fwd, right);
  const VizVec3 pearlTarget{0.0f, 0.02f, 0.0f};

  for (int s = 0; s < speakerCount; ++s) {
    const float lvl = juce::jlimit(0.0f, 1.0f, params.speakerEnergy[static_cast<std::size_t>(s)]);
    if (lvl < 0.012f) continue;
    const auto& sp = params.speakers[static_cast<std::size_t>(s)];
    const VizVec3 p0{sp.x, sp.y, sp.z};
    const VizVec3 p3 = pearlTarget;
    // 用真实 PCM 波形片段求 RMS，作为弦上细微抖动的强度（避免 15fps 下逐点采样 50Hz 相位产生抖动）
    float sum2 = 0.0f;
    for (int k = 0; k < luminous::kWaveformPoints; ++k) {
      const float w = params.speakerWaveform[static_cast<std::size_t>(s)]
                                          [static_cast<std::size_t>(k)];
      sum2 += w * w;
    }
    const float shim = juce::jlimit(0.0f, 1.0f,
                                    std::sqrt(sum2 / static_cast<float>(luminous::kWaveformPoints)) * 3.5f);
    const float lift = (p0.y < 1.0f) ? 0.42f : 0.10f;
    const VizVec3 p1{p0.x * 0.66f, p0.y * 0.66f + lift, p0.z * 0.66f};
    const VizVec3 p2{p0.x * 0.24f, p0.y * 0.24f + lift * 0.55f, p0.z * 0.24f};

    bool prevValid = false;
    float prevX = 0.0f, prevY = 0.0f, prevU = 0.0f;
    for (int k = 0; k <= segsPerString; ++k) {
      const float u = static_cast<float>(k) / static_cast<float>(segsPerString);
      const float m = 1.0f - u;
      const float b0 = m * m * m;
      const float b1 = 3.0f * m * m * u;
      const float b2 = 3.0f * m * u * u;
      const float b3 = u * u * u;
      VizVec3 b = vAdd(vAdd(vMul(p0, b0), vMul(p1, b1)), vAdd(vMul(p2, b2), vMul(p3, b3)));
      const float env = std::sin(juce::MathConstants<float>::pi * u);
      const float wob = env * (0.008f + 0.045f * lvl) *
                        std::sin(juce::MathConstants<float>::twoPi *
                                 (u * 1.8f - static_cast<float>(time) * 1.15f + static_cast<float>(s) * 0.27f));
      b.y += wob + env * 0.018f * shim *
                       std::sin(juce::MathConstants<float>::twoPi *
                                (u * 2.5f - static_cast<float>(time) * 1.9f + static_cast<float>(s) * 0.31f));
      b.x += env * 0.008f * lvl *
             std::sin(juce::MathConstants<float>::twoPi *
                      (u * 1.5f + static_cast<float>(time) * 0.8f + static_cast<float>(s) * 0.43f));

      float x = 0.0f, y = 0.0f;
      const bool valid = projectVizPoint(b, ro, fwd, right, up, aspect, x, y);
      if (valid && prevValid && params.stringSegCount < luminous::render::kMaxStringSegments) {
        auto& seg = params.stringSegments[static_cast<std::size_t>(params.stringSegCount++)];
        seg.x0 = prevX;
        seg.y0 = prevY;
        seg.x1 = x;
        seg.y1 = y;
        seg.speaker = static_cast<float>(s);
        seg.u = 0.5f * (prevU + u);
        seg.u0 = prevU;
        seg.u1 = u;
        // 与 volume.frag 的 familyOf / vizFamilyColor 同口径（0 前置 / 1 环绕 / 2 顶置）
        const VizVec3 sd = vNorm(p0);
        seg.family = (sd.y > 0.30f) ? 2.0f : (sd.z > 0.20f ? 0.0f : 1.0f);
      }
      prevValid = valid;
      prevX = x;
      prevY = y;
      prevU = u;
    }
  }
}

// ---- A03 文字叠加层：GL 330 core 全屏三角形 + 预乘 alpha 文字纹理 ----
// 顶点着色器用 gl_VertexID 生成覆盖视口的单个三角形，不需要顶点缓冲。
constexpr const char* kOverlayVert = R"GLSL(#version 330 core
out vec2 vUv;
void main() {
  vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
  vUv = p * 0.5 + 0.5;
  gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

// 纹理第 0 行是图像顶部，而 GL 纹理 v=0 在底部 → v 轴翻转采样。
constexpr const char* kOverlayFrag = R"GLSL(#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uOverlay;
void main() {
  fragColor = texture(uOverlay, vec2(vUv.x, 1.0 - vUv.y));
}
)GLSL";

unsigned int compileOverlayShader(unsigned int type, const char* source) {
  using namespace juce::gl;
  const GLuint shader = glCreateShader(static_cast<GLenum>(type));
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024] = {};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    juce::Logger::writeToLog(juce::String("LuminousViz overlay shader: ") + juce::String::fromUTF8(log));
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

}  // namespace

LuminousVizView::LuminousVizView(PlayerEngine& engine, bool softwareAnalysisOnly)
    : engine_(engine), softwareOnly_(softwareAnalysisOnly) {
  // 不设 opaque：GL 上下文没起来时父组件的主题底色能透出来
  setOpaque(softwareOnly_);
  setMouseCursor(juce::MouseCursor::NormalCursor);

  {
    const juce::ScopedLock l(paramsLock_);
    baseParams_.posA = luminous::render::toGlSpace(luminous::cart(0.0, 8.0, 1.35));
    baseParams_.exposure = 1.0f;
    baseParams_.jetStyle = luminous::render::JetStyle::Particles;
    auto initialLayout = luminous::SpeakerLayout::fromPreset("7.1.4");
    luminous::render::fillSpeakersFromLayout(initialLayout, baseParams_);
    fillSpeakerIsaSlots(initialLayout, baseParams_, speakerIsaSlot_);
    layoutName_ = juce::String(initialLayout.name());
  }

  applyCameraFromEnvironment();
  applyEnvOverrides();
  renderScaleOverride_ = envFloat("LP_VIZ_RENDER_SCALE", 0.0f);

  snapshotPath_ = juce::SystemStats::getEnvironmentVariable("LP_VIZ_SNAPSHOT", {});
  snapshotDelaySeconds_ =
      juce::jmax(0.0, static_cast<double>(envFloat("LP_VIZ_SNAPSHOT_DELAY", 2.0f)));

  if (softwareOnly_) {
    // 纯 2D 声场分析视图：不创建/附加任何 OpenGL 上下文，避免与独立多球 GL 抢核显与 SwapBuffers。
    vizStyle_.store(1, std::memory_order_relaxed);
    startSeconds_ = juce::Time::getMillisecondCounterHiRes() * 0.001;
    setWantsKeyboardFocus(false);
    startTimerHz(30);
    return;
  }

  // 排障/兜底开关：LP_DISABLE_GL=1 时不创建 GL 上下文，主组件检测到错误后自动切经典金球。
  if (juce::SystemStats::getEnvironmentVariable("LP_DISABLE_GL", {}).isNotEmpty()) {
    {
      const juce::ScopedLock l(errLock_);
      lastError_ = "OpenGL disabled by LP_DISABLE_GL";
    }
    ready_.store(false);
    return;
  }

  // 体积 shader 用 GLSL 330 core；JUCE 8 只能选 3.2 / 4.1 / 4.3 core，
  // 4.1 core 同时是 macOS 的上限且向下兼容 #version 330 core（Windows 驱动亦然）
  context_.setOpenGLVersionRequired(juce::OpenGLContext::openGL4_1);
  context_.setRenderer(this);
  context_.setComponentPaintingEnabled(false);
  // 改为定时器驱动的 30 Hz 渲染（见 timerCallback），降低核显与 CPU 负载，
  // 避免体积渲染挤占后台解码/缓存线程导致欠载和显卡驱动挂起。
  context_.setContinuousRepainting(false);

  context_.attachTo(*this);
  contextAttached_ = true;
  // 自驱动 30 Hz 触发（主界面 30 Hz repaint 经子窗 WM_PAINT 也会触发）；renderOpenGL 开头有
  // 最小帧间隔闸门，JOC 实时解码期间放宽到 62 ms（约 15 fps）给解码线程让路，其余 31 ms（约 30 fps）。
  startTimerHz(30);
}

LuminousVizView::~LuminousVizView() {
  stopTimer();
  // 先让 GL 线程收尾（openGLContextClosing 里 release），再析构渲染器
  if (contextAttached_) {
    context_.detach();
    contextAttached_ = false;
  }
}

void LuminousVizView::detachOpenGL() {
  if (softwareOnly_ || !contextAttached_) return;
  stopTimer();
  context_.detach();
  contextAttached_ = false;
  lastTriggerMs_ = -1.0;
  lastRenderStartMs_ = -1.0;
}

void LuminousVizView::attachOpenGL() {
  if (softwareOnly_ || contextAttached_) return;
  lastTriggerMs_ = -1.0;
  lastRenderStartMs_ = -1.0;
  diagRenderLogged_ = 0;
  auto* top = getTopLevelComponent();
  juce::Logger::writeToLog("VizDiag attachOpenGL before: showing=" + juce::String(isShowing() ? 1 : 0) +
                           " vis=" + juce::String(isVisible() ? 1 : 0) +
                           " peer=" + juce::String(getPeer() != nullptr ? 1 : 0) +
                           " hwnd=" + juce::String::toHexString((juce::pointer_sized_int)getWindowHandle()) +
                           " top=" + (top ? top->getName() : juce::String("null")) +
                           " topHwnd=" + juce::String::toHexString((juce::pointer_sized_int)(top ? top->getWindowHandle() : nullptr)) +
                           " bounds=" + getBounds().toString());
  context_.attachTo(*this);
  contextAttached_ = true;
  startTimerHz(30);
  context_.triggerRepaint();
  juce::Logger::writeToLog("VizDiag attachOpenGL after: attached=" + juce::String(context_.isAttached() ? 1 : 0) +
                           " hwnd=" + juce::String::toHexString((juce::pointer_sized_int)getWindowHandle()));
}

juce::Rectangle<float> LuminousVizView::detachedFullscreenButtonBounds(float w, float h) {
  (void)h;
  const float margin = 14.0f, bw = 108.0f, bh = 30.0f;
  return {w - margin - bw, margin, bw, bh};
}

juce::Rectangle<float> LuminousVizView::detachedReattachButtonBounds(float w, float h) {
  (void)h;
  const float margin = 14.0f, gap = 8.0f, bw = 100.0f, bh = 30.0f;
  return {w - margin - 108.0f - gap - bw, margin, bw, bh};
}

void LuminousVizView::setDetachedChromeEnabled(bool enabled, std::function<void()> onToggleFullscreen,
                                               std::function<void()> onReattach) {
  onDetachedFullscreen_ = std::move(onToggleFullscreen);
  onDetachedReattach_ = std::move(onReattach);
  detachedChromeEnabled_.store(enabled, std::memory_order_relaxed);
  if (!enabled) {
    detachedFullscreen_.store(false, std::memory_order_relaxed);
    setMouseCursor(juce::MouseCursor::NormalCursor);
  } else {
    setWantsKeyboardFocus(true);
  }
  overlayDirty_.store(true, std::memory_order_relaxed);
}

void LuminousVizView::timerCallback() {
  if (!isShowing()) return;
  if (softwareOnly_) {
    // 主窗 2D 声场分析：与音频时钟同步刷新，但 2 核机上 30 Hz 软件整幅重绘约吃掉 1/4 核，
    // 降到 20 Hz（播放）/ 4 Hz（暂停）既保持读数顺滑，又把 CPU 让给实时 JOC 解码与分析线程。
    const double intervalMs = engine_.isPlaying() ? 66.0 : 250.0;
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (lastTriggerMs_ > 0.0 && nowMs - lastTriggerMs_ < intervalMs) return;
    lastTriggerMs_ = nowMs;
    repaint();
    return;
  }
  // v3 关键修复：JUCE 每收到一次 triggerRepaint 都会做一次 SwapBuffers（旧 Intel 驱动在
  // SwapBuffers 里忙等约 20 ms，且与渲染分辨率无关）。此前定时器固定 30 Hz 触发，即使
  // renderOpenGL 开头被最小帧间隔闸门跳过绘制，仍然每秒空转 30 次 SwapBuffers，lp-gl 线程
  // 恒定吃掉约 60% 单核（播放/暂停都一样）。这里把「触发」本身降到目标可视化帧率：
  // 实测 30 fps 时 lp-gl 占单核 46.5%、整机 205%，系统命令开始阻塞；15 fps 时仅约 7%，
  // 系统保持可响应，因此这里把「触发」本身钉在约 15 fps（30 Hz 定时器每 2 拍一次），
  // 暂停/结束约 3 fps。
  const bool playing = engine_.isPlaying();
  // 声场分析是 2D 仪表盘（不跑 3D 体积渲染），可安全提到 30 Hz 刷新让 RTA / 数值更跟手；
  // 体积多球仍保持 15 fps 给 JOC 解码让路。
  const bool analysisStyle = vizStyle_.load(std::memory_order_relaxed) == 1;
  const double intervalMs = playing ? (analysisStyle ? 33.0 : 60.0) : 300.0;
  const double nowMs = juce::Time::getMillisecondCounterHiRes();
  if (lastTriggerMs_ > 0.0 && nowMs - lastTriggerMs_ < intervalMs) return;
  lastTriggerMs_ = nowMs;
  context_.triggerRepaint();
}

void LuminousVizView::applyCameraFromEnvironment() {
  cameraYaw_.store(juce::degreesToRadians(envFloat("LP_VIZ_CAM_YAW", 0.0f)));
  cameraPitch_.store(juce::jlimit(
      kMinCameraPitch, kMaxCameraPitch,
      juce::degreesToRadians(envFloat("LP_VIZ_CAM_PITCH", juce::radiansToDegrees(0.0364f)))));
  cameraDistance_.store(juce::jlimit(kMinCameraDistance, kMaxCameraDistance,
                                     envFloat("LP_VIZ_CAM_DIST", 5.5036f)));
}

void LuminousVizView::applyEnvOverrides() {
  const auto jet = juce::SystemStats::getEnvironmentVariable("LP_VIZ_JET", {});
  if (jet == "waveform")
    setJetStyle(luminous::render::JetStyle::Waveform);
  else if (jet == "off" || jet == "0")
    setJetStyle(luminous::render::JetStyle::Off);
  else if (jet == "particles")
    setJetStyle(luminous::render::JetStyle::Particles);
}

void LuminousVizView::resetCamera() {
  cameraYaw_.store(0.0f);
  cameraPitch_.store(0.0364f);
  cameraDistance_.store(5.5036f);
}

void LuminousVizView::setLayout(const luminous::SpeakerLayout& layout) {
  if (layout.empty()) return;
  const juce::ScopedLock l(paramsLock_);
  luminous::render::fillSpeakersFromLayout(layout, baseParams_);
  fillSpeakerIsaSlots(layout, baseParams_, speakerIsaSlot_);
  layoutName_ = juce::String(layout.name());
}

void LuminousVizView::setJetStyle(luminous::render::JetStyle style) {
  const juce::ScopedLock l(paramsLock_);
  baseParams_.jetStyle = style;
}

void LuminousVizView::setVideoMailbox(std::shared_ptr<VideoFrameMailbox> mailbox) {
  const juce::ScopedLock l(paramsLock_);
  videoMailbox_ = std::move(mailbox);
}

void LuminousVizView::setOverlayPainter(OverlayPainter painter) {
  const juce::ScopedLock l(paramsLock_);
  overlayPainter_ = std::move(painter);
  overlayDirty_.store(true, std::memory_order_relaxed);
}

juce::String LuminousVizView::lastGlError() const {
  const juce::ScopedLock l(errLock_);
  return lastError_;
}

// ---------------- 鼠标：拖动环绕 / 滚轮缩放 / 双击复位（与原 Luminous VolumeView 同一套操作） ----------------
void LuminousVizView::mouseMove(const juce::MouseEvent& e) {
  if (!detachedChromeEnabled_.load(std::memory_order_relaxed)) return;
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const bool over = detachedFullscreenButtonBounds(w, h).contains(e.position) ||
                    detachedReattachButtonBounds(w, h).contains(e.position);
  setMouseCursor(over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void LuminousVizView::mouseDown(const juce::MouseEvent& e) {
  if (detachedChromeEnabled_.load(std::memory_order_relaxed)) {
    const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
    if (detachedFullscreenButtonBounds(w, h).contains(e.position)) {
      if (onDetachedFullscreen_) onDetachedFullscreen_();
      return;
    }
    if (detachedReattachButtonBounds(w, h).contains(e.position)) {
      if (onDetachedReattach_) onDetachedReattach_();
      return;
    }
  }
  if (detachedChromeEnabled_.load(std::memory_order_relaxed)) grabKeyboardFocus();
  else if (auto* p = getParentComponent()) p->grabKeyboardFocus();
  if (e.mods.isPopupMenu()) return;
  dragging_ = true;
  dragStart_ = e.getPosition();
  dragStartYaw_ = cameraYaw_.load();
  dragStartPitch_ = cameraPitch_.load();
  setMouseCursor(juce::MouseCursor::DraggingHandCursor);
}

void LuminousVizView::mouseUp(const juce::MouseEvent&) {
  dragging_ = false;
  setMouseCursor(juce::MouseCursor::NormalCursor);
}

void LuminousVizView::mouseDrag(const juce::MouseEvent& e) {
  if (!dragging_) return;
  const auto delta = e.getPosition() - dragStart_;
  cameraYaw_.store(wrapYaw(dragStartYaw_ - static_cast<float>(delta.x) * 0.008f));
  cameraPitch_.store(juce::jlimit(kMinCameraPitch, kMaxCameraPitch,
                                  dragStartPitch_ + static_cast<float>(delta.y) * 0.006f));
}

void LuminousVizView::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) {
  const float current = cameraDistance_.load();
  const float next = current * std::exp(-wheel.deltaY * 0.9f);
  cameraDistance_.store(juce::jlimit(kMinCameraDistance, kMaxCameraDistance, next));
}

void LuminousVizView::mouseDoubleClick(const juce::MouseEvent&) { resetCamera(); }

// ---------------- OpenGLRenderer ----------------
void LuminousVizView::paint(juce::Graphics& g) {
  if (softwareOnly_) {
    paintSoftwareAnalysis(g);
    return;
  }
  // 只在 GL 尚未起来（或失败）时可见
  g.fillAll(juce::Colour(0xff05070c));
  const auto err = lastGlError();
  if (!ready_.load() && err.isNotEmpty()) {
    g.setColour(juce::Colour(0xffc0504d));
    g.setFont(juce::FontOptions(13.0f));
    g.drawFittedText("Luminous GL: " + err, getLocalBounds().reduced(24), juce::Justification::centred, 4);
  }
}

bool LuminousVizView::keyPressed(const juce::KeyPress& key) {
  if ((key == juce::KeyPress::spaceKey || key.getTextCharacter() == ' ') && onSpaceKey_) {
    onSpaceKey_();
    return true;
  }
  return false;
}

void LuminousVizView::paintSoftwareAnalysis(juce::Graphics& g) {
  const double tStart = juce::Time::getMillisecondCounterHiRes();
  const int w = getWidth();
  const int h = getHeight();
  if (w <= 0 || h <= 0) return;
  const bool playing = engine_.isPlaying();
  const double t = juce::Time::getMillisecondCounterHiRes() * 0.001 - startSeconds_;
  luminous::render::VolumeParams params;
  std::array<int, luminous::render::kMaxSpeakers> speakerSlots{};
  OverlayPainter painter;
  {
    const juce::ScopedLock l(paramsLock_);
    params = baseParams_;
    speakerSlots = speakerIsaSlot_;
    painter = overlayPainter_;
  }
  const luminous::AudioVisualData frame = engine_.vizLatest();
  luminous::render::applyAudioFrame(frame, gains_, params, &smoother_, t);
  if (playing) {
    const ic::MeterFrame meter = engine_.latestSlotMeter();
    lp::applyIsaViz(meter, speakerSlots, params);
  }
  params.speakerFreq = computeSpeakerFreq(frame, params);
  updateAnalysisModel(playing, frame, params, speakerSlots);
  if (painter) painter(g, w, h, &analysisModel_);
  else g.fillAll(juce::Colour(0xff070605));
  frameRendered_.store(true);
  if (std::getenv("LP_SYNC_DEBUG")) {
    static double acc = 0.0, mx = 0.0;
    static int n = 0;
    static juce::int64 lastLog = 0;
    const double ms = juce::Time::getMillisecondCounterHiRes() - tStart;
    acc += ms;
    mx = std::max(mx, ms);
    ++n;
    const juce::int64 now = juce::Time::getCurrentTime().toMilliseconds();
    if (lastLog == 0) lastLog = now;
    if (now - lastLog >= 1000) {
      const char* tmp = std::getenv("TEMP");
      const std::string p = std::string(tmp ? tmp : ".") + "\\lp_sync_debug.log";
      if (std::FILE* f = std::fopen(p.c_str(), "a")) {
        std::fprintf(f, "swpaint n=%d avg=%.1fms max=%.1fms\n", n, acc / n, mx);
        std::fclose(f);
      }
      acc = 0.0; mx = 0.0; n = 0; lastLog = now;
    }
  }
}

void LuminousVizView::newOpenGLContextCreated() {
#ifdef _WIN32
  // M19：GL 线程降到 BELOW_NORMAL，让 Windows 调度器把它放到另一颗物理核，
  // 避免与 HIGHEST 优先级的 JOC 实时解码线程共享物理核（SMT 争用会拖慢解码导致欠载）。
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
  static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-gl");
  if (std::getenv("LP_THREAD_LOG")) {
    if (const char* tmp = std::getenv("TEMP")) {
      std::string p = std::string(tmp) + "\\lp_thread_ids.log";
      if (FILE* f = std::fopen(p.c_str(), "a")) {
        std::fprintf(f, "lp-gl %lu\n", static_cast<unsigned long>(GetCurrentThreadId()));
        std::fclose(f);
      }
    }
  }
#endif
  const bool ok = renderer_.initialise();
  if (!ok) {
    const auto err = renderer_.lastError();
    {
      const juce::ScopedLock l(errLock_);
      lastError_ = err;
    }
    juce::Logger::writeToLog("LuminousViz: renderer initialise FAILED: " + err);
    ready_.store(false);
    return;
  }
#ifdef _WIN32
  // 仅在确认 OpenGL 3.3+ 管线就绪后才调 swap interval 扩展，避免在旧上下文里碰驱动扩展。
  context_.setSwapInterval(0);
#endif
  {
    const juce::ScopedLock l(errLock_);
    lastError_.clear();
  }
  juce::Logger::writeToLog("LuminousViz: GL ready | " + luminous::render::describeGlContext() +
                           (renderer_.isHdr() ? " | HDR RGBA16F" : " | RGBA8 (no HDR)"));
  startSeconds_ = juce::Time::getMillisecondCounterHiRes() * 0.001;
  frameRendered_.store(false);
  snapshotTaken_ = false;
  videoTexture_ = 0;
  videoTexW_ = videoTexH_ = 0;
  videoSeenSeq_ = 0;
  videoWallActive_ = false;
  speakerHistoryEntries_.clear();
  initOverlayGl();
  ready_.store(true);
}

// ---------------- M20 前墙视频纹理 ----------------
void LuminousVizView::releaseVideoGl() {
  using namespace juce::gl;
  if (videoTexture_ != 0) {
    GLuint t = static_cast<GLuint>(videoTexture_);
    glDeleteTextures(1, &t);
    videoTexture_ = 0;
  }
  videoTexW_ = videoTexH_ = 0;
  videoWallActive_ = false;
}

void LuminousVizView::updateVideoTexture(const std::shared_ptr<VideoFrameMailbox>& mailbox) {
  using namespace juce::gl;
  videoWallActive_ = false;
  if (!mailbox) return;
  int w = 0, h = 0;
  std::uint64_t seen = videoSeenSeq_;
  if (mailbox->copyIfNew(seen, w, h, videoScratch_)) {
    videoSeenSeq_ = seen;
    if (w > 0 && h > 0 && videoScratch_.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3u) {
      if (videoTexture_ == 0) {
        GLuint t = 0;
        glGenTextures(1, &t);
        videoTexture_ = t;
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(videoTexture_));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      } else {
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(videoTexture_));
      }
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, videoScratch_.data());
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glBindTexture(GL_TEXTURE_2D, 0);
      videoTexW_ = w;
      videoTexH_ = h;
      videoWallActive_ = true;
    } else {
      // mailbox 被清空（换文件 / 停止预览）：隐藏前墙视频
      videoTexW_ = videoTexH_ = 0;
      videoWallActive_ = false;
    }
  } else {
    videoWallActive_ = videoTexW_ > 0 && videoTexH_ > 0 && videoTexture_ != 0;
  }
}

// ---------------- GL 文字叠加层 ----------------
void LuminousVizView::initOverlayGl() {
  using namespace juce::gl;
  releaseOverlayGl();
  const unsigned int vs = compileOverlayShader(GL_VERTEX_SHADER, kOverlayVert);
  const unsigned int fs = compileOverlayShader(GL_FRAGMENT_SHADER, kOverlayFrag);
  if (vs == 0 || fs == 0) {
    if (vs != 0) glDeleteShader(static_cast<GLuint>(vs));
    if (fs != 0) glDeleteShader(static_cast<GLuint>(fs));
    return;
  }
  const GLuint program = glCreateProgram();
  glAttachShader(program, static_cast<GLuint>(vs));
  glAttachShader(program, static_cast<GLuint>(fs));
  glLinkProgram(program);
  glDeleteShader(static_cast<GLuint>(vs));
  glDeleteShader(static_cast<GLuint>(fs));
  GLint ok = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[1024] = {};
    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    juce::Logger::writeToLog(juce::String("LuminousViz overlay link: ") + juce::String::fromUTF8(log));
    glDeleteProgram(program);
    return;
  }
  overlayProgram_ = program;
  GLuint vao = 0, tex = 0;
  glGenVertexArrays(1, &vao);
  overlayVao_ = vao;
  glGenTextures(1, &tex);
  overlayTex_ = tex;
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  overlayTexW_ = overlayTexH_ = 0;
  overlayFrameStampMs_ = -1.0;
}

void LuminousVizView::releaseOverlayGl() {
  using namespace juce::gl;
  if (overlayTex_ != 0) { GLuint t = static_cast<GLuint>(overlayTex_); glDeleteTextures(1, &t); overlayTex_ = 0; }
  if (overlayVao_ != 0) { GLuint v = static_cast<GLuint>(overlayVao_); glDeleteVertexArrays(1, &v); overlayVao_ = 0; }
  if (overlayProgram_ != 0) { glDeleteProgram(static_cast<GLuint>(overlayProgram_)); overlayProgram_ = 0; }
  overlayTexW_ = overlayTexH_ = 0;
  overlayFrameStampMs_ = -1.0;
}

void LuminousVizView::renderOverlayGl(int pixelWidth, int pixelHeight) {
  if (!overlayEnabled_.load(std::memory_order_relaxed)) return;
  if (overlayProgram_ == 0 || overlayTex_ == 0) return;
  OverlayPainter painter;
  {
    const juce::ScopedLock l(paramsLock_);
    painter = overlayPainter_;
  }
  if (!painter) return;
  using namespace juce::gl;

  const int logicalW = juce::jmax(1, getWidth());
  const int logicalH = juce::jmax(1, getHeight());

  // 演示叠加层 15 Hz 重建；声场分析仪表盘 30 Hz 重建（与仪表盘帧率对齐，RTA/数值顺滑）；
  // 独立窗静态 chrome 只在 dirty/尺寸变化时重建（不再 15 Hz 空转软件绘图层）。
  const bool analysisStyle = vizStyle_.load(std::memory_order_relaxed) == 1;
  const bool periodic = overlayPeriodic_.load(std::memory_order_relaxed);
  const double rebuildMs = analysisStyle ? 30.0 : 66.0;
  const double nowMs = juce::Time::getMillisecondCounterHiRes();
  const bool dirty = overlayDirty_.exchange(false, std::memory_order_relaxed);
  const bool sizeChanged = overlayTexW_ != logicalW || overlayTexH_ != logicalH;
  const bool needRebuild = dirty || sizeChanged || overlayFrameStampMs_ < 0.0 ||
                           (periodic && nowMs - overlayFrameStampMs_ >= rebuildMs);
  if (needRebuild) {
    if (!overlayImage_.isValid() || overlayImage_.getWidth() != logicalW || overlayImage_.getHeight() != logicalH) {
      // 必须用纯软件 Image：GL 线程上创建默认 NativeImageType 会驱动 Direct2D Image，
      // 与主界面 D2D/OpenGL 并发时会在 readFromDirect2DBitmap 里失败并崩溃。
      overlayImage_ = juce::Image(juce::Image::ARGB, logicalW, logicalH, true, juce::SoftwareImageType());
      overlayRgba_.resize(static_cast<std::size_t>(logicalW) * static_cast<std::size_t>(logicalH) * 4);
    } else {
      overlayImage_.clear(overlayImage_.getBounds(), juce::Colours::transparentBlack);
    }
    {
      juce::Graphics g(overlayImage_);
      g.addTransform(juce::AffineTransform::scale(static_cast<float>(pixelWidth) / static_cast<float>(logicalW),
                                                  static_cast<float>(pixelHeight) / static_cast<float>(logicalH)));
      painter(g, logicalW, logicalH, &analysisModel_);
    }
    // JUCE Image 是预乘 ARGB；逐像素取分量重排为 RGBA（保持预乘，配合 GL_ONE / ONE_MINUS_SRC_ALPHA）
    juce::Image::BitmapData data(overlayImage_, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < logicalH; ++y) {
      const auto* src = reinterpret_cast<const juce::PixelARGB*>(data.getLinePointer(y));
      auto* dst = overlayRgba_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(logicalW) * 4;
      for (int x = 0; x < logicalW; ++x) {
        const juce::PixelARGB px = src[x];
        dst[x * 4 + 0] = px.getRed();
        dst[x * 4 + 1] = px.getGreen();
        dst[x * 4 + 2] = px.getBlue();
        dst[x * 4 + 3] = px.getAlpha();
      }
    }
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(overlayTex_));
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (sizeChanged)
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, logicalW, logicalH, 0, GL_RGBA, GL_UNSIGNED_BYTE, overlayRgba_.data());
    else
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, logicalW, logicalH, GL_RGBA, GL_UNSIGNED_BYTE, overlayRgba_.data());
    overlayTexW_ = logicalW;
    overlayTexH_ = logicalH;
    overlayFrameStampMs_ = nowMs;
  }

  // 合成到默认帧缓冲（renderer_.render 已恢复默认 FBO）
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, pixelWidth, pixelHeight);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glUseProgram(static_cast<GLuint>(overlayProgram_));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(overlayTex_));
  glUniform1i(glGetUniformLocation(static_cast<GLuint>(overlayProgram_), "uOverlay"), 0);
  glBindVertexArray(static_cast<GLuint>(overlayVao_));
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
}

void LuminousVizView::renderOpenGL() {
  if (!renderer_.isReady()) {
    luminous::render::clearToTheme();
    return;
  }

  // M19 性能修复（关键）：JUCE 在 Windows 上用隐藏的占位子窗承载 GL，主窗口的 30 Hz repaint
  // 经其 WM_PAINT→handleCommandMessage→triggerRepaint 再额外触发 GL；叠加本组件 30 Hz 定时器会到
  // 60–65 fps。实测每次 renderFrame 即使 renderOpenGL 本体仅 0.1 ms，驱动 SwapBuffers/呈现仍耗掉
  // ~20 ms 级 CPU，在 2 核核显机器上会与后台解码/缓存线程抢核导致偶发欠载。
  // 这里按最小帧间隔真正限帧（30 fps），被跳过的帧在 callbacks 内直接返回，保留上一帧。
  const bool playing = engine_.isPlaying();
  // 暂停/播完后的静态画面降到约 3 fps，避免静止时仍持续占满核显/CPU。
  // v3：SwapBuffers 自激循环修复 + 着色器像素级剔除/单遍球体优化后，GL 绘制本身大幅变便宜；
  // 播放期原生分辨率 1.0：体积多球约 15 fps 给解码让路；声场分析不跑体积光线步进，
  // 提到 30 fps 让 31 子带 RTA / 数值刷新顺滑。暂停降到约 3 fps。
  // 如设备仍吃紧，可用 LP_VIZ_RENDER_SCALE 环境变量强制降档。
  const bool analysisNow = vizStyle_.load(std::memory_order_relaxed) == 1;
  const double minFrameMs = playing ? (analysisNow ? 30.0 : 55.0) : 280.0;
  const double renderNowMs = juce::Time::getMillisecondCounterHiRes();
  if (lastRenderStartMs_ > 0.0 && renderNowMs - lastRenderStartMs_ < minFrameMs) return;
  lastRenderStartMs_ = renderNowMs;
  if (diagRenderLogged_ < 4) {
    ++diagRenderLogged_;
    auto* top = getTopLevelComponent();
    juce::Logger::writeToLog("VizDiag render#" + juce::String(diagRenderLogged_) +
                             " ready=" + juce::String(ready_.load() ? 1 : 0) +
                             " showing=" + juce::String(isShowing() ? 1 : 0) +
                             " size=" + juce::String(getWidth()) + "x" + juce::String(getHeight()) +
                             " hwnd=" + juce::String::toHexString((juce::pointer_sized_int)getWindowHandle()) +
                             " top=" + (top ? top->getName() : juce::String("null")));
  }

  const double now = renderNowMs * 0.001;
  const double t = now - startSeconds_;

  // GL 视口是物理像素；高 DPI 屏必须乘渲染缩放
  const double scale = context_.getRenderingScale();
  const int pixelWidth = juce::jmax(1, juce::roundToInt(getWidth() * scale));
  const int pixelHeight = juce::jmax(1, juce::roundToInt(getHeight() * scale));

  luminous::render::VolumeParams params;
  std::array<int, luminous::render::kMaxSpeakers> speakerSlots{};
  std::shared_ptr<VideoFrameMailbox> videoMailbox;
  {
    const juce::ScopedLock l(paramsLock_);
    params = baseParams_;
    speakerSlots = speakerIsaSlot_;
    videoMailbox = videoMailbox_;
  }
  // M20：把解码线程最新视频帧上传为前墙纹理（仅新帧才上传）
  updateVideoTexture(videoMailbox);

  // 每帧取最近一帧分析（无会话时为全零帧 → 房间与扬声器仍在，球簇自然淡出）
  const luminous::AudioVisualData frame = engine_.vizLatest();
  luminous::render::applyAudioFrame(frame, gains_, params, &smoother_, t);

  // M5：整体声场（位置 E / 亮度 P / 扩散度 D / 逐通道射线 / 相关系数）由
  // 同一份 ISA MeterFrame 驱动；暂停时不覆盖，交给上面的静音帧自然衰减。
  if (playing) {
    const ic::MeterFrame meter = engine_.latestSlotMeter();
    lp::applyIsaViz(meter, speakerSlots, params);
  }

  // 播放期原生渲染（1.0）：高分辨率大屏/75 英寸以上展示需要清晰锐利的线条与球体；
  // 通过着色器逐像素包围盒剔除、单遍球体累积与早期阈值判断把 HD520 核显成本压到可承受范围。
  params.renderScale = renderScaleOverride_ > 0.05f ? renderScaleOverride_ : 1.0f;

  params.cameraYaw = cameraYaw_.load(std::memory_order_relaxed);
  params.cameraPitch = cameraPitch_.load(std::memory_order_relaxed);
  params.cameraDistance = cameraDistance_.load(std::memory_order_relaxed);
  params.videoWallEnabled = videoWallEnabled_.load(std::memory_order_relaxed) && videoWallActive_ && videoTexture_ != 0;
  params.videoTexture = videoWallEnabled_.load(std::memory_order_relaxed) ? videoTexture_ : 0;
  params.videoWidth = videoTexW_;
  params.videoHeight = videoTexH_;

  // M21：只有两种可视化风格：0 体积多球 / 1 声场分析（原声波池/声弦/极光已移除）。
  const auto style = static_cast<luminous::render::VizStyle>(
      vizStyle_.load(std::memory_order_relaxed));
  params.vizStyle = style;
  params.speakerFreq = computeSpeakerFreq(frame, params);

  if (style == luminous::render::VizStyle::Analysis) {
    // 声场分析：不渲染 3D 房间，直接准备真实数据快照交给 2D 仪表盘叠加层。
    // 暂停/播完后保持最后一帧有效快照（数值冻结，仅改为“已暂停 · 保持”），
    // 避免静音衰减把整张仪表盘清成“等待音频信号”。
    updateAnalysisModel(playing, frame, params, speakerSlots);

    // 分析页由不透明叠加纹理铺满；先清默认帧缓冲避免任何残留。
    using namespace juce::gl;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, pixelWidth, pixelHeight);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.018f, 0.014f, 0.011f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
  } else {
    analysisModel_.valid = false;
    analysisDyn_ = AnalysisDynamicsState{};
    renderer_.render(pixelWidth, pixelHeight, t, params);
  }
  frameRendered_.store(true);

  // 叠加层：A03 演示文字或声场分析仪表盘，合成进 GL 帧（原生 GL 子窗口会盖住普通 JUCE 子组件）
  renderOverlayGl(pixelWidth, pixelHeight);

  // 回归截图：LP_VIZ_SNAPSHOT 指向 png 时，启动后 delay 秒从帧缓冲导出（含叠加层）
  if (!snapshotTaken_ && snapshotPath_.isNotEmpty() && t >= snapshotDelaySeconds_) {
    snapshotTaken_ = true;
    saveSnapshot(pixelWidth, pixelHeight);
  }
}

void LuminousVizView::updateAnalysisModel(bool playing, const luminous::AudioVisualData& frame,
                                          const luminous::render::VolumeParams& params,
                                          const std::array<int, luminous::render::kMaxSpeakers>& speakerSlots) {
    if (!playing && analysisModel_.valid) {
      analysisModel_.playing = false;
    } else {
      VizAnalysisModel am;
      am.valid = playing || frame.fullBand.energy > 1e-4f || params.lfeEnergy > 1e-4f;
      am.playing = playing;
      am.slotPresent.fill(0);
      am.slotEnergy.fill(0.0f);
      am.slotFreq.fill(0.5f);
      for (int i = 0; i < params.speakerCount && i < luminous::render::kMaxSpeakers; ++i) {
        const int slot = speakerSlots[static_cast<std::size_t>(i)];
        if (slot < 0 || slot >= 12 || slot == 3) continue;
        am.slotPresent[static_cast<std::size_t>(slot)] = 1;
        am.slotEnergy[static_cast<std::size_t>(slot)] =
            juce::jlimit(0.0f, 1.0f, params.speakerEnergy[static_cast<std::size_t>(i)]);
        am.slotFreq[static_cast<std::size_t>(slot)] =
            juce::jlimit(0.0f, 1.0f, params.speakerFreq[static_cast<std::size_t>(i)]);
        am.slotPos[static_cast<std::size_t>(slot)] = params.speakers[static_cast<std::size_t>(i)];
      }
      // LFE 独立低频通道（ISA 槽 3），无方向，不进入扬声器位置环
      am.slotPresent[3] = 1;
      am.slotEnergy[3] = juce::jlimit(0.0f, 1.0f, params.lfeEnergy);
      am.slotFreq[3] = 0.0f;
      am.slotPos[3] = {0.0f, 0.0f, 0.0f};

      am.subBandCount = std::min(31, luminous::kNumSubBands);
      for (int b = 0; b < am.subBandCount; ++b) {
        am.subBandEnergy[static_cast<std::size_t>(b)] = juce::jlimit(0.0f, 1.0f, frame.subBands[b].energy);
        am.subBandHz[static_cast<std::size_t>(b)] = frame.subBands[b].centerHz;
      }

      // 声场分析页动态：与主窗 12 通道电平表同口径（30 Hz tick：attack 0.55 / release 0.16 /
      // peak hold 每 tick 衰减 0.35 dB）。按实际经过时间折算 tick，掉帧时保持相同时间响应。
      float alphaUp = 0.55f, alphaDn = 0.16f, holdDecay = 0.35f;
      auto stepMeter = [&](float& cur, float& hold, float targetDb, float peakDb) {
        targetDb = juce::jlimit(-60.0f, 0.0f, targetDb);
        cur += (targetDb - cur) * (targetDb > cur ? alphaUp : alphaDn);
        peakDb = juce::jlimit(-60.0f, 0.0f, peakDb);
        hold = std::max({hold - holdDecay, cur, peakDb});
        hold = juce::jlimit(-60.0f, 0.0f, hold);
      };
      if (!am.valid) {
        analysisDyn_ = AnalysisDynamicsState{};
      } else {
        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        float ticks = 1.0f;
        if (analysisDyn_.primed && analysisDyn_.lastMs > 0.0) {
          ticks = juce::jlimit(0.25f, 4.0f,
                               static_cast<float>((nowMs - analysisDyn_.lastMs) / (1000.0 / 30.0)));
        }
        analysisDyn_.lastMs = nowMs;
        if (!analysisDyn_.primed) {
          analysisDyn_.primed = true;
          analysisDyn_.slotDb.fill(-60.0f);
          analysisDyn_.slotHoldDb.fill(-60.0f);
          analysisDyn_.subDb.fill(-60.0f);
          analysisDyn_.subHoldDb.fill(-60.0f);
        }
        alphaUp = 1.0f - std::pow(1.0f - 0.55f, ticks);
        alphaDn = 1.0f - std::pow(1.0f - 0.16f, ticks);
        holdDecay = 0.35f * ticks;
        for (int s = 0; s < 12; ++s) {
          const float target = am.slotEnergy[static_cast<std::size_t>(s)] * 60.0f - 60.0f;
          stepMeter(analysisDyn_.slotDb[static_cast<std::size_t>(s)],
                    analysisDyn_.slotHoldDb[static_cast<std::size_t>(s)], target, target);
          am.slotEnergy[static_cast<std::size_t>(s)] =
              juce::jlimit(0.0f, 1.0f, (analysisDyn_.slotDb[static_cast<std::size_t>(s)] + 60.0f) / 60.0f);
          am.slotHoldEnergy[static_cast<std::size_t>(s)] =
              juce::jlimit(0.0f, 1.0f, (analysisDyn_.slotHoldDb[static_cast<std::size_t>(s)] + 60.0f) / 60.0f);
        }
        for (int b = 0; b < am.subBandCount; ++b) {
          const float target = am.subBandEnergy[static_cast<std::size_t>(b)] * 60.0f - 60.0f;
          stepMeter(analysisDyn_.subDb[static_cast<std::size_t>(b)],
                    analysisDyn_.subHoldDb[static_cast<std::size_t>(b)], target, target);
          am.subBandEnergy[static_cast<std::size_t>(b)] =
              juce::jlimit(0.0f, 1.0f, (analysisDyn_.subDb[static_cast<std::size_t>(b)] + 60.0f) / 60.0f);
          am.subBandHoldEnergy[static_cast<std::size_t>(b)] =
              juce::jlimit(0.0f, 1.0f, (analysisDyn_.subHoldDb[static_cast<std::size_t>(b)] + 60.0f) / 60.0f);
        }
      }
      // 整体能量按「全声道合成 RMS」：由各声道同口径 dBFS 功率求和，
      // 单声道测试时与那一路电平一致（AudioAnalyzer 的 fullBand.energy 是
      // 所有方向声道的平均功率，单声道测试会天然低 ~10 dB，不适合这里展示）。
      double mixPower = 0.0;
      int liveSlots = 0;
      for (int s = 0; s < 12; ++s) {
        if (!am.slotPresent[static_cast<std::size_t>(s)]) continue;
        const float e = am.slotEnergy[static_cast<std::size_t>(s)];
        if (e > 0.0008f) {
          const double db = static_cast<double>(e) * 60.0 - 60.0;
          mixPower += std::pow(10.0, db / 10.0);
          ++liveSlots;
        }
      }
      if (liveSlots > 0 && mixPower > 1e-12)
        am.fullEnergy = juce::jlimit(0.0f, 1.0f,
                                     static_cast<float>((10.0 * std::log10(mixPower) + 60.0) / 60.0));
      else
        am.fullEnergy = juce::jlimit(0.0f, 1.0f, frame.fullBand.energy);
      am.diffusion = juce::jlimit(0.0f, 1.0f, frame.fullBand.diffusion);
      am.correlation = juce::jlimit(-1.0f, 1.0f, frame.fullBand.correlation);
      am.freq = juce::jlimit(0.0f, 1.0f, frame.fullBand.centroid);
      // 核心坐标：X 右 / Y 前 / Z 上（米）
      am.posX = static_cast<float>(frame.fullBand.position.x);
      am.posY = static_cast<float>(frame.fullBand.position.y);
      am.posZ = static_cast<float>(frame.fullBand.position.z);
      am.vecX = static_cast<float>(frame.fullBand.energyVector.x);
      am.vecY = static_cast<float>(frame.fullBand.energyVector.y);
      am.vecZ = static_cast<float>(frame.fullBand.energyVector.z);
      am.vecMag = juce::jlimit(0.0f, 1.0f, frame.fullBand.energyVectorMagnitude);
      const lp::JocSourceMeterFrame src = engine_.jocSourceMeters();
      am.jocLpJoc = engine_.snapshot().jocMode == "lpjoc";
      am.jocSourceValid = src.valid && !src.rows.empty();
      am.jocRows = src.rows;
      am.jocHoldDb.assign(am.jocRows.size(), -60.0f);
      if (am.valid && !am.jocRows.empty()) {
        std::vector<unsigned long long> keys;
        keys.reserve(am.jocRows.size());
        for (const auto& r : am.jocRows) {
          const unsigned long long kind = static_cast<unsigned long long>(r.kind);
          const unsigned long long label = static_cast<unsigned long long>(r.speakerLabel + 2);
          const unsigned long long obj = static_cast<unsigned long long>(r.objectIndex + 2);
          keys.push_back((kind << 40) | ((label & 0xFFFFFULL) << 20) | (obj & 0xFFFFFULL));
        }
        if (keys != analysisDyn_.jocKeys || analysisDyn_.jocDb.size() != am.jocRows.size()) {
          analysisDyn_.jocKeys = keys;
          analysisDyn_.jocDb.assign(am.jocRows.size(), -60.0f);
          analysisDyn_.jocHoldDb.assign(am.jocRows.size(), -60.0f);
        }
        for (std::size_t i = 0; i < am.jocRows.size(); ++i) {
          auto& r = am.jocRows[i];
          const float gain = (r.hasGain && std::isfinite(r.gainDb)) ? r.gainDb : 0.0f;
          const float rawRms = std::isfinite(r.rmsDb) ? r.rmsDb : -60.0f;
          const float rawPeak = std::isfinite(r.peakDb) ? r.peakDb : rawRms;
          stepMeter(analysisDyn_.jocDb[i], analysisDyn_.jocHoldDb[i], rawRms + gain, rawPeak + gain);
          r.rmsDb = analysisDyn_.jocDb[i];
          r.hasGain = false;
          r.gainDb = 0.0f;
          am.jocHoldDb[i] = analysisDyn_.jocHoldDb[i];
        }
      }
      analysisModel_ = std::move(am);
    }
}

void LuminousVizView::saveSnapshot(int width, int height) {
  if (width <= 0 || height <= 0) return;

  std::vector<juce::uint8> rgba(static_cast<std::size_t>(width) * height * 4, 0);
  using namespace juce::gl;
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

  // GL 原点在左下，Image 在左上；顺带 RGBA → ARGB
  juce::Image image(juce::Image::ARGB, width, height, false, juce::SoftwareImageType());
  juce::Image::BitmapData data(image, juce::Image::BitmapData::writeOnly);
  for (int y = 0; y < height; ++y) {
    const auto* src = rgba.data() + static_cast<std::size_t>(height - 1 - y) * width * 4;
    auto* dst = data.getLinePointer(y);
    for (int x = 0; x < width; ++x) {
      dst[x * 4 + 0] = src[x * 4 + 2];
      dst[x * 4 + 1] = src[x * 4 + 1];
      dst[x * 4 + 2] = src[x * 4 + 0];
      dst[x * 4 + 3] = 255;
    }
  }

  const juce::File file(juce::String::fromUTF8(snapshotPath_.toRawUTF8()));
  file.getParentDirectory().createDirectory();
  file.deleteFile();
  if (auto stream = file.createOutputStream()) {
    juce::PNGImageFormat png;
    if (png.writeImageToStream(image, *stream))
      juce::Logger::writeToLog("LuminousViz: GL snapshot -> " + file.getFullPathName());
    else
      juce::Logger::writeToLog("LuminousViz: GL snapshot FAILED (encode) " + file.getFullPathName());
  } else {
    juce::Logger::writeToLog("LuminousViz: GL snapshot cannot write " + file.getFullPathName());
  }
}

void LuminousVizView::openGLContextClosing() {
  juce::Logger::writeToLog("VizDiag openGLContextClosing");
  releaseOverlayGl();
  releaseVideoGl();
  renderer_.release();
  ready_.store(false);
  frameRendered_.store(false);
}