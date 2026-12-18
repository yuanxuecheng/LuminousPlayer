#include <juce_gui_extra/juce_gui_extra.h>

#include "MainComponent.h"

class LuminousApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Luminous Player"; }
  const juce::String getApplicationVersion() override { return "0.1.0"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    bool demo = false;
    juce::String openPath;
    // 使用 JUCE 已按系统规则拆分/去引号的参数数组（路径可含空格/中文）
    const auto args = juce::JUCEApplicationBase::getCommandLineParameterArray();
    for (const auto& raw : args) {
      const auto a = raw.unquoted();
      if (a == "--demo") demo = true;
      else if (a.isNotEmpty() && juce::File(a).existsAsFile()) openPath = a;
    }
    mainWindow_ = std::make_unique<MainWindow>(getApplicationName(), openPath, demo);
  }
  void shutdown() override { mainWindow_ = nullptr; }

private:
  class MainWindow final : public juce::DocumentWindow {
  public:
    MainWindow(const juce::String& name, const juce::String& openPath, bool demo)
        : DocumentWindow(name, juce::Colour(0xFF0A0806), DocumentWindow::allButtons) {
      setUsingNativeTitleBar(true);
      setContentOwned(new MainComponent(openPath, demo), true);
      setResizable(true, false);
      setResizeLimits(1200, 760, 3840, 2160);
      centreWithSize(1440, 900); // A01/A02 画板尺寸
      setVisible(true);
    }
    // 由命令行传入文件或 --demo 时直接进入播放页；否则保持欢迎页
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

  private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
  };

  std::unique_ptr<MainWindow> mainWindow_;
};

START_JUCE_APPLICATION(LuminousApplication)