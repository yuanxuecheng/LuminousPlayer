#include <juce_gui_extra/juce_gui_extra.h>

#include "MainComponent.h"

class LuminousApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Luminous Player"; }
  const juce::String getApplicationVersion() override { return "0.1.0"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    mainWindow_ = std::make_unique<MainWindow>(getApplicationName(), commandLine.contains("--demo"));
  }
  void shutdown() override { mainWindow_ = nullptr; }

private:
  class MainWindow final : public juce::DocumentWindow {
  public:
    MainWindow(const juce::String& name, bool demo)
        : DocumentWindow(name, juce::Colour(0xFF0A0806), DocumentWindow::allButtons) {
      setUsingNativeTitleBar(true);
      setContentOwned(new MainComponent(demo), true);
      setResizable(true, false);
      setResizeLimits(1200, 760, 3840, 2160);
      centreWithSize(1440, 900); // A01/A02 画板尺寸
      setVisible(true);
    }
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

  private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
  };

  std::unique_ptr<MainWindow> mainWindow_;
};

START_JUCE_APPLICATION(LuminousApplication)