#include <juce_gui_extra/juce_gui_extra.h>

#include "Fonts.h"
#include "MainComponent.h"

#if JUCE_WINDOWS
// 双显卡笔记本（Optimus / PowerXpress）上，OpenGL 默认走核显；若核显驱动缺失/被禁用，
// 系统只提供 Microsoft 基本显示适配器（OpenGL 1.1）。导出这两个厂商约定的符号，请求
// 系统把 OpenGL 渲染交给独立显卡（NVIDIA / AMD）而非核显。
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

class LuminousApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Luminous Player"; }
  const juce::String getApplicationVersion() override { return "0.2.2"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    // 日志：%TEMP%/luminous-player.log（可用 LP_LOG_FILE 显式指定，便于 CI/排障收集）
    auto logFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("luminous-player.log");
    const auto customLog = juce::SystemStats::getEnvironmentVariable("LP_LOG_FILE", {});
    if (customLog.isNotEmpty()) logFile = juce::File(customLog);
    logger_ = std::make_unique<juce::FileLogger>(logFile, "Luminous Player", 1 << 20);
    juce::Logger::setCurrentLogger(logger_.get());
    juce::Logger::writeToLog("=== start ===");
    // 先加载随应用打包的思源黑/宋与 JetBrains Mono，确保不同电脑排版一致。
    lp::fonts::initialise();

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
      // macOS 原生标题栏不占内容区左右边，标题栏约 28 px；Windows 原生边框 8×2 + 标题栏 31
#if JUCE_MAC
      constexpr int frameSide = 0, titleH = 28;
#else
      constexpr int frameSide = 8, titleH = 31;
#endif
      constexpr int frameW = frameSide * 2; // setBounds 以内容区计
      const int contentW = juce::jlimit(1024, 1440, area.getWidth() - frameW - 4);
      const int contentH = juce::jlimit(600, 900, area.getHeight() - titleH - 4);
      const int outerW = contentW + frameW, outerH = contentH + titleH;
      // setBounds 以内容区左上角定位：跳过左侧边框与标题栏，保证外框完整落在工作区内
      setBounds(area.getX() + (area.getWidth() - outerW) / 2 + frameSide,
                area.getY() + (area.getHeight() - outerH) / 2 + titleH, contentW, contentH);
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