#pragma once
// 独立窗口：
//   * DetachedVideoWindow  —— 视频播放独立窗口（主线程软件帧绘制，支持拖到任意扩展屏全屏）
//   * DetachedVizWindow    —— 可视化多球独立窗口（复用主界面同一个 LuminousVizView GL 组件）
// 两个窗口都使用原生标题栏，可自由拖到扩展屏；窗口内右上角有「全屏 / 收回主窗」按钮，
// 同时支持 F / F11 切换全屏、Esc 退出全屏（非全屏时 Esc 收回主窗）。
// 全屏为真正的无边框全屏：铺满窗口当前所在显示器（包括扩展屏/任务栏区域），不再是 Windows 的"最大化"。

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <functional>
#include <memory>

struct VideoFrameMailbox;

class DetachedVideoWindow final : public juce::DocumentWindow {
public:
  explicit DetachedVideoWindow(std::shared_ptr<VideoFrameMailbox> mailbox);
  ~DetachedVideoWindow() override;

  std::function<void()> onClose;
  std::function<void()> onTogglePlay;
  void toggleFullScreen();
  bool isFullScreenNow() const { return fullscreen_; }
  void closeButtonPressed() override;
  bool keyPressed(const juce::KeyPress& key) override;
  void activeWindowStatusChanged() override;
  void focusContent();

private:
  void applyFullScreen(bool next);

  class Canvas;
  Canvas* canvas_ = nullptr;
  bool fullscreen_ = false;
  juce::Rectangle<int> windowedBounds_;
  juce::Rectangle<int> windowedOuter_;
  std::intptr_t savedStyle_ = 0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DetachedVideoWindow)
};

class DetachedVizWindow final : public juce::DocumentWindow {
public:
  explicit DetachedVizWindow(juce::Component& content);
  ~DetachedVizWindow() override = default;

  std::function<void()> onClose;
  std::function<void()> onTogglePlay;
  std::function<void()> onFullScreenChanged;
  void toggleFullScreen();
  void exitFullScreen() { if (fullscreen_) applyFullScreen(false); }
  bool isFullScreenNow() const { return fullscreen_; }
  void closeButtonPressed() override;
  bool keyPressed(const juce::KeyPress& key) override;
  void activeWindowStatusChanged() override;
  void focusContent();

private:
  void applyFullScreen(bool next);

  bool fullscreen_ = false;
  juce::Rectangle<int> windowedBounds_;
  juce::Rectangle<int> windowedOuter_;
  std::intptr_t savedStyle_ = 0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DetachedVizWindow)
};