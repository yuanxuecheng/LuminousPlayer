#include "DetachedWindows.h"

#include "Theme.h"
#include "VideoPreview.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace lp::theme;

namespace {

// 真正的无边框全屏（区别于 JUCE Windows 端 setFullScreen 只是 SW_SHOWMAXIMIZED）：
//   * 进入：保存现有外框矩形与窗口样式，去掉标题栏/边框，把窗口铺满它「当前所在」的显示器
//     （GetMonitorInfo(rcMonitor) 含任务栏区域，因此拖到扩展屏后全屏会铺满那块屏）；
//   * 退出：恢复原窗口样式与进入前的外框矩形。
// 非 Windows 平台退回 JUCE 的 setFullScreen。
bool applyDetachedFullScreen(juce::Component& win, bool enter, bool& fullscreen,
                             juce::Rectangle<int>& windowedBounds, juce::Rectangle<int>& windowedOuter,
                             std::intptr_t& savedStyle) {
#ifdef _WIN32
  auto* peer = win.getPeer();
  if (peer == nullptr) return false;
  auto* hwnd = static_cast<HWND>(peer->getNativeHandle());
  if (hwnd == nullptr) return false;
  if (enter) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return false;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon == nullptr || !GetMonitorInfoW(mon, &mi)) return false;
    windowedBounds = win.getBounds();
    windowedOuter = {static_cast<int>(wr.left), static_cast<int>(wr.top), static_cast<int>(wr.right - wr.left),
                     static_cast<int>(wr.bottom - wr.top)};
    savedStyle = GetWindowLongPtr(hwnd, GWL_STYLE);
    LONG_PTR style = savedStyle;
    style &= ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW);
    style |= static_cast<LONG_PTR>(WS_POPUP | WS_VISIBLE);
    SetWindowLongPtr(hwnd, GWL_STYLE, style);
    SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    fullscreen = true;
    return true;
  }
  if (!fullscreen) return true;
  SetWindowLongPtr(hwnd, GWL_STYLE, savedStyle);
  const int x = windowedOuter.getX(), y = windowedOuter.getY();
  const int w = windowedOuter.getWidth(), h = windowedOuter.getHeight();
  SetWindowPos(hwnd, HWND_TOP, x, y, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
  fullscreen = false;
  return true;
#else
  auto* rw = dynamic_cast<juce::ResizableWindow*>(&win);
  if (rw == nullptr) return false;
  if (enter) windowedBounds = win.getBounds();
  rw->setFullScreen(enter);
  if (!enter && !windowedBounds.isEmpty()) win.setBounds(windowedBounds);
  fullscreen = enter;
  return true;
#endif
}

}  // namespace

// ============================================================================
// DetachedVideoWindow::Canvas —— 独立视频画布
// 直接在主线程消费 VideoFrameMailbox 并用软件 Image 绘制：
//   * 不再持有第二个 OpenGLContext，避免跨屏/跨显卡拖动时 WGL 表面卡死或丢失刷新；
//   * 软件 Image + D2D 窗口绘制，24 fps 960x540 解码帧在本机足够轻量，拖到扩展屏/全屏稳定；
//   * 右上角「全屏 / 收回主窗」与底部提示直接画在同一张画布上，无双重合成延迟。
// ============================================================================
class DetachedVideoWindow::Canvas final : public juce::Component,
                                          private juce::Timer {
public:
  Canvas(std::shared_ptr<VideoFrameMailbox> mailbox, std::function<void()> onToggleFs,
         std::function<void()> onClose, std::function<void()> onSpace)
      : mailbox_(std::move(mailbox)), onToggleFs_(std::move(onToggleFs)), onClose_(std::move(onClose)),
        onSpace_(std::move(onSpace)) {
    setOpaque(true);
    setWantsKeyboardFocus(true);
    startTimerHz(30);
  }

  ~Canvas() override {
    stopTimer();
  }

  void setFullscreenMode(bool fs) {
    if (fullscreen_ == fs) return;
    fullscreen_ = fs;
    repaint();
  }

  void paint(juce::Graphics& g) override {
    const int w = getWidth();
    const int h = getHeight();
    g.fillAll(juce::Colour(0xff000000));

    if (frameImage_.isValid() && w > 0 && h > 0) {
      const double sx = static_cast<double>(w) / static_cast<double>(frameImage_.getWidth());
      const double sy = static_cast<double>(h) / static_cast<double>(frameImage_.getHeight());
      const double fit = std::min(sx, sy);
      const int dw = juce::jmax(1, juce::roundToInt(static_cast<double>(frameImage_.getWidth()) * fit));
      const int dh = juce::jmax(1, juce::roundToInt(static_cast<double>(frameImage_.getHeight()) * fit));
      const juce::Rectangle<int> dst((w - dw) / 2, (h - dh) / 2, dw, dh);
      // 独立视频窗在 2 核机上要与 JOC 解码/分析线程抢 CPU：双线性缩放足够清晰且比 high 快数倍，
      // 避免 24 fps 软件缩放把 UI 线程吃满后拖慢分析线程（可视化滞后数秒的根因之一）。
      g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
      g.drawImage(frameImage_, dst.toFloat(), false);
    }

    // 顶部按钮与等待提示使用逻辑坐标，跟随 DPI/窗口缩放自动放大
    paintChrome(g, w, h);
  }

  void mouseMove(const juce::MouseEvent& e) override {
    const auto rects = chromeRects(static_cast<float>(getWidth()));
    const auto pos = e.position;
    const bool over = rects.fs.contains(pos) || rects.close.contains(pos);
    setMouseCursor(over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
  }

  void mouseDown(const juce::MouseEvent& e) override {
    const auto rects = chromeRects(static_cast<float>(getWidth()));
    const auto pos = e.position;
    if (rects.fs.contains(pos)) {
      if (onToggleFs_) onToggleFs_();
      return;
    }
    if (rects.close.contains(pos)) {
      if (onClose_) onClose_();
      return;
    }
    grabKeyboardFocus();
  }

  void mouseDoubleClick(const juce::MouseEvent& e) override {
    const auto rects = chromeRects(static_cast<float>(getWidth()));
    if (rects.fs.contains(e.position) || rects.close.contains(e.position)) return;
    if (onToggleFs_) onToggleFs_();
  }

  bool keyPressed(const juce::KeyPress& key) override {
    if ((key == juce::KeyPress::spaceKey || key.getTextCharacter() == ' ') && onSpace_) {
      onSpace_();
      return true;
    }
    if (key == juce::KeyPress::F11Key || key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') {
      if (onToggleFs_) onToggleFs_();
      return true;
    }
    if (key == juce::KeyPress::escapeKey) {
      if (fullscreen_) {
        if (onToggleFs_) onToggleFs_();
      } else {
        if (onClose_) onClose_();
      }
      return true;
    }
    return false;
  }

private:
  struct ChromeRects {
    juce::Rectangle<float> fs;
    juce::Rectangle<float> close;
  };

  static ChromeRects chromeRects(float w) {
    const float margin = 14.0f, bh = 30.0f, gap = 8.0f, fsW = 108.0f, closeW = 96.0f;
    const juce::Rectangle<float> fs(w - margin - fsW, margin, fsW, bh);
    const juce::Rectangle<float> cl(fs.getX() - gap - closeW, margin, closeW, bh);
    return {fs, cl};
  }

  // 顶部按钮与底部提示只在窗口尺寸/全屏态变化时排版成形一次，缓存成两条透明贴图；
  // 每帧只 blit 顶部 52px + 底部 46px 两条小图，避免 24 fps 反复成形中文按钮（实测 UI 线程主要开销之一）。
  void ensureChromeCache(int w, int h) {
    if (chromeW_ == w && chromeH_ == h && chromeFullscreen_ == fullscreen_ && chromeTop_.isValid() &&
        chromeBottom_.isValid())
      return;
    chromeW_ = w;
    chromeH_ = h;
    chromeFullscreen_ = fullscreen_;
    const int topH = 52, botH = 46;
    chromeTop_ = juce::Image(juce::Image::ARGB, juce::jmax(1, w), topH, true, juce::SoftwareImageType());
    chromeBottom_ = juce::Image(juce::Image::ARGB, juce::jmax(1, w), botH, true, juce::SoftwareImageType());
    {
      juce::Graphics tg(chromeTop_);
      const auto rects = chromeRects(static_cast<float>(w));
      const auto pill = [&](juce::Graphics& g, juce::Rectangle<float> r, const juce::String& label, bool primary) {
        g.setColour(hex(0x0A0806, 0.78f));
        g.fillRoundedRectangle(r, r.getHeight() * 0.5f);
        g.setColour(primary ? gold2.withAlpha(0.9f) : gold3.withAlpha(0.75f));
        g.drawRoundedRectangle(r.reduced(0.5f), r.getHeight() * 0.5f, 1.0f);
        g.setColour(primary ? textGold : textSecondary);
        g.setFont(sans(11.0f, 0.03f));
        g.drawText(label, r, juce::Justification::centred, false);
      };
      pill(tg, rects.fs, fullscreen_ ? U8("⛶ 退出全屏") : U8("⛶ 全屏"), true);
      pill(tg, rects.close, U8("⇲ 收回主窗"), false);
    }
    if (h > 160) {
      juce::Graphics bg(chromeBottom_);
      const juce::String hint = U8("拖动到扩展屏 · 双击 / F 切换全屏 · Esc 退出全屏或收回");
      const juce::Font f = sans(10.5f, 0.03f);
      const float tw = juce::GlyphArrangement::getStringWidth(f, hint);
      const juce::Rectangle<float> hr(14.0f, 8.0f, tw + 22.0f, 24.0f);
      bg.setColour(hex(0x050403, 0.62f));
      bg.fillRoundedRectangle(hr, 12.0f);
      bg.setColour(textSecondary.withAlpha(0.88f));
      bg.setFont(f);
      bg.drawText(hint, hr, juce::Justification::centred, false);
    }
  }

  void paintChrome(juce::Graphics& g, int w, int h) {
    if (!hasFrame_) {
      g.setColour(textSecondary);
      g.setFont(sans(17.0f, 0.04f));
      g.drawText(U8("等待视频画面…"), juce::Rectangle<float>(0.0f, static_cast<float>(h) * 0.5f - 34.0f,
                                                           static_cast<float>(w), 30.0f),
                 juce::Justification::centred, false);
      g.setColour(textMuted);
      g.setFont(sans(12.0f, 0.03f));
      g.drawText(U8("当前文件没有视频轨，或首帧画面尚未就绪"), juce::Rectangle<float>(0.0f, static_cast<float>(h) * 0.5f + 6.0f,
                                                                 static_cast<float>(w), 24.0f),
                 juce::Justification::centred, false);
    }
    ensureChromeCache(w, h);
    g.drawImageAt(chromeTop_, 0, 0);
    if (h > 160) g.drawImageAt(chromeBottom_, 0, h - 46);
  }

  void timerCallback() override {
    if (!isShowing()) return;
    if (pollMailbox()) repaint();
  }

  bool pollMailbox() {
    if (!mailbox_) return false;
    int w = 0, h = 0;
    std::uint64_t seen = seenSeq_;
    // 解码线程已预转换 BGRA（PixelARGB 字节序）；这里只做整行 memcpy，避免 UI 线程逐像素转换。
    if (!mailbox_->copyARGBIfNew(seen, w, h, scratch_)) return false;
    seenSeq_ = seen;
    const bool valid = w > 0 && h > 0 &&
                       scratch_.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
    if (!valid) {
      if (hasFrame_ || frameImage_.isValid()) {
        hasFrame_ = false;
        frameImage_ = {};
        return true;
      }
      return false;
    }
    if (!frameImage_.isValid() || frameImage_.getWidth() != w || frameImage_.getHeight() != h) {
      // 原生图像（Windows 为 D2D 位图）：由窗口 GPU/D2D 上下文缩放绘制，避免 UI 线程软件双线性缩放吃满一核。
      frameImage_ = juce::Image(juce::Image::ARGB, w, h, true, juce::NativeImageType());
    }
    juce::Image::BitmapData bd(frameImage_, juce::Image::BitmapData::writeOnly);
    const size_t rowBytes = static_cast<size_t>(w) * 4u;
    for (int y = 0; y < h; ++y) {
      const auto* src = scratch_.data() + static_cast<std::size_t>(y) * rowBytes;
      auto* dst = bd.getLinePointer(y);
      std::memcpy(dst, src, rowBytes);
    }
    hasFrame_ = true;
    return true;
  }

  std::shared_ptr<VideoFrameMailbox> mailbox_;
  std::function<void()> onToggleFs_, onClose_, onSpace_;
  std::uint64_t seenSeq_ = 0;
  std::vector<std::uint8_t> scratch_;
  juce::Image frameImage_;
  juce::Image chromeTop_, chromeBottom_;
  int chromeW_ = 0, chromeH_ = 0;
  bool chromeFullscreen_ = false;
  bool hasFrame_ = false;
  bool fullscreen_ = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Canvas)
};

DetachedVideoWindow::DetachedVideoWindow(std::shared_ptr<VideoFrameMailbox> mailbox)
    : DocumentWindow(U8("Luminous Player · 视频"), juce::Colour(0xff000000), DocumentWindow::allButtons) {
  setUsingNativeTitleBar(true);
  auto* c = new Canvas(std::move(mailbox), [this] { toggleFullScreen(); }, [this] { closeButtonPressed(); },
                       [this] { if (onTogglePlay) onTogglePlay(); });
  canvas_ = c;
  setContentOwned(c, true);
  setResizable(true, true);
  setResizeLimits(480, 270, 12000, 7000);
}

DetachedVideoWindow::~DetachedVideoWindow() = default;

void DetachedVideoWindow::focusContent() {
  if (canvas_) canvas_->grabKeyboardFocus();
}

void DetachedVideoWindow::activeWindowStatusChanged() {
  juce::DocumentWindow::activeWindowStatusChanged();
  if (isShowing() && isActiveWindow()) focusContent();
}

void DetachedVideoWindow::toggleFullScreen() {
  applyFullScreen(!fullscreen_);
}

void DetachedVideoWindow::applyFullScreen(bool next) {
  applyDetachedFullScreen(*this, next, fullscreen_, windowedBounds_, windowedOuter_, savedStyle_);
  if (canvas_) {
    canvas_->setFullscreenMode(fullscreen_);
    if (fullscreen_) canvas_->grabKeyboardFocus();
  }
}

void DetachedVideoWindow::closeButtonPressed() {
  if (onClose) onClose();
}

bool DetachedVideoWindow::keyPressed(const juce::KeyPress& key) {
  if (key == juce::KeyPress::spaceKey || key.getTextCharacter() == ' ') {
    if (onTogglePlay) onTogglePlay();
    return true;
  }
  if (key == juce::KeyPress::F11Key || key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') {
    toggleFullScreen();
    return true;
  }
  if (key == juce::KeyPress::escapeKey) {
    if (fullscreen_)
      toggleFullScreen();
    else
      closeButtonPressed();
    return true;
  }
  return DocumentWindow::keyPressed(key);
}

// ============================================================================
// DetachedVizWindow —— 承载同一个 LuminousVizView（不复制、不双跑 GL）
// ============================================================================
DetachedVizWindow::DetachedVizWindow(juce::Component& content)
    : DocumentWindow(U8("Luminous Player · 可视化多球"), juce::Colour(0xff050403), DocumentWindow::allButtons) {
  setUsingNativeTitleBar(true);
  setContentNonOwned(&content, true);
  setResizable(true, true);
  setResizeLimits(480, 320, 12000, 7000);
}

void DetachedVizWindow::focusContent() {
  if (auto* c = getContentComponent()) {
    c->setWantsKeyboardFocus(true);
    c->grabKeyboardFocus();
  }
}

void DetachedVizWindow::activeWindowStatusChanged() {
  juce::DocumentWindow::activeWindowStatusChanged();
  if (isShowing() && isActiveWindow()) focusContent();
}

void DetachedVizWindow::toggleFullScreen() {
  applyFullScreen(!fullscreen_);
}

void DetachedVizWindow::applyFullScreen(bool next) {
  applyDetachedFullScreen(*this, next, fullscreen_, windowedBounds_, windowedOuter_, savedStyle_);
  if (auto* c = getContentComponent()) {
    if (fullscreen_) c->grabKeyboardFocus();
  }
  if (onFullScreenChanged) onFullScreenChanged();
}

void DetachedVizWindow::closeButtonPressed() {
  if (onClose) onClose();
}

bool DetachedVizWindow::keyPressed(const juce::KeyPress& key) {
  if (key == juce::KeyPress::spaceKey || key.getTextCharacter() == ' ') {
    if (onTogglePlay) onTogglePlay();
    return true;
  }
  if (key == juce::KeyPress::F11Key || key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') {
    toggleFullScreen();
    return true;
  }
  if (key == juce::KeyPress::escapeKey) {
    if (fullscreen_)
      toggleFullScreen();
    else
      closeButtonPressed();
    return true;
  }
  return DocumentWindow::keyPressed(key);
}