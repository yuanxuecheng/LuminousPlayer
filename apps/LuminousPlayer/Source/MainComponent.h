#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "Theme.h"

using namespace lp::theme;

#include <array>
#include <memory>

// Luminous Player 主界面（M0 界面骨架）：A01 欢迎/空状态 + A02 播放中主界面（v1.2 黑金）
class MainComponent final : public juce::Component,
                            private juce::Timer,
                            public juce::FileDragAndDropTarget {
public:
  explicit MainComponent(bool demo = false);
  ~MainComponent() override;

  void paint(juce::Graphics& g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent& e) override;
  bool keyPressed(const juce::KeyPress& key) override;

  bool isInterestedInFileDrag(const juce::StringArray& files) override;
  void filesDropped(const juce::StringArray& files, int x, int y) override;
  void fileDragEnter(const juce::StringArray&, int, int) override;
  void fileDragExit(const juce::StringArray&) override;

private:
  enum class View { Welcome, Player };

  void timerCallback() override;
  void layoutFor(int w, int h);
  void paintWelcome(juce::Graphics& g);
  void paintPlayer(juce::Graphics& g);
  void paintSphere(juce::Graphics& g, juce::Rectangle<float> area);
  void loadFile(const juce::File& f);
  void openChooser();

  View view_ = View::Welcome;
  bool playing_ = false;
  bool dragOver_ = false;
  double phase_ = 0.0;
  double posSec_ = 0.0;
  double durSec_ = 214.0;
  float lufs_ = -18.4f;
  float diffusion_ = 0.42f;
  std::array<float, 12> rmsDb_{};
  std::array<float, 12> peakHold_{};
  juce::String trackName_{U8("Luminous Demo · 7.1.4 Immersive")};
  juce::String trackSub_{U8("空间音频样片 · EAC3-JOC")};

  // 布局（A02 像素级：顶栏 72 / 左右栏 272 / 控制条 92 / 状态条 30）
  juce::Rectangle<int> topBar_, leftBar_, rightBar_, center_, transport_, statusBar_;
  juce::Rectangle<int> logoRect_, dropZone_, chooseBtn_, playBtn_, backRect_, progressRect_;
  std::unique_ptr<juce::FileChooser> chooser_;
};