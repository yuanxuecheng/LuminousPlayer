#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "Theme.h"

using namespace lp::theme;

#include "PlayerEngine.h"

#include <array>
#include <memory>

class LuminousVizView;

// Luminous Player 主界面：A01 欢迎/空状态 + A02 播放中主界面（v1.2 黑金）
// M2 起：真实文件播放（FfprobeCliProbe → FfmpegCliDecoder → ic::Session → JuceAudioOutput），
// 界面指标（LUFS / 12 通道电平 / 扩散度 / 球体射线）来自 ImmersiveCore ISA 的真实 MeterFrame。
class MainComponent final : public juce::Component,
                            private juce::Timer,
                            public juce::FileDragAndDropTarget {
public:
  explicit MainComponent(juce::String openFilePath = {}, bool demo = false,
                         bool classicViz = false);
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
  void loadDemo();
  void openChooser();
  void goWelcome();
  void toggleVizMode();
  void syncVizLayout();

  PlayerEngine engine_;
  View view_ = View::Welcome;
  // 中区可视化：默认「体积渲染」（复用原 Luminous 的 AudioAnalyzer + VolumeRenderer 成型方案），
  // 可切换回 M2 的「经典金球」（2D 射线视图，见 paintSphere）——两套共用同一个真实引擎数据源
  std::unique_ptr<LuminousVizView> viz_;
  bool volumeViz_ = true;
  juce::String vizLayoutKey_;
  bool playing_ = false;
  bool dragOver_ = false;
  double phase_ = 0.0;
  double posSec_ = 0.0;
  double durSec_ = 0.0;
  float lufs_ = -60.0f;
  float diffusion_ = 0.0f;
  bool hasLufs_ = false;
  std::array<float, 12> rmsDb_{};
  std::array<float, 12> peakHold_{};

  // 界面文本（由 PlayerSnapshot 刷新）
  juce::String trackName_{U8("未打开文件")};
  juce::String trackSub_{U8("拖入文件开始")};
  juce::String containerText_{"-"};
  juce::String codecText_{"-"};
  juce::String sampleRateText_{"-"};
  juce::String badgeText_{U8("空间音频")};
  juce::String statusLeft_{U8("未播放")};
  juce::String statusRight_{""};
  juce::String errorText_{" "};
  juce::String hintText_{""};
  juce::String stateText_{"IDLE"};
  bool demo_ = false;

  // 布局（A02 像素级：顶栏 72 / 左右栏 272 / 控制条 92 / 状态条 30）
  juce::Rectangle<int> topBar_, leftBar_, rightBar_, center_, transport_, statusBar_;
  juce::Rectangle<int> logoRect_, dropZone_, chooseBtn_, playBtn_, backRect_, progressRect_;
  juce::Rectangle<int> vizToggleRect_, vizRect_;
  std::unique_ptr<juce::FileChooser> chooser_;
};