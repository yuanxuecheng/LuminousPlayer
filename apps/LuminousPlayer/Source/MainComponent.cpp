#include "MainComponent.h"
#include "LuminousVizView.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>

using namespace lp::theme;

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kTopBarH = 72;
constexpr int kSideW = 272;
constexpr int kTransportH = 92;
constexpr int kStatusH = 30;

juce::String fmtTime(double sec) {
  if (sec < 0.0) sec = 0.0;
  const int s = static_cast<int>(sec + 0.5);
  return juce::String(s / 60).paddedLeft('0', 2) + ":" + juce::String(s % 60).paddedLeft('0', 2);
}

// "ffmpeg:7.1(side)" → "7.1(side)"；"ffmpeg:7.1" → "7.1"；空 → "-"
juce::String viewLayoutName(const std::string& n) {
  std::string s = n;
  const std::string pfx = "ffmpeg:";
  if (s.rfind(pfx, 0) == 0) s = s.substr(pfx.size());
  return s.empty() ? juce::String("-") : juce::String(s);
}

// 7.1.4 通道在球面上的示意角度：azimuth（0=前，正右）、elevation
struct RayDir { float az; float el; };
const RayDir kRay[12] = {
    {-30, 0},   {30, 0},    {0, 0},     {0, -55},    // L R C LFE
    {-110, 0},  {110, 0},   {-150, 0},  {150, 0},    // Ls Rs Lb Rb
    {-45, 45},  {45, 45},   {-135, 45}, {135, 45},   // Ltf Rtf Ltr Rtr
};
const char* kChName[12] = {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"};

void drawDashedRoundRect(juce::Graphics& g, juce::Rectangle<float> r, float radius, juce::Colour c) {
  juce::Path p;
  p.addRoundedRectangle(r, radius);
  const float dashes[] = {6.0f, 5.0f};
  juce::Path dashed;
  juce::PathStrokeType(1.0f).createDashedStroke(dashed, p, dashes, 2);
  g.setColour(c);
  g.fillPath(dashed);
}

} // namespace

MainComponent::PresentationOverlay::PresentationOverlay(MainComponent& owner) : owner_(owner) {
  setInterceptsMouseClicks(false, false);
  setOpaque(false);
}

void MainComponent::PresentationOverlay::paint(juce::Graphics& g) { owner_.paintPresentationOverlay(g); }

MainComponent::MainComponent(juce::String openFilePath, bool demo, bool classicViz, bool presentation) {
  setOpaque(true);
  setWantsKeyboardFocus(true);
  for (int i = 0; i < 12; ++i) { rmsDb_[static_cast<size_t>(i)] = -60.0f; peakHold_[static_cast<size_t>(i)] = -60.0f; }
  volumeViz_ = !classicViz;
  // 原有 Luminous 体积渲染视图（OpenGL 子组件，覆盖中区；欢迎页隐藏）
  viz_ = std::make_unique<LuminousVizView>(engine_);
  addChildComponent(*viz_);
  viz_->setVisible(false);
  // A03 覆盖层（经典视图路径）：透明子组件浮在自绘球体之上
  overlay_ = std::make_unique<PresentationOverlay>(*this);
  addChildComponent(*overlay_);
  overlay_->setVisible(false);
  // A03 覆盖层（体积渲染路径）：GL 上下文在 Windows 上是独立原生子窗口，会盖住 JUCE 兄弟组件，
  // 所以文字必须由 GL 线程在每帧末尾合成（见 LuminousVizView::renderOverlayGl）。
  viz_->setOverlayPainter([this](juce::Graphics& g, int w, int h) {
    if (glOverlayActive_.load(std::memory_order_relaxed)) paintPresentationOverlayTo(g, static_cast<float>(w), static_cast<float>(h));
  });
  startTimerHz(30);
  if (demo) {
    // --demo：直接进入 A02，用 MockSignalDecoder(7.1.4) 经真实 Session/ISA/输出驱动界面
    loadDemo();
  } else if (openFilePath.isNotEmpty() && juce::File(openFilePath).existsAsFile()) {
    loadFile(juce::File(openFilePath));
  }
  if (presentation && view_ == View::Player) {
    // 窗口尚未显示/全屏，等消息循环开始后再进入演示模式
    juce::Component::SafePointer<MainComponent> safe(this);
    juce::MessageManager::callAsync([safe] {
      if (safe) safe->enterPresentation();
    });
  }
}

MainComponent::~MainComponent() {
  stopTimer();
  engine_.close();
}

void MainComponent::timerCallback() {
  phase_ += 0.033 * 2.0;
  const PlayerSnapshot s = engine_.snapshot();
  playing_ = s.playing;
  demo_ = s.demo;
  posSec_ = s.posSec;
  durSec_ = s.durationSec;
  if (s.hasSession) {
    const juce::String name = juce::String::fromUTF8(s.trackName.c_str());
    if (name.isNotEmpty()) trackName_ = name;
    if (s.demo) {
      trackSub_ = U8("Mock 信号 · 7.1.4 · 实时分析");
      containerText_ = "MOCK";
      codecText_ = U8("正弦 12ch · 7.1.4");
      sampleRateText_ = "48 kHz";
    } else {
      containerText_ = juce::String(s.containerText);
      codecText_ = juce::String::fromUTF8(s.codecText.c_str());
      trackSub_ = juce::String::fromUTF8(s.codecText.c_str());
      sampleRateText_ = juce::String(s.deviceSampleRate > 0 ? s.deviceSampleRate : 0) + " Hz · float32";
    }
    layoutText_ = viewLayoutName(s.renderLayout);
    engineLabel_ = (s.engine == "B") ? U8("系统渲染") : U8("沉浸渲染");
    badgeText_ = U8("空间音频 · ") + viewLayoutName(s.renderLayout);
    statusLeft_ = U8("引擎 ") + juce::String(s.engine) + U8(" · 渲染 ") + viewLayoutName(s.renderLayout) + " (" +
                  juce::String(s.renderChannels) + U8("ch) → 设备 ") + viewLayoutName(s.deviceLayout) + " (" +
                  juce::String(s.deviceChannels) + U8("ch) · ") + juce::String::fromUTF8(s.deviceName.c_str());
    statusRight_ = juce::String(s.stateText) + U8(" · 延迟 ") +
                   juce::String(s.latencyFrames * 1000.0 / (s.deviceSampleRate > 0 ? s.deviceSampleRate : 48000), 1) +
                   U8(" ms · 欠载 ") + juce::String(static_cast<juce::int64>(s.underrunFrames));
    errorText_ = juce::String::fromUTF8(s.error.c_str());
    hintText_ = juce::String::fromUTF8(s.hint.c_str());
    stateText_ = juce::String(s.stateText);
    // 渲染布局变化（打开新文件 / 演示）→ 同步到体积渲染视图的扬声器布局
    const juce::String key = juce::String::fromUTF8(s.renderLayout.c_str());
    if (key != vizLayoutKey_) syncVizLayout();
  }

  // 12 通道电平：真实 MeterFrame（槽位 L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr）；未映射/静音通道落 -60
  for (int i = 0; i < 12; ++i) {
    float base = -60.0f;
    if (playing_) {
      const float raw = s.rmsDb[static_cast<size_t>(i)];
      if (std::isfinite(raw)) base = juce::jlimit(-60.0f, 0.0f, raw);
    }
    auto& cur = rmsDb_[static_cast<size_t>(i)];
    cur += (base - cur) * (base > cur ? 0.55f : 0.16f);
    auto& hold = peakHold_[static_cast<size_t>(i)];
    float pk = -60.0f;
    if (playing_) {
      const float p = s.peakDb[static_cast<size_t>(i)];
      if (std::isfinite(p)) pk = juce::jlimit(-60.0f, 0.0f, p);
    }
    hold = std::max({hold - 0.35f, pk, cur});
    if (hold < -60.0f) hold = -60.0f;
  }
  if (playing_ && std::isfinite(s.lufs) && s.lufs > -100.0f) {
    lufs_ = hasLufs_ ? lufs_ + (s.lufs - lufs_) * 0.25f : s.lufs;
    hasLufs_ = true;
  } else if (!playing_ && !s.hasSession) {
    hasLufs_ = false;
    lufs_ = -60.0f;
  }
  if (playing_) {
    diffusion_ += (juce::jlimit(0.0f, 1.0f, s.diffuseness) - diffusion_) * 0.25f;
  }
  publishPresentationModel();
  updatePresentationCursor();
  if (presentation_ && overlay_) overlay_->repaint();
  repaint();
}

void MainComponent::publishPresentationModel() {
  const juce::ScopedLock l(presentationModelLock_);
  presentationModel_.posSec = posSec_;
  presentationModel_.durSec = durSec_;
  presentationModel_.trackName = trackName_;
  presentationModel_.trackSub = trackSub_;
  presentationModel_.layoutText = layoutText_;
  presentationModel_.engineLabel = engineLabel_;
}

void MainComponent::updatePresentationCursor() {
  if (!presentation_) return;
  const auto p = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();
  const double now = juce::Time::getMillisecondCounterHiRes();
  if (p.getDistanceFrom(lastMouseScreenPos_) > 0.5f) {
    lastMouseScreenPos_ = p;
    lastMouseActivityMs_ = now;
  }
  const bool shouldHide = (now - lastMouseActivityMs_) > 3000.0;
  if (shouldHide != cursorHidden_) {
    cursorHidden_ = shouldHide;
    const juce::MouseCursor c(shouldHide ? juce::MouseCursor::NoCursor : juce::MouseCursor::NormalCursor);
    setMouseCursor(c);
    if (viz_) viz_->setMouseCursor(c);
  }
}

void MainComponent::resized() { layoutFor(getWidth(), getHeight()); }

void MainComponent::layoutFor(int w, int h) {
  // A03 演示全屏：可视化铺满整窗（覆盖层与 viz 均全屏）
  if (presentation_) {
    vizRect_ = {0, 0, w, h};
    if (viz_) viz_->setBounds(vizRect_);
    if (overlay_) overlay_->setBounds(getLocalBounds());
    return;
  }
  topBar_ = {0, 0, w, kTopBarH};
  statusBar_ = {0, h - kStatusH, w, kStatusH};
  transport_ = {0, h - kStatusH - kTransportH, w, kTransportH};
  const int bodyTop = kTopBarH;
  const int bodyH = h - kTopBarH - kTransportH - kStatusH;
  leftBar_ = {0, bodyTop, kSideW, bodyH};
  rightBar_ = {w - kSideW, bodyTop, kSideW, bodyH};
  center_ = {kSideW, bodyTop, w - 2 * kSideW, bodyH};

  logoRect_ = {24, 20, 180, 32};
  // 顶栏右侧「视图」切换开关（体积渲染 ⇄ 经典金球）
  vizToggleRect_ = {topBar_.getRight() - 236, 22, 132, 28};
  // 中区可视化区域：底部留 40px 给提示文字（GL 子组件不盖住它）
  vizRect_ = center_.withTrimmedBottom(40);
  if (viz_) viz_->setBounds(vizRect_);
  // 欢迎页：拖放区 600×190 居中偏下；按钮 140×38
  const int dzW = 600, dzH = 190;
  dropZone_ = {(w - dzW) / 2, static_cast<int>(h * 0.44), dzW, dzH};
  chooseBtn_ = {w / 2 - 70, dropZone_.getBottom() - 56, 140, 38};
  // 控制条：播放键 52 居中偏左；进度条贯穿
  const int ty = transport_.getY() + (kTransportH - 52) / 2;
  playBtn_ = {leftBar_.getRight() + 28, ty, 52, 52};
  progressRect_ = {playBtn_.getRight() + 110, transport_.getY() + kTransportH / 2 - 3, w - playBtn_.getRight() - 110 - 240, 6};
  backRect_ = {0, 0, 220, kTopBarH};
  topFullRect_ = {topBar_.getRight() - 60, 0, 36, kTopBarH};
  ctrlFullRect_ = {progressRect_.getRight() + 136, transport_.getY(), 30, kTransportH};
}

void MainComponent::mouseDown(const juce::MouseEvent& e) {
  if (presentation_) return; // 演示模式无控件（ESC / F 退出，Space 播放暂停）
  const auto p = e.getPosition();
  if (view_ == View::Welcome) {
    if (chooseBtn_.contains(p) || dropZone_.contains(p)) openChooser();
    return;
  }
  if (playBtn_.expanded(8).contains(p)) {
    engine_.togglePlay();
  } else if (progressRect_.expanded(0, 12).contains(p)) {
    const float f = static_cast<float>(p.x - progressRect_.getX()) / static_cast<float>(juce::jmax(1, progressRect_.getWidth()));
    engine_.seekFraction(f);
  } else if (logoRect_.expanded(8).contains(p)) {
    goWelcome();
  } else if (vizToggleRect_.expanded(4).contains(p)) {
    toggleVizMode();
  } else if (topFullRect_.expanded(4).contains(p) || ctrlFullRect_.expanded(4).contains(p)) {
    enterPresentation();
  }
}

void MainComponent::seekBy(double deltaSec) {
  if (durSec_ <= 0.0) return;
  const double target = juce::jlimit(0.0, durSec_, posSec_ + deltaSec);
  posSec_ = target;
  engine_.seekFraction(static_cast<float>(target / durSec_));
  repaint();
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
  if (presentation_) {
    // A03：ESC / F 退出，Space 播放暂停，←/→ ±5 s，V 切换视图（不出现控件）
    if (key == juce::KeyPress::escapeKey || key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') {
      exitPresentation();
      return true;
    }
    if (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey) {
      engine_.togglePlay();
      return true;
    }
    if (key.getKeyCode() == juce::KeyPress::leftKey) { seekBy(-5.0); return true; }
    if (key.getKeyCode() == juce::KeyPress::rightKey) { seekBy(5.0); return true; }
    if (key.getTextCharacter() == 'v' || key.getTextCharacter() == 'V') { toggleVizMode(); return true; }
    return false;
  }
  if (key == juce::KeyPress::returnKey) {
    if (view_ == View::Welcome) {
      // 无文件时回车进入 Mock 演示（真实 Session/ISA 指标驱动）
      loadDemo();
    } else {
      engine_.togglePlay();
    }
    return true;
  }
  if (key == juce::KeyPress::spaceKey && view_ == View::Player) {
    engine_.togglePlay();
    return true;
  }
  if (key == juce::KeyPress::escapeKey && view_ == View::Player) {
    goWelcome();
    return true;
  }
  if (view_ == View::Player) {
    if (key.getKeyCode() == juce::KeyPress::leftKey) { seekBy(-5.0); return true; }
    if (key.getKeyCode() == juce::KeyPress::rightKey) { seekBy(5.0); return true; }
    if (key.getTextCharacter() == 'v' || key.getTextCharacter() == 'V') { toggleVizMode(); return true; }
    if (key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') { enterPresentation(); return true; }
  }
  return false;
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray& files) {
  for (const auto& f : files) {
    const auto ext = juce::File(f).getFileExtension().toLowerCase();
    if (ext == ".mp4" || ext == ".mov" || ext == ".mkv" || ext == ".wav" || ext == ".m4a" || ext == ".mka") return true;
  }
  return false;
}
void MainComponent::filesDropped(const juce::StringArray& files, int, int) {
  dragOver_ = false;
  if (!files.isEmpty()) loadFile(juce::File(files[0]));
}
void MainComponent::fileDragEnter(const juce::StringArray&, int, int) { dragOver_ = true; repaint(); }
void MainComponent::fileDragExit(const juce::StringArray&) { dragOver_ = false; repaint(); }

void MainComponent::goWelcome() {
  if (presentation_) exitPresentation();
  engine_.close();
  view_ = View::Welcome;
  if (viz_) viz_->setVisible(false);
  vizLayoutKey_.clear();
  playing_ = false;
  hasLufs_ = false;
  posSec_ = 0.0;
  durSec_ = 0.0;
  hintText_ = {};
  errorText_ = {};
  stateText_ = "IDLE";
  repaint();
}

void MainComponent::loadFile(const juce::File& f) {
  errorText_ = {};
  std::string err;
  if (!engine_.openFile(f.getFullPathName().toStdString(), &err)) {
    errorText_ = U8("无法打开：") + juce::String::fromUTF8(err.c_str());
    view_ = View::Welcome;
    repaint();
    return;
  }
  view_ = View::Player;
  posSec_ = 0.0;
  hasLufs_ = false;
  syncVizLayout();
  if (viz_) viz_->setVisible(volumeViz_);
  engine_.play();
  repaint();
}

void MainComponent::loadDemo() {
  errorText_ = {};
  std::string err;
  if (!engine_.openDemo(&err)) {
    errorText_ = U8("演示启动失败：") + juce::String::fromUTF8(err.c_str());
    repaint();
    return;
  }
  view_ = View::Player;
  posSec_ = 0.0;
  hasLufs_ = false;
  syncVizLayout();
  if (viz_) viz_->setVisible(volumeViz_);
  engine_.play();
  repaint();
}

void MainComponent::syncVizLayout() {
  if (!viz_) return;
  const auto layout = engine_.vizLayout();
  if (!layout.empty()) {
    viz_->setLayout(layout);
    vizLayoutKey_ = juce::String(layout.name());
  }
}

void MainComponent::toggleVizMode() {
  volumeViz_ = !volumeViz_;
  if (viz_) {
    if (volumeViz_) syncVizLayout();
    viz_->setVisible(volumeViz_ && view_ == View::Player);
  }
  updatePresentationOverlayMode();
  repaint();
}

// 根据当前（演示模式 × 可视化类型）选择覆盖层承载方式：
//   体积渲染 → 纹理合成进 GL 帧（原生 GL 子窗口会遮挡普通组件）
//   经典金球 → PresentationOverlay 透明子组件（由 JUCE 窗口统一绘制）
void MainComponent::updatePresentationOverlayMode() {
  const bool glOverlay = presentation_ && volumeViz_;
  glOverlayActive_.store(glOverlay, std::memory_order_relaxed);
  if (overlay_) {
    overlay_->setVisible(presentation_ && !volumeViz_);
    if (presentation_ && !volumeViz_) overlay_->toFront(false);
  }
  if (viz_) viz_->invalidateOverlay();
}

// ---------------- A03 演示全屏（PRD §6.9 大屏模式 + §7.5/§7.8） ----------------
// 画板 A03_Presentation（2560×1440）：仅可视化 + 左上巨型时间码 / 标题 + 右上布局标识，
// 无任何控件；3 s 无鼠标移动隐藏光标；ESC / F 退出；Space 播放暂停；←/→ ±5 s。
void MainComponent::enterPresentation() {
  if (view_ != View::Player || presentation_) return;
  presentation_ = true;
  publishPresentationModel();
  lastMouseActivityMs_ = juce::Time::getMillisecondCounterHiRes();
  lastMouseScreenPos_ = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();
  cursorHidden_ = false;
  if (viz_) viz_->setVisible(volumeViz_);
  updatePresentationOverlayMode();
  layoutFor(getWidth(), getHeight());
  if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>()) dw->setFullScreen(true);
  grabKeyboardFocus();
  repaint();
}

void MainComponent::exitPresentation() {
  if (!presentation_) return;
  presentation_ = false;
  if (cursorHidden_) {
    cursorHidden_ = false;
    setMouseCursor(juce::MouseCursor::NormalCursor);
    if (viz_) viz_->setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  updatePresentationOverlayMode();
  if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>()) dw->setFullScreen(false);
  layoutFor(getWidth(), getHeight());
  if (viz_) viz_->setVisible(volumeViz_ && view_ == View::Player);
  grabKeyboardFocus();
  repaint();
}

void MainComponent::togglePresentation() {
  if (presentation_) exitPresentation();
  else enterPresentation();
}

void MainComponent::paintPresentationBackground(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  g.fillAll(hex(0x050403));
  juce::ColourGradient grad(hex(0xB4703C, 0.10f), w * 0.5f, h * 0.50f, hex(0x050403, 1.0f), w * 0.5f,
                            h * 0.50f + juce::jmax(w, h) * 0.62f, true);
  grad.addColour(0.55, hex(0x1A130D, 0.5f));
  g.setGradientFill(grad);
  g.fillRect(getLocalBounds());
}

void MainComponent::paintPresentationOverlay(juce::Graphics& g) {
  paintPresentationOverlayTo(g, static_cast<float>(getWidth()), static_cast<float>(getHeight()));
}

void MainComponent::paintPresentationOverlayTo(juce::Graphics& g, float w, float h) {
  PresentationModel m;
  {
    const juce::ScopedLock l(presentationModelLock_);
    m = presentationModel_;
  }
  const float s = h / 1440.0f; // 以 A03 画板 2560×1440 为基准等比缩放
  const float padX = 96.0f * s;

  auto textAtBaseline = [&g, w](const juce::String& text, float x, float baselineY, const juce::Font& font,
                                juce::Colour colour, bool rightAlign) {
    g.setFont(font);
    g.setColour(colour);
    const float asc = font.getAscent();
    const float hh = asc + font.getDescent() + 8.0f;
    if (rightAlign)
      g.drawText(text, juce::Rectangle<float>(0.0f, baselineY - asc, x, hh), juce::Justification::centredRight, false);
    else
      g.drawText(text, juce::Rectangle<float>(x, baselineY - asc, w - x, hh), juce::Justification::centredLeft, false);
  };

  // 左上：巨型时间码 / 总时长 / 标题 / 副题（A03：76 / 18 / 26 / 12 @2560×1440）
  textAtBaseline(fmtTime(m.posSec), padX, 150.0f * s, serif(76.0f * s, 0.03f), textPrimary, false);
  textAtBaseline(U8("／ ") + fmtTime(m.durSec), padX, 196.0f * s, mono(18.0f * s, 0.02f), textMuted, false);
  textAtBaseline(m.trackName, padX, 268.0f * s, serif(26.0f * s, 0.12f), textPrimary, false);
  {
    const juce::String sub = m.trackSub.isNotEmpty() ? m.trackSub : m.layoutText;
    textAtBaseline(sub, padX, 300.0f * s, sans(12.0f * s, 0.18f), textMuted, false);
  }

  // 右上：布局标识 + 渲染方式
  textAtBaseline(m.layoutText, w - padX, 150.0f * s, mono(20.0f * s, 0.10f), gold2, true);
  textAtBaseline(m.engineLabel + U8(" · 已校准"), w - padX, 180.0f * s, sans(11.0f * s, 0.14f), textMuted, true);

  // 装饰细金线：左下长线 + 两角极细线
  g.setColour(gold3.withAlpha(0.35f));
  g.drawLine(padX, 1240.0f * s, 560.0f * s, 1240.0f * s, 1.0f);
  g.setColour(gold3.withAlpha(0.25f));
  g.drawLine(0.0f, 60.0f * s, 120.0f * s, 60.0f * s, 1.0f);
  g.drawLine(w, h - 60.0f * s, w - 120.0f * s, h - 60.0f * s, 1.0f);
}

void MainComponent::openChooser() {
  chooser_ = std::make_unique<juce::FileChooser>(U8("选择音频文件"), juce::File{}, "*.mp4;*.mov;*.mkv;*.wav;*.m4a;*.mka");
  chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                        [this](const juce::FileChooser& fc) {
                          const auto f = fc.getResult();
                          if (f.existsAsFile()) loadFile(f);
                        });
}

void MainComponent::paint(juce::Graphics& g) {
  if (presentation_) {
    paintPresentationBackground(g);
    if (!volumeViz_) paintSphere(g, getLocalBounds().toFloat());
    return;
  }
  layoutFor(getWidth(), getHeight());
  juce::ColourGradient bg(bgBase, 0.0f, 0.0f, bgDeep, 0.0f, static_cast<float>(getHeight()), false);
  g.setGradientFill(bg);
  g.fillRect(getLocalBounds());
  if (view_ == View::Welcome) paintWelcome(g);
  else paintPlayer(g);
}

// ---------------- A01 欢迎 / 空状态 ----------------
void MainComponent::paintWelcome(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());

  // 巨型暗球背景（径向渐变叠层，无模糊滤镜）
  {
    const float cx = w * 0.60f, cy = h * 0.44f, rr = h * 0.62f;
    juce::ColourGradient glow(gold3.withAlpha(0.20f), cx, cy, gold3.withAlpha(0.0f), cx, cy + rr, true);
    glow.addColour(0.55, gold4.withAlpha(0.08f));
    g.setColour(hex(0x050403));
    g.setGradientFill(glow);
    g.fillEllipse(cx - rr, cy - rr, rr * 2, rr * 2);
    juce::ColourGradient rim(gold2.withAlpha(0.28f), cx - rr * 0.96f, cy - rr * 0.96f, hex(0x050403, 0.0f), cx, cy, true);
    g.setGradientFill(rim);
    g.fillEllipse(cx - rr, cy - rr, rr * 2, rr * 2);
    g.setColour(gold3.withAlpha(0.22f));
    g.drawEllipse(cx - rr, cy - rr, rr * 2, rr * 2, 1.0f);
    g.setColour(gold4.withAlpha(0.18f));
    g.drawEllipse(cx - rr * 0.72f, cy - rr * 0.72f, rr * 1.44f, rr * 1.44f, 1.0f);
  }

  // 顶部品牌
  g.setColour(gold1);
  g.setFont(mono(13.0f, 0.18f));
  g.drawText(U8("◉ LUMINOUS"), juce::Rectangle<int>(24, 20, 220, 32), juce::Justification::centredLeft, false);

  // 主标题（宋体 42，字距 0.08）
  g.setColour(textPrimary);
  g.setFont(serif(42.0f, 0.08f));
  g.drawText(U8("把声音放进房间"), juce::Rectangle<float>(0, h * 0.24f, w, 64.0f), juce::Justification::centred, false);
  g.setColour(textSecondary);
  g.setFont(sans(15.0f, 0.04f));
  g.drawText(U8("LUMINOUS PLAYER · 为空间音频而生的聆听室"), juce::Rectangle<float>(0, h * 0.24f + 72.0f, w, 26.0f),
             juce::Justification::centred, false);

  // 金框拖放区 600×190
  const auto dz = dropZone_.toFloat();
  {
    juce::ColourGradient panel(hex(0x1A1512, 0.92f), dz.getX(), dz.getY(), hex(0x100D0B, 0.92f), dz.getX(), dz.getBottom(), false);
    g.setGradientFill(panel);
    g.fillRoundedRectangle(dz, 14.0f);
    drawDashedRoundRect(g, dz.reduced(0.5f), 14.0f, (dragOver_ ? gold1 : gold2).withAlpha(dragOver_ ? 0.95f : 0.75f));
    if (dragOver_) {
      g.setColour(gold2.withAlpha(0.10f));
      g.fillRoundedRectangle(dz.reduced(2.0f), 13.0f);
    }
    g.setColour(gold1);
    g.setFont(serif(20.0f, 0.06f));
    g.drawText(U8("拖放音频文件到此处"), dz.withTrimmedTop(22.0f).withHeight(34.0f), juce::Justification::centred, false);
    g.setColour(textMuted);
    g.setFont(sans(11.0f, 0.02f));
    g.drawText(U8("支持 MP4 · MOV · MKV · WAV　EAC3-JOC / TrueHD / AC3 / PCM"),
               dz.withTrimmedTop(58.0f).withHeight(22.0f), juce::Justification::centred, false);

    // 主按钮：金色渐变 + 顶部高光
    const auto b = chooseBtn_.toFloat();
    juce::ColourGradient gold(gold1, b.getX(), b.getY(), gold3, b.getX(), b.getBottom(), false);
    gold.addColour(0.55, gold2);
    g.setGradientFill(gold);
    g.fillRoundedRectangle(b, 8.0f);
    g.setColour(juce::Colours::white.withAlpha(0.28f));
    g.drawLine(b.getX() + 8.0f, b.getY() + 1.0f, b.getRight() - 8.0f, b.getY() + 1.0f, 1.0f);
    g.setColour(hex(0x1A1208));
    g.setFont(sans(15.0f, 0.06f));
    g.drawText(U8("选择文件"), b, juce::Justification::centred, false);
  }

  // 底部提示
  if (errorText_.isNotEmpty()) {
    g.setColour(danger);
    g.setFont(sans(12.0f, 0.02f));
    g.drawText(errorText_, juce::Rectangle<float>(0, dropZone_.getBottom() + 18.0f, w, 22.0f),
               juce::Justification::centred, true);
  }
  g.setColour(textMuted);
  g.setFont(sans(11.0f, 0.04f));
  g.drawText(U8("按回车进入 Mock 7.1.4 演示 · 设计规范 v1.2 黑金 · 1440×900"), juce::Rectangle<float>(0, h - 46.0f, w, 22.0f),
             juce::Justification::centred, false);
}

// ---------------- A02 播放中主界面 ----------------
void MainComponent::paintPlayer(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());

  // ---- 顶栏 72 ----
  {
    const auto r = topBar_.toFloat();
    g.setColour(bgDeep.withAlpha(0.85f));
    g.fillRect(r);
    g.setColour(hairline);
    g.drawLine(0.0f, r.getBottom() - 0.5f, w, r.getBottom() - 0.5f, 1.0f);
    g.setColour(gold1);
    g.setFont(mono(13.0f, 0.18f));
    g.drawText(U8("◉ LUMINOUS"), logoRect_, juce::Justification::centredLeft, false);
    // 文件名（等宽 11，两侧细金线）
    const auto nameFont = mono(11.0f, 0.06f);
    g.setFont(nameFont);
    const float tw = juce::GlyphArrangement::getStringWidth(nameFont, trackName_) + 16.0f;
    const float cx = w * 0.5f, cy = r.getCentreY();
    g.setColour(textSecondary);
    g.drawText(trackName_, juce::Rectangle<float>(cx - w * 0.3f, r.getY(), w * 0.6f, r.getHeight()), juce::Justification::centred, false);
    g.setColour(gold3.withAlpha(0.7f));
    g.drawLine(cx - w * 0.3f, cy, cx - tw * 0.5f - w * 0.15f, cy, 1.0f);
    g.drawLine(cx + tw * 0.5f + w * 0.15f, cy, cx + w * 0.3f, cy, 1.0f);
    // 视图切换开关：体积渲染（原 Luminous 成型渲染器）⇄ 经典金球（M2 2D 射线）
    {
      const auto vr = vizToggleRect_.toFloat();
      g.setColour(volumeViz_ ? gold3.withAlpha(0.22f) : hairline2);
      g.fillRoundedRectangle(vr, 14.0f);
      g.setColour(volumeViz_ ? gold3.withAlpha(0.8f) : hairline);
      g.drawRoundedRectangle(vr.reduced(0.5f), 14.0f, 1.0f);
      g.setColour(volumeViz_ ? textGold : textSecondary);
      g.setFont(sans(11.0f, 0.04f));
      g.drawText(volumeViz_ ? U8("视图 · 体积渲染") : U8("视图 · 经典金球"), vr,
                 juce::Justification::centred, false);
    }
    // 右侧图标
    g.setColour(textMuted);
    g.setFont(sans(17.0f));
    g.drawText(U8("⚙"), juce::Rectangle<int>(topBar_.getRight() - 104, 0, 36, kTopBarH), juce::Justification::centred, false);
    g.drawText(U8("⛶"), juce::Rectangle<int>(topBar_.getRight() - 60, 0, 36, kTopBarH), juce::Justification::centred, false);
  }

  // ---- 左栏 272：封面 232 + 标题 + 4 行元数据 + 徽章 ----
  {
    const auto lr = leftBar_.toFloat();
    g.setColour(bgBase.withAlpha(0.55f));
    g.fillRect(lr);
    g.setColour(hairline2);
    g.drawLine(lr.getRight() - 0.5f, lr.getY() + 16.0f, lr.getRight() - 0.5f, lr.getBottom() - 16.0f, 1.0f);
    const float pad = 20.0f;
    juce::Rectangle<float> cover(lr.getX() + pad, lr.getY() + 20.0f, 232.0f, 232.0f);
    {
      juce::ColourGradient cg(bgElevated, cover.getX(), cover.getY(), bgInset, cover.getRight(), cover.getBottom(), false);
      g.setGradientFill(cg);
      g.fillRoundedRectangle(cover, 14.0f);
      g.setColour(gold3.withAlpha(0.55f));
      g.drawRoundedRectangle(cover.reduced(0.5f), 14.0f, 1.0f);
      // 封面装饰：同心圆 + 光点
      const auto cc = cover.getCentre();
      for (int i = 0; i < 4; ++i) {
        const float rr = 24.0f + static_cast<float>(i) * 22.0f;
        g.setColour((i % 2 == 0 ? gold3 : gold4).withAlpha(0.55f - 0.1f * static_cast<float>(i)));
        g.drawEllipse(cc.x - rr, cc.y - rr, rr * 2, rr * 2, 1.0f);
      }
      juce::ColourGradient dot(gold1, cc.x, cc.y, gold2.withAlpha(0.0f), cc.x + 18.0f, cc.y, true);
      g.setGradientFill(dot);
      g.fillEllipse(cc.x - 18.0f, cc.y - 18.0f, 36.0f, 36.0f);
    }
    float y = cover.getBottom() + 20.0f;
    g.setColour(textPrimary);
    g.setFont(serif(20.0f, 0.03f));
    g.drawText(trackName_, juce::Rectangle<float>(lr.getX() + pad, y, 232.0f, 28.0f), juce::Justification::centredLeft, true);
    y += 32.0f;
    g.setColour(textSecondary);
    g.setFont(sans(13.0f));
    g.drawText(trackSub_, juce::Rectangle<float>(lr.getX() + pad, y, 232.0f, 20.0f), juce::Justification::centredLeft, true);
    y += 34.0f;
    const juce::String keys[4] = {U8("容器"), U8("音频"), U8("时长"), U8("采样率")};
    const juce::String vals[4] = {containerText_, codecText_, fmtTime(durSec_), sampleRateText_};
    for (int i = 0; i < 4; ++i) {
      g.setColour(textMuted);
      g.setFont(sans(11.0f));
      g.drawText(keys[i], juce::Rectangle<float>(lr.getX() + pad, y, 60.0f, 18.0f), juce::Justification::centredLeft, false);
      g.setColour(textPrimary);
      g.setFont(mono(11.0f));
      g.drawText(vals[i], juce::Rectangle<float>(lr.getX() + pad + 64.0f, y, 168.0f, 18.0f), juce::Justification::centredLeft, true);
      y += 24.0f;
    }
    y += 10.0f;
    // 空间音频徽章（描边胶囊）
    const juce::String badge = badgeText_;
    const auto bf = sans(11.0f, 0.04f);
    g.setFont(bf);
    const float bw = juce::GlyphArrangement::getStringWidth(bf, badge) + 26.0f;
    juce::Rectangle<float> pill(lr.getX() + pad, y, bw, 22.0f);
    g.setColour(gold2.withAlpha(0.9f));
    g.drawRoundedRectangle(pill.reduced(0.5f), 11.0f, 1.0f);
    g.setColour(textGold);
    g.drawText(badge, pill, juce::Justification::centred, false);
  }

  // ---- 中区：可视化 ----
  // 默认：原有 Luminous 体积渲染（OpenGL 子组件覆盖 vizRect_，由独立 GL 线程绘制）；
  // 切到经典金球时回到 2D 射线视图。
  if (!volumeViz_) {
    paintSphere(g, center_.toFloat());
  } else {
    const juce::String hint = playing_ ? (demo_ ? U8("Mock 7.1.4 · 实时分析 · 拖动环绕 / 滚轮缩放 / 双击复位")
                                                : U8("播放中 · 拖动环绕 / 滚轮缩放 / 双击复位"))
                                       : (stateText_ == "ENDED" ? U8("播放完毕 · 按 ▶ 重播")
                                                                : (durSec_ > 0.0 ? U8("已暂停 · 按 ▶ 继续") : U8("已停止")));
    g.setColour(textMuted);
    g.setFont(sans(11.0f, 0.06f));
    g.drawText(hint, juce::Rectangle<float>(static_cast<float>(center_.getX()),
                                            static_cast<float>(center_.getBottom() - 36),
                                            static_cast<float>(center_.getWidth()), 20.0f),
               juce::Justification::centred, false);
  }

  // ---- 右栏 272：LUFS / 12 通道电平 / 扩散度环 ----
  {
    const auto rr = rightBar_.toFloat();
    g.setColour(bgBase.withAlpha(0.55f));
    g.fillRect(rr);
    g.setColour(hairline2);
    g.drawLine(rr.getX() + 0.5f, rr.getY() + 16.0f, rr.getX() + 0.5f, rr.getBottom() - 16.0f, 1.0f);
    const float pad = 24.0f;
    const float x0 = rr.getX() + pad;
    float y = rr.getY() + 20.0f;
    g.setColour(textMuted);
    g.setFont(mono(9.0f, 0.2f));
    g.drawText("LOUDNESS", juce::Rectangle<float>(x0, y, 180.0f, 14.0f), juce::Justification::centredLeft, false);
    y += 16.0f;
    g.setColour(textPrimary);
    g.setFont(mono(44.0f, -0.02f));
    char buf[48];
    if (hasLufs_) std::snprintf(buf, sizeof buf, "%.1f", static_cast<double>(lufs_));
    else std::snprintf(buf, sizeof buf, "--");
    g.drawText(buf, juce::Rectangle<float>(x0, y, 170.0f, 52.0f), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(9.0f, 0.2f));
    g.drawText("LUFS", juce::Rectangle<float>(x0 + 132.0f, y + 30.0f, 60.0f, 14.0f), juce::Justification::centredLeft, false);
    y += 66.0f;

    g.setColour(textMuted);
    g.setFont(mono(9.0f, 0.2f));
    g.drawText("CHANNELS", juce::Rectangle<float>(x0, y, 180.0f, 14.0f), juce::Justification::centredLeft, false);
    y += 20.0f;
    for (int i = 0; i < 12; ++i) {
      const float norm = juce::jlimit(0.0f, 1.0f, (rmsDb_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
      const float holdNorm = juce::jlimit(0.0f, 1.0f, (peakHold_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
      g.setColour(textMuted);
      g.setFont(mono(9.0f));
      g.drawText(kChName[i], juce::Rectangle<float>(x0, y, 30.0f, 12.0f), juce::Justification::centredLeft, false);
      juce::Rectangle<float> track(x0 + 34.0f, y + 5.0f, 168.0f, 2.0f);
      g.setColour(hairline2);
      g.fillRect(track);
      g.setColour(channelColour(i).withAlpha(0.92f));
      g.fillRect(track.withWidth(track.getWidth() * norm));
      g.setColour(gold1.withAlpha(0.9f));
      g.fillRect(juce::Rectangle<float>(track.getX() + track.getWidth() * holdNorm - 1.0f, y + 3.0f, 2.0f, 6.0f));
      y += 15.0f;
    }
    y += 10.0f;
    g.setColour(textMuted);
    g.setFont(mono(9.0f, 0.2f));
    g.drawText("DIFFUSION", juce::Rectangle<float>(x0, y, 180.0f, 14.0f), juce::Justification::centredLeft, false);
    y += 18.0f;
    const float ringR = 34.0f;
    const juce::Point<float> rc(x0 + ringR, y + ringR);
    juce::Path ring;
    ring.addCentredArc(rc.x, rc.y, ringR, ringR, 0.0f, -kPi * 0.5f, -kPi * 0.5f + kPi * 2.0f * juce::jlimit(0.0f, 1.0f, diffusion_), true);
    g.setColour(hairline);
    g.drawEllipse(rc.x - ringR, rc.y - ringR, ringR * 2, ringR * 2, 1.0f);
    g.setColour(gold2);
    g.strokePath(ring, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(textPrimary);
    g.setFont(mono(13.0f));
    std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(diffusion_));
    g.drawText(buf, juce::Rectangle<float>(x0 + 96.0f, y + ringR - 16.0f, 100.0f, 20.0f), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(sans(11.0f));
    g.drawText(U8("声场扩散度"), juce::Rectangle<float>(x0 + 96.0f, y + ringR + 4.0f, 110.0f, 18.0f), juce::Justification::centredLeft, false);
  }

  // ---- 控制条 92 ----
  {
    const auto tr = transport_.toFloat();
    g.setColour(bgDeep.withAlpha(0.92f));
    g.fillRect(tr);
    g.setColour(hairline);
    g.drawLine(0.0f, tr.getY() + 0.5f, w, tr.getY() + 0.5f, 1.0f);

    // 播放键 52：金色径向渐变 + 内阴影环
    const auto pb = playBtn_.toFloat();
    const auto pc = pb.getCentre();
    juce::ColourGradient halo(gold2.withAlpha(0.30f), pc.x, pc.y, gold2.withAlpha(0.0f), pc.x, pc.y + 40.0f, true);
    g.setGradientFill(halo);
    g.fillEllipse(pc.x - 40.0f, pc.y - 40.0f, 80.0f, 80.0f);
    juce::ColourGradient pg(gold1, pc.x - 18.0f, pc.y - 20.0f, gold3, pc.x + 18.0f, pc.y + 20.0f, true);
    g.setGradientFill(pg);
    g.fillEllipse(pb);
    g.setColour(gold4.withAlpha(0.9f));
    g.drawEllipse(pb.reduced(0.5f), 1.0f);
    g.setColour(hex(0x1A1208));
    if (playing_) {
      g.fillRect(juce::Rectangle<float>(pc.x - 9.0f, pc.y - 10.0f, 6.0f, 20.0f));
      g.fillRect(juce::Rectangle<float>(pc.x + 3.0f, pc.y - 10.0f, 6.0f, 20.0f));
    } else {
      juce::Path tri;
      tri.addTriangle(pc.x - 7.0f, pc.y - 10.0f, pc.x - 7.0f, pc.y + 10.0f, pc.x + 11.0f, pc.y);
      g.fillPath(tri);
    }

    // 时间码
    g.setColour(textSecondary);
    g.setFont(mono(13.0f));
    g.drawText(fmtTime(posSec_), juce::Rectangle<int>(playBtn_.getRight() + 20, transport_.getY(), 60, kTransportH),
               juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(10.0f));
    g.drawText(fmtTime(durSec_), juce::Rectangle<int>(progressRect_.getRight() + 16, transport_.getY(), 60, kTransportH),
               juce::Justification::centredLeft, false);

    // 进度条 h3：细金线 + 发光把手
    const auto pr = progressRect_.toFloat();
    const float prog = static_cast<float>(durSec_ > 0 ? posSec_ / durSec_ : 0.0);
    g.setColour(hairline);
    g.fillRoundedRectangle(pr.withHeight(3.0f), 1.5f);
    g.setColour(gold2);
    g.fillRoundedRectangle(pr.withHeight(3.0f).withWidth(pr.getWidth() * prog), 1.5f);
    const float hx = pr.getX() + pr.getWidth() * prog;
    juce::ColourGradient kg(gold1.withAlpha(0.55f), hx, pr.getCentreY(), gold1.withAlpha(0.0f), hx, pr.getCentreY() + 10.0f, true);
    g.setGradientFill(kg);
    g.fillEllipse(hx - 10.0f, pr.getCentreY() - 10.0f, 20.0f, 20.0f);
    g.setColour(gold1);
    g.fillEllipse(hx - 5.0f, pr.getCentreY() - 5.0f, 10.0f, 10.0f);

    // 音量 / 全屏图标
    g.setColour(textMuted);
    g.setFont(sans(15.0f));
    g.drawText(U8("🔊"), juce::Rectangle<int>(progressRect_.getRight() + 84, transport_.getY(), 30, kTransportH),
               juce::Justification::centred, false);
    g.setColour(hairline);
    g.drawLine(static_cast<float>(progressRect_.getRight() + 124), tr.getCentreY() - 10.0f,
               static_cast<float>(progressRect_.getRight() + 124), tr.getCentreY() + 10.0f, 1.0f);
    g.setColour(textMuted);
    g.drawText(U8("⛶"), juce::Rectangle<int>(progressRect_.getRight() + 136, transport_.getY(), 30, kTransportH),
               juce::Justification::centred, false);
  }

  // ---- 状态条 30 ----
  {
    const auto sr = statusBar_.toFloat();
    g.setColour(bgDeep);
    g.fillRect(sr);
    g.setColour(hairline2);
    g.drawLine(0.0f, sr.getY() + 0.5f, w, sr.getY() + 0.5f, 1.0f);
    const bool hasErr = errorText_.isNotEmpty() && errorText_.trim().isNotEmpty();
    const bool hasHint = !hasErr && hintText_.isNotEmpty();
    g.setColour(hasErr ? danger : (hasHint ? gold2 : sage));
    g.fillEllipse(sr.getX() + 24.0f, sr.getCentreY() - 3.0f, 6.0f, 6.0f);
    g.setColour(hasErr ? danger : (hasHint ? textGold : textSecondary));
    g.setFont(sans(11.0f, 0.02f));
    g.drawText(hasErr ? errorText_ : (hasHint ? hintText_ : statusLeft_), juce::Rectangle<float>(38.0f, sr.getY(), w * 0.62f, sr.getHeight()),
               juce::Justification::centredLeft, true);
    g.setColour(textMuted);
    g.setFont(mono(10.0f, 0.02f));
    g.drawText(statusRight_, juce::Rectangle<float>(w - 440.0f, sr.getY(), 416.0f, sr.getHeight()),
               juce::Justification::centredRight, true);
  }
}

void MainComponent::paintSphere(juce::Graphics& g, juce::Rectangle<float> area) {
  const float w = area.getWidth(), h = area.getHeight();
  const float cx = area.getCentreX(), cy = area.getCentreY() - h * 0.02f;
  const float r = juce::jmin(w, h) * 0.29f; // PRD §7.6：min(中区宽, 可用高) × 0.29

  // 外发光（径向渐变叠层）
  {
    const float gr = r * 1.9f;
    juce::ColourGradient glow(gold2.withAlpha(0.16f), cx, cy, gold2.withAlpha(0.0f), cx, cy + gr, true);
    glow.addColour(0.45, gold3.withAlpha(0.07f));
    g.setGradientFill(glow);
    g.fillEllipse(cx - gr, cy - gr, gr * 2, gr * 2);
  }

  // 地面倒影椭圆 ry = r × 0.10
  {
    const float ry = r * 0.10f;
    const float footY = cy + r * 1.06f;
    juce::ColourGradient shadow(gold2.withAlpha(0.20f), cx, footY, gold2.withAlpha(0.0f), cx + r * 1.15f, footY, false);
    shadow.addColour(0.4, gold3.withAlpha(0.06f));
    g.setColour(hex(0x000000, 0.35f));
    g.fillEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f);
    g.setGradientFill(shadow);
    g.fillEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f);
    g.setColour(gold3.withAlpha(0.25f));
    g.drawEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f, 1.0f);
  }

  // 球体本体：左上高光 → 暗部
  {
    juce::ColourGradient body(gold2.withAlpha(0.42f), cx - r * 0.35f, cy - r * 0.42f, hex(0x0B0907), cx + r * 0.25f, cy + r * 0.55f, true);
    body.addColour(0.35, gold4.withAlpha(0.55f));
    body.addColour(0.72, hex(0x120E0B));
    g.setGradientFill(body);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.setColour(gold1.withAlpha(0.55f));
    g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.0f);
    // 经纬参考线
    g.setColour(gold1.withAlpha(0.08f));
    g.drawEllipse(cx - r, cy - r * 0.42f, r * 2.0f, r * 0.84f, 1.0f);
    g.drawEllipse(cx - r * 0.42f, cy - r, r * 0.84f, r * 2.0f, 1.0f);
    // 核心光点
    juce::ColourGradient core(gold1.withAlpha(0.85f), cx, cy - r * 0.18f, gold1.withAlpha(0.0f), cx, cy - r * 0.18f + r * 0.55f, true);
    g.setGradientFill(core);
    g.fillEllipse(cx - r * 0.5f, cy - r * 0.18f - r * 0.5f, r, r);
  }

  // 12 条射线：长度按通道 RMS 映射（-60…0 dB → 0…1）
  g.saveState();
  g.reduceClipRegion(area.toNearestInt());
  for (int i = 0; i < 12; ++i) {
    const RayDir& d = kRay[i];
    const float az = d.az * kPi / 180.0f;
    const float el = d.el * kPi / 180.0f;
    const float dx = std::sin(az) * std::cos(el);
    const float dy = -std::sin(el) - std::cos(az) * std::cos(el) * 0.42f; // 伪透视：前方(cos az)投影向下
    float norm = juce::jlimit(0.0f, 1.0f, (rmsDb_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
    const float breath = 0.92f + 0.08f * std::sin(static_cast<float>(phase_) * 2.0f + static_cast<float>(i));
    const float len = r * (0.28f + 0.82f * norm * breath);
    const juce::Point<float> p0(cx + dx * r * 0.92f, cy + dy * r * 0.92f);
    const juce::Point<float> p1(cx + dx * (r + len), cy + dy * (r + len));
    const juce::Colour cc = channelColour(i);
    juce::ColourGradient lg(cc.withAlpha(0.95f * (0.35f + 0.65f * norm)), p0.x, p0.y, cc.withAlpha(0.0f), p1.x, p1.y, false);
    g.setGradientFill(lg);
    g.drawLine({p0, p1}, 1.6f);
    // 端点光点
    const float dotR = 2.2f + 3.2f * norm;
    juce::ColourGradient dg(cc.withAlpha(0.85f), p1.x, p1.y, cc.withAlpha(0.0f), p1.x, p1.y + dotR * 3.0f, true);
    g.setGradientFill(dg);
    g.fillEllipse(p1.x - dotR, p1.y - dotR, dotR * 2.0f, dotR * 2.0f);
  }
  g.restoreState();

  // 对象掠过提示（居中 11px，位于球下；演示模式由 A03 覆盖层负责文字，不画提示）
  if (!presentation_) {
    g.setColour(textMuted);
    g.setFont(sans(11.0f, 0.08f));
    const juce::String hint = playing_ ? (demo_ ? U8("Mock 7.1.4 · 实时分析") : U8("播放中 · 实时分析"))
                                       : (stateText_ == "ENDED" ? U8("播放完毕 · 按 ▶ 重播")
                                                                : (durSec_ > 0.0 ? U8("已暂停 · 按 ▶ 继续") : U8("已停止")));
    g.drawText(hint, juce::Rectangle<float>(area.getX(), cy + r + 36.0f, w, 18.0f), juce::Justification::centred, false);
  }
}