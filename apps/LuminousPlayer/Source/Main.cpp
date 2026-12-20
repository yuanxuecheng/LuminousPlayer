#include <juce_gui_extra/juce_gui_extra.h>

#include "MainComponent.h"

class LuminousApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Luminous Player"; }
  const juce::String getApplicationVersion() override { return "0.1.0"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    // 日志：%TEMP%/luminous-player.log（GL 初始化、shader 热重载、GL 截图导出等）
    logger_ = std::make_unique<juce::FileLogger>(
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("luminous-player.log"),
        "Luminous Player", 1 << 20);
    juce::Logger::setCurrentLogger(logger_.get());
    juce::Logger::writeToLog("=== start ===");

    bool demo = false;
    bool classic = false;
    bool present = false;
    bool engineering = false;
    juce::String openPath;
    // 使用 JUCE 已按系统规则拆分/去引号的参数数组（路径可含空格/中文）
    const auto args = juce::JUCEApplicationBase::getCommandLineParameterArray();
    for (const auto& raw : args) {
      const auto a = raw.unquoted();
      if (a == "--demo") demo = true;
      else if (a == "--classic") classic = true;
      else if (a == "--present") present = true;
      else if (a == "--engineering") engineering = true;
      else if (a.isNotEmpty() && juce::File(a).existsAsFile()) openPath = a;
    }
    mainWindow_ = std::make_unique<MainWindow>(getApplicationName(), openPath, demo, classic, present, engineering);
  }
  void shutdown() override {
    mainWindow_.reset();
    juce::Logger::setCurrentLogger(nullptr);
    logger_.reset();
  }

private:
  class MainWindow final : public juce::DocumentWindow {
  public:
    MainWindow(const juce::String& name, const juce::String& openPath, bool demo, bool classic, bool present,
               bool engineering)
        : DocumentWindow(name, juce::Colour(0xFF0A0806), DocumentWindow::allButtons) {
      setUsingNativeTitleBar(true);
      setContentOwned(new MainComponent(openPath, demo, classic, present, engineering), true);
      setResizable(true, false);
      // 小屏适配：按系统工作区减去窗口边框/标题栏计算内容区，保证 1280×720 下顶栏、控制条、状态条都在屏内
      setResizeLimits(1024, 600, 3840, 2160);
      const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
      const juce::Rectangle<int> area = display ? display->userArea : juce::Rectangle<int>(0, 0, 1440, 900);
      constexpr int frameW = 16, frameH = 39; // 原生边框 8×2 + 标题栏 39（setBounds 以内容区计）
      const int contentW = juce::jlimit(1024, 1440, area.getWidth() - frameW - 4);
      const int contentH = juce::jlimit(600, 900, area.getHeight() - frameH - 4);
      const int outerW = contentW + frameW, outerH = contentH + frameH;
      // setBounds 以内容区左上角定位：加上原生左边框 8 / 标题栏 31，保证外框完整落在工作区内
      setBounds(area.getX() + (area.getWidth() - outerW) / 2 + frameW / 2,
                area.getY() + (area.getHeight() - outerH) / 2 + 31, contentW, contentH);
      setVisible(true);
    }
    // 由命令行传入文件或 --demo 时直接进入播放页；否则保持欢迎页
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

  private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
  };

  std::unique_ptr<juce::FileLogger> logger_;
  std::unique_ptr<MainWindow> mainWindow_;
};

START_JUCE_APPLICATION(LuminousApplication)