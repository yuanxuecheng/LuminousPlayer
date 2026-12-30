#include <juce_gui_extra/juce_gui_extra.h>

#include "Fonts.h"
#include "MainComponent.h"

#if JUCE_WINDOWS
#include <windows.h>
#include <GL/gl.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// 双显卡笔记本（Optimus / PowerXpress）上，OpenGL 默认走核显；若核显驱动缺失/被禁用，
// 系统只提供 Microsoft 基本显示适配器（OpenGL 1.1）。导出这两个厂商约定的符号，请求
// 系统把 OpenGL 渲染交给独立显卡（NVIDIA / AMD）而非核显。
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace {

struct SystemGlInfo {
  int major = 0;
  int minor = 0;
  juce::String version;
  juce::String renderer;
  juce::String vendor;
  bool contextOk = false;
};

// 在创建主窗口前探测系统 OpenGL（只建一个隐藏窗口的临时 WGL 上下文，不显示任何界面）。
// 某些 Win10 机器缺核显驱动时只有 GDI Generic 1.1.0，无法创建体积渲染器需要的 3.3+ 上下文。
SystemGlInfo probeSystemOpenGL() {
  SystemGlInfo info;
  const wchar_t* kClass = L"LuminousPlayerGLProbe";
  HINSTANCE hInst = GetModuleHandleW(nullptr);
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = hInst;
  wc.lpszClassName = kClass;
  RegisterClassExW(&wc);
  HWND hwnd = CreateWindowExW(0, kClass, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, hInst, nullptr);
  if (!hwnd) return info;
  HDC hdc = GetDC(hwnd);
  if (hdc) {
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    const int pf = ChoosePixelFormat(hdc, &pfd);
    if (pf != 0 && SetPixelFormat(hdc, pf, &pfd)) {
      HGLRC rc = wglCreateContext(hdc);
      if (rc) {
        if (wglMakeCurrent(hdc, rc)) {
          info.contextOk = true;
          if (const auto* v = reinterpret_cast<const char*>(glGetString(GL_VERSION)))
            info.version = juce::String::fromUTF8(v);
          if (const auto* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER)))
            info.renderer = juce::String::fromUTF8(r);
          if (const auto* ven = reinterpret_cast<const char*>(glGetString(GL_VENDOR)))
            info.vendor = juce::String::fromUTF8(ven);
          if (info.version.isNotEmpty()) {
            const auto utf8 = info.version.toRawUTF8();
            std::sscanf(utf8, "%d.%d", &info.major, &info.minor);
          }
          wglMakeCurrent(nullptr, nullptr);
        }
        wglDeleteContext(rc);
      }
    }
    ReleaseDC(hwnd, hdc);
  }
  DestroyWindow(hwnd);
  UnregisterClassW(kClass, hInst);
  return info;
}

bool isSystemGlUsable(const SystemGlInfo& info) {
  return info.contextOk && (info.major > 3 || (info.major == 3 && info.minor >= 3));
}

// 仅当存在 NVIDIA / AMD 独显的 Vulkan 驱动时优先用 Mesa zink（Vulkan）；
// 某些老 Intel 核显驱动的 Vulkan 实现不完整，会让 Mesa zink 在创建上下文时直接崩溃，
// 这类机器以及没有 Vulkan 的机器改用 llvmpipe 软件渲染（慢一些但稳定可用）。
bool hasDiscreteVulkan() {
  HKEY hClass = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                    L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}",
                    0, KEY_READ, &hClass) != ERROR_SUCCESS) return false;
  bool found = false;
  for (DWORD i = 0; !found; ++i) {
    wchar_t sub[64] = {};
    DWORD subLen = 64;
    if (RegEnumKeyExW(hClass, i, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    HKEY hDev = nullptr;
    if (RegOpenKeyExW(hClass, sub, 0, KEY_READ, &hDev) != ERROR_SUCCESS) continue;
    auto readStr = [&](const wchar_t* valueName) {
      wchar_t buf[512] = {};
      DWORD bytes = sizeof(buf) - sizeof(wchar_t);
      DWORD type = 0;
      if (RegQueryValueExW(hDev, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) == ERROR_SUCCESS &&
          (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[bytes / sizeof(wchar_t)] = 0;
        return juce::String(buf);
      }
      return juce::String();
    };
    const auto desc = readStr(L"DriverDesc");
    const auto vk = readStr(L"VulkanDriverName");
    if (vk.isNotEmpty() &&
        (vk.containsIgnoreCase("nv-vk") || vk.containsIgnoreCase("amdvlk") || vk.containsIgnoreCase("amdvk") ||
         vk.containsIgnoreCase("radeon") || desc.containsIgnoreCase("NVIDIA") || desc.containsIgnoreCase("AMD ") ||
         desc.containsIgnoreCase("Radeon"))) {
      found = true;
    }
    RegCloseKey(hDev);
  }
  RegCloseKey(hClass);
  return found;
}

// 若系统 OpenGL < 3.3（或 LP_FORCE_SWGL=1 强制测试），且随包附带 swgl 兜底目录，
// 则用随包 Mesa（优先 zink/Vulkan 走独显，无 Vulkan 时 llvmpipe 软件渲染）重新启动自身。
// swgl 目录里放有 Mesa 的 opengl32.dll / libgallium_wgl.dll 与一份主程序副本，
// Windows 加载器会优先用 exe 同目录的 opengl32.dll，因而该子进程得到 OpenGL 4.x。
bool relaunchWithBundledOpenGL(const juce::String& commandLine, const SystemGlInfo& info, bool forced) {
  const juce::File exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
  const juce::File swDir = exe.getParentDirectory().getChildFile("swgl");
  const juce::File swExe = swDir.getChildFile("Luminous Player.exe");
  if (!swExe.existsAsFile() || !swDir.getChildFile("opengl32.dll").existsAsFile() ||
      !swDir.getChildFile("libgallium_wgl.dll").existsAsFile()) {
    juce::Logger::writeToLog("OpenGL fallback: swgl bundle not found under " + swDir.getFullPathName());
    return false;
  }
  const auto forcedDriver = juce::SystemStats::getEnvironmentVariable("LP_SWGL_FORCE_DRIVER", {});
  const bool useZink = forcedDriver.isNotEmpty() ? forcedDriver.equalsIgnoreCase("zink") : hasDiscreteVulkan();
  const juce::String driver = useZink ? "zink" : "llvmpipe";
  _putenv_s("GALLIUM_DRIVER", driver.toRawUTF8());
  _putenv_s("LP_SWGL_ACTIVE", "1");
  _putenv_s("LP_SWGL_DRIVER", driver.toRawUTF8());
  const juce::File appRoot = swDir.getParentDirectory();
  const juce::File ffmpeg = appRoot.getChildFile("ffmpeg.exe");
  const juce::File ffprobe = appRoot.getChildFile("ffprobe.exe");
  if (ffmpeg.existsAsFile()) _putenv_s("LP_FFMPEG", ffmpeg.getFullPathName().toRawUTF8());
  if (ffprobe.existsAsFile()) _putenv_s("LP_FFPROBE", ffprobe.getFullPathName().toRawUTF8());

  juce::String fullCmd = "\"" + swExe.getFullPathName() + "\"";
  const juce::String extra = commandLine.trim();
  if (extra.isNotEmpty()) fullCmd += " " + extra;
  std::wstring wcmd(fullCmd.toWideCharPointer());
  std::vector<wchar_t> cmdBuf(wcmd.begin(), wcmd.end());
  cmdBuf.push_back(0);

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  const juce::String wd = swDir.getParentDirectory().getFullPathName();
  const BOOL ok = CreateProcessW(swExe.getFullPathName().toWideCharPointer(), cmdBuf.data(), nullptr, nullptr,
                                 FALSE, 0, nullptr, wd.toWideCharPointer(), &si, &pi);
  if (!ok) {
    const auto err = (int)GetLastError();
    juce::Logger::writeToLog("OpenGL fallback: failed to launch swgl child (err=" + juce::String(err) + ")");
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  juce::Logger::writeToLog(
      juce::String("OpenGL fallback: ") + (forced ? "forced by LP_FORCE_SWGL" : "system OpenGL < 3.3") +
      " (" + (info.version.isNotEmpty() ? info.version : juce::String("unavailable")) + " | " +
      (info.renderer.isNotEmpty() ? info.renderer : juce::String("unknown")) + "), relaunching bundled Mesa " +
      driver + " from " + swDir.getFullPathName());
  return true;
}

}  // namespace
#endif

class LuminousApplication final : public juce::JUCEApplication {
public:
  const juce::String getApplicationName() override { return "Luminous Player"; }
  const juce::String getApplicationVersion() override { return "0.2.3"; }
  bool moreThanOneInstanceAllowed() override { return true; }

  void initialise(const juce::String& commandLine) override {
    // 日志：%TEMP%/luminous-player.log（可用 LP_LOG_FILE 显式指定，便于 CI/排障收集）
    auto logFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("luminous-player.log");
    const auto customLog = juce::SystemStats::getEnvironmentVariable("LP_LOG_FILE", {});
    if (customLog.isNotEmpty()) logFile = juce::File(customLog);
    logger_ = std::make_unique<juce::FileLogger>(logFile, "Luminous Player", 1 << 20);
    juce::Logger::setCurrentLogger(logger_.get());
    juce::Logger::writeToLog("=== start ===");
#if JUCE_WINDOWS
    // 开机先探测系统 OpenGL 版本。若显卡只有 OpenGL 1.1（如缺核显驱动的 Win10），
    // 自动切换到随包 Mesa 兜底后再创建主窗口，用户无需装驱动也能看到体积多球。
    if (juce::SystemStats::getEnvironmentVariable("LP_SWGL_ACTIVE", {}).isEmpty() &&
        juce::SystemStats::getEnvironmentVariable("LP_DISABLE_SWGL", {}).isEmpty()) {
      const auto gl = probeSystemOpenGL();
      juce::Logger::writeToLog(
          "OpenGL system: " + (gl.version.isNotEmpty() ? gl.version : juce::String("unavailable")) + " | " +
          (gl.renderer.isNotEmpty() ? gl.renderer : juce::String("unknown")) + " | " +
          (gl.vendor.isNotEmpty() ? gl.vendor : juce::String("unknown")));
      const bool forced = juce::SystemStats::getEnvironmentVariable("LP_FORCE_SWGL", {}).isNotEmpty();
      if (!isSystemGlUsable(gl) || forced) {
        if (relaunchWithBundledOpenGL(commandLine, gl, forced)) {
          setApplicationReturnValue(0);
          quit();
          return;
        }
      }
    } else if (juce::SystemStats::getEnvironmentVariable("LP_SWGL_ACTIVE", {}).isNotEmpty()) {
      juce::Logger::writeToLog("OpenGL fallback active: bundled Mesa driver=" +
                               juce::SystemStats::getEnvironmentVariable("LP_SWGL_DRIVER", "auto"));
    }
#endif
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