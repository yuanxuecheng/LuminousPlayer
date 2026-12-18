#include "LuminousVizView.h"

#include "GlBackend.h"
#include "RenderCoreGl.h"

#include <luminous/Geometry.h>

#include <cmath>
#include <vector>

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
    layoutName_ = juce::String(initialLayout.name());
  }

  // 体积 shader 用 GLSL 330 core；JUCE 8 只能选 3.2 / 4.1 / 4.3 core，
  // 4.1 core 同时是 macOS 的上限且向下兼容 #version 330 core（Windows 驱动亦然）
  context_.setOpenGLVersionRequired(juce::OpenGLContext::openGL4_1);
  context_.setRenderer(this);
  context_.setComponentPaintingEnabled(false);
  context_.setContinuousRepainting(true);

  applyCameraFromEnvironment();
  applyEnvOverrides();

  snapshotPath_ = juce::SystemStats::getEnvironmentVariable("LP_VIZ_SNAPSHOT", {});
  snapshotDelaySeconds_ =
      juce::jmax(0.0, static_cast<double>(envFloat("LP_VIZ_SNAPSHOT_DELAY", 2.0f)));

  context_.attachTo(*this);
}

LuminousVizView::~LuminousVizView() {
  // 先让 GL 线程收尾（openGLContextClosing 里 release），再析构渲染器
  context_.detach();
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
  layoutName_ = juce::String(layout.name());
}

void LuminousVizView::setJetStyle(luminous::render::JetStyle style) {
  const juce::ScopedLock l(paramsLock_);
  baseParams_.jetStyle = style;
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
  ready_.store(true);
}

void LuminousVizView::renderOpenGL() {
  if (!renderer_.isReady()) {
    luminous::render::clearToTheme();
    return;
  }

  const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
  const double t = now - startSeconds_;

  // GL 视口是物理像素；高 DPI 屏必须乘渲染缩放
  const double scale = context_.getRenderingScale();
  const int pixelWidth = juce::jmax(1, juce::roundToInt(getWidth() * scale));
  const int pixelHeight = juce::jmax(1, juce::roundToInt(getHeight() * scale));

  luminous::render::VolumeParams params;
  {
    const juce::ScopedLock l(paramsLock_);
    params = baseParams_;
  }

  // 每帧取最近一帧分析（无会话时为全零帧 → 房间与扬声器仍在，球簇自然淡出）
  const luminous::AudioVisualData frame = engine_.vizLatest();
  luminous::render::applyAudioFrame(frame, gains_, params, &smoother_, t);

  params.cameraYaw = cameraYaw_.load(std::memory_order_relaxed);
  params.cameraPitch = cameraPitch_.load(std::memory_order_relaxed);
  params.cameraDistance = cameraDistance_.load(std::memory_order_relaxed);

  renderer_.render(pixelWidth, pixelHeight, t, params);

  // 回归截图：LP_VIZ_SNAPSHOT 指向 png 时，启动后 delay 秒从帧缓冲导出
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
  renderer_.release();
  ready_.store(false);
}