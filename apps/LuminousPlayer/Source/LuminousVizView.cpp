#include "LuminousVizView.h"
#include "VideoPreview.h"

#include "GlBackend.h"
#include "RenderCoreGl.h"
#include "VizIsaMapper.h"

#include <luminous/Geometry.h>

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

// ---- M21：声波池用的 12 Hz 逐扬声器电平历史（GL 线程，保留约 4.5 s 原始样本）----
using SpeakerLevels = std::array<float, luminous::render::kMaxSpeakers>;
using SpeakerHistoryEntry = VizSpeakerHistoryEntry;

void appendSpeakerHistory(std::vector<SpeakerHistoryEntry>& entries, double t,
                          const SpeakerLevels& levels) {
  SpeakerLevels clean{};
  for (int i = 0; i < luminous::render::kMaxSpeakers; ++i) {
    clean[static_cast<std::size_t>(i)] =
        juce::jlimit(0.0f, 1.0f, levels[static_cast<std::size_t>(i)]);
  }
  if (!entries.empty() && t - entries.back().t < 0.004) {
    entries.back().level = clean;
    entries.back().t = t;
  } else {
    entries.push_back({t, clean});
  }
  while (entries.size() > 2 && entries.front().t < t - 4.5) entries.erase(entries.begin());
}

void fillSpeakerHistory(const std::vector<SpeakerHistoryEntry>& entries, double t,
                        luminous::render::VolumeParams& params) {
  constexpr double kRateHz = 12.0;
  constexpr int kN = luminous::render::kSpeakerHistorySamples;
  const double window = static_cast<double>(kN - 1) / kRateHz;
  params.historyWindowSec = static_cast<float>(window);
  for (int k = 0; k < kN; ++k) {
    const double target = t - static_cast<double>(kN - 1 - k) / kRateHz;
    for (int s = 0; s < luminous::render::kMaxSpeakers; ++s) {
      float value = 0.0f;
      if (!entries.empty() && target >= entries.front().t) {
        if (target >= entries.back().t) {
          value = entries.back().level[static_cast<std::size_t>(s)];
        } else {
          // 采样点很少（<150），线性扫描足够且逻辑简单
          for (std::size_t i = 0; i + 1 < entries.size(); ++i) {
            const auto& a = entries[i];
            const auto& b = entries[i + 1];
            if (target >= a.t && target <= b.t) {
              const double span = std::max(1e-6, b.t - a.t);
              const float f = static_cast<float>((target - a.t) / span);
              value = a.level[static_cast<std::size_t>(s)] * (1.0f - f) +
                      b.level[static_cast<std::size_t>(s)] * f;
              break;
            }
          }
        }
      }
      params.speakerHistory[static_cast<std::size_t>(s)][static_cast<std::size_t>(k)] = value;
    }
  }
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

LuminousVizView::LuminousVizView(PlayerEngine& engine) : engine_(engine) {
  // 不设 opaque：GL 上下文没起来时父组件的主题底色能透出来
  setOpaque(false);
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

  // 体积 shader 用 GLSL 330 core；JUCE 8 只能选 3.2 / 4.1 / 4.3 core，
  // 4.1 core 同时是 macOS 的上限且向下兼容 #version 330 core（Windows 驱动亦然）
  context_.setOpenGLVersionRequired(juce::OpenGLContext::openGL4_1);
  context_.setRenderer(this);
  context_.setComponentPaintingEnabled(false);
  // M19 性能修复：改为定时器驱动的 30 Hz 渲染（见 timerCallback），降低核显与 CPU 负载，
  // 避免体积渲染挤占 OpenJOC 流式实时解码导致欠载和显卡驱动挂起。
  context_.setContinuousRepainting(false);

  applyCameraFromEnvironment();
  applyEnvOverrides();

  snapshotPath_ = juce::SystemStats::getEnvironmentVariable("LP_VIZ_SNAPSHOT", {});
  snapshotDelaySeconds_ =
      juce::jmax(0.0, static_cast<double>(envFloat("LP_VIZ_SNAPSHOT_DELAY", 2.0f)));

  context_.attachTo(*this);
  // 自驱动 30 Hz 触发（主界面 30 Hz repaint 经子窗 WM_PAINT 也会触发）；renderOpenGL 开头有
  // 最小帧间隔闸门，JOC 实时解码期间放宽到 62 ms（约 15 fps）给解码线程让路，其余 31 ms（约 30 fps）。
  startTimerHz(30);
}

LuminousVizView::~LuminousVizView() {
  stopTimer();
  // 先让 GL 线程收尾（openGLContextClosing 里 release），再析构渲染器
  context_.detach();
}

void LuminousVizView::timerCallback() {
  if (isVisible()) context_.triggerRepaint();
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
void LuminousVizView::mouseDown(const juce::MouseEvent& e) {
  if (auto* p = getParentComponent()) p->grabKeyboardFocus();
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
  // 只在 GL 尚未起来（或失败）时可见
  g.fillAll(juce::Colour(0xff05070c));
  const auto err = lastGlError();
  if (!ready_.load() && err.isNotEmpty()) {
    g.setColour(juce::Colour(0xffc0504d));
    g.setFont(juce::FontOptions(13.0f));
    g.drawFittedText("Luminous GL: " + err, getLocalBounds().reduced(24), juce::Justification::centred, 4);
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
  // M19：JUCE 默认 wglSwapInterval(1)。旧 Intel 核显驱动在 SwapBuffers 里忙等垂直同步，
  // 每帧空耗 ~25 ms 单核（与渲染分辨率无关，实测 0.35× 采样仍占 ~77% 单核），
  // 会和 JOC 实时解码抢 CPU 造成欠载。关闭 GL 层 vsync 等待，由帧间隔闸门 + DWM 合成呈现。
  context_.setSwapInterval(0);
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
  {
    const juce::ScopedLock l(errLock_);
    lastError_.clear();
  }
  juce::Logger::writeToLog("LuminousViz: GL ready | " + luminous::render::describeGlContext() +
                           (renderer_.isHdr() ? " | HDR RGBA16F" : " | RGBA8 (no HDR)"));
  startSeconds_ = juce::Time::getMillisecondCounterHiRes() * 0.001;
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
  std::vector<std::uint8_t> rgb;
  if (mailbox->copyIfNew(seen, w, h, rgb)) {
    videoSeenSeq_ = seen;
    if (w > 0 && h > 0 && rgb.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3u) {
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
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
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

  // 文字层以 15 Hz 重建（时间码为秒级），其余帧复用纹理
  const double nowMs = juce::Time::getMillisecondCounterHiRes();
  const bool dirty = overlayDirty_.exchange(false, std::memory_order_relaxed);
  const bool needRebuild = dirty || overlayTexW_ != logicalW || overlayTexH_ != logicalH || overlayFrameStampMs_ < 0.0 ||
                           nowMs - overlayFrameStampMs_ >= 66.0;
  if (needRebuild) {
    juce::Image img(juce::Image::ARGB, logicalW, logicalH, true);  // 透明底
    {
      juce::Graphics g(img);
      g.addTransform(juce::AffineTransform::scale(static_cast<float>(pixelWidth) / static_cast<float>(logicalW),
                                                  static_cast<float>(pixelHeight) / static_cast<float>(logicalH)));
      painter(g, logicalW, logicalH);
    }
    // JUCE Image 是预乘 ARGB；逐像素取分量重排为 RGBA（保持预乘，配合 GL_ONE / ONE_MINUS_SRC_ALPHA）
    std::vector<juce::uint8> rgba(static_cast<std::size_t>(logicalW) * static_cast<std::size_t>(logicalH) * 4);
    juce::Image::BitmapData data(img, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < logicalH; ++y) {
      const auto* src = reinterpret_cast<const juce::PixelARGB*>(data.getLinePointer(y));
      auto* dst = rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(logicalW) * 4;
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
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, logicalW, logicalH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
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
  // ~20 ms 级 CPU，在 2 核核显机器上与 OpenJOC 实时解码抢核导致偶发欠载。
  // 这里按最小帧间隔真正限帧：JOC 实时流式解码期间 62 ms（约 15 fps），其它 31 ms（约 30 fps）；
  // 被跳过的帧在 callbacks 内直接返回，保留上一帧。全分辨率体积渲染保持不变（15 fps 下核显 3D ~40%）。
  const bool jocRealtime = engine_.isJocRealtime();
  const double minFrameMs = jocRealtime ? 62.0 : 31.0;
  const double renderNowMs = juce::Time::getMillisecondCounterHiRes();
  if (lastRenderStartMs_ > 0.0 && renderNowMs - lastRenderStartMs_ < minFrameMs) return;
  lastRenderStartMs_ = renderNowMs;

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
  if (engine_.isPlaying()) {
    const ic::MeterFrame meter = engine_.latestSlotMeter();
    lp::applyIsaViz(meter, speakerSlots, params);
  }

  params.cameraYaw = cameraYaw_.load(std::memory_order_relaxed);
  params.cameraPitch = cameraPitch_.load(std::memory_order_relaxed);
  params.cameraDistance = cameraDistance_.load(std::memory_order_relaxed);
  params.videoWallEnabled = videoWallEnabled_.load(std::memory_order_relaxed) && videoWallActive_ && videoTexture_ != 0;
  params.videoTexture = videoWallEnabled_.load(std::memory_order_relaxed) ? videoTexture_ : 0;
  params.videoWidth = videoTexW_;
  params.videoHeight = videoTexH_;

  // M21：路由到当前可视化风格，并准备各风格需要的真实音频派生数据
  const auto style = static_cast<luminous::render::VizStyle>(
      vizStyle_.load(std::memory_order_relaxed));
  params.vizStyle = style;
  params.speakerFreq = computeSpeakerFreq(frame, params);
  appendSpeakerHistory(speakerHistoryEntries_, t, params.speakerEnergy);
  if (style == luminous::render::VizStyle::WavePool) {
    fillSpeakerHistory(speakerHistoryEntries_, t, params);
  } else if (style == luminous::render::VizStyle::Strings) {
    buildStringSegments(params, static_cast<float>(pixelWidth) / static_cast<float>(pixelHeight), t);
  }

  renderer_.render(pixelWidth, pixelHeight, t, params);

  // A03 演示模式文字叠加层：合成进 GL 帧（原生 GL 子窗口会盖住普通 JUCE 子组件）
  renderOverlayGl(pixelWidth, pixelHeight);

  // 回归截图：LP_VIZ_SNAPSHOT 指向 png 时，启动后 delay 秒从帧缓冲导出（含叠加层）
  if (!snapshotTaken_ && snapshotPath_.isNotEmpty() && t >= snapshotDelaySeconds_) {
    snapshotTaken_ = true;
    saveSnapshot(pixelWidth, pixelHeight);
  }
}

void LuminousVizView::saveSnapshot(int width, int height) {
  if (width <= 0 || height <= 0) return;

  std::vector<juce::uint8> rgba(static_cast<std::size_t>(width) * height * 4, 0);
  using namespace juce::gl;
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

  // GL 原点在左下，Image 在左上；顺带 RGBA → ARGB
  juce::Image image(juce::Image::ARGB, width, height, false);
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
  releaseOverlayGl();
  releaseVideoGl();
  renderer_.release();
  ready_.store(false);
}