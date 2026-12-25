#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "Theme.h"

using namespace lp::theme;

#include "PlayerEngine.h"
#include "lp/project_file.h"
#include <ic/types.h>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class LuminousVizView;
struct VizAnalysisModel;
class VideoPreview;
class VideoCacheBuilder;
class DetachedVideoWindow;
class DetachedVizWindow;

// Luminous Player 主界面：A01 欢迎/空状态 + A02 播放中主界面（v1.2 黑金）
// M2 起：真实文件播放（FfprobeCliProbe → FfmpegCliDecoder → ic::Session → JuceAudioOutput），
// 界面指标（LUFS / 12 通道电平 / 扩散度 / 球体射线）来自 ImmersiveCore ISA 的真实 MeterFrame。
class MainComponent final : public juce::Component,
                            private juce::Timer,
                            public juce::FileDragAndDropTarget {
public:
  explicit MainComponent(juce::String openFilePath = {}, bool demo = false,
                         bool classicViz = false, bool presentation = false, bool engineering = false);
  ~MainComponent() override;

  void paint(juce::Graphics& g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  bool keyPressed(const juce::KeyPress& key) override;
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

  // A03 演示全屏（供 Main.cpp / 快捷键 / ⛶ 图标调用）
  void enterPresentation();
  void exitPresentation();
  void togglePresentation();
  bool isPresenting() const noexcept { return presentation_; }

  bool isInterestedInFileDrag(const juce::StringArray& files) override;
  void filesDropped(const juce::StringArray& files, int x, int y) override;
  void fileDragEnter(const juce::StringArray&, int, int) override;
  void fileDragExit(const juce::StringArray&) override;

private:
  enum class View { Welcome, Player };
  class MainAccessibilityHandler;

  // A03 覆盖层（经典视图路径）：透明子组件，浮在 JUCE 自绘背景之上。
  // 注意：体积渲染（OpenGL 子窗口）路径不能靠它——GL 是原生子 HWND 会盖住兄弟组件，
  // 那条路径由 paintPresentationOverlayTo 经 LuminousVizView::setOverlayPainter 合成进 GL 帧。
  class PresentationOverlay final : public juce::Component {
  public:
    explicit PresentationOverlay(MainComponent& owner);
    void paint(juce::Graphics& g) override;
  private:
    MainComponent& owner_;
  };

  void timerCallback() override;
  void layoutFor(int w, int h);
  void paintWelcome(juce::Graphics& g);
  void paintPlayer(juce::Graphics& g);
  void paintPresentationBackground(juce::Graphics& g);
  void paintPresentationOverlay(juce::Graphics& g);
  // 与具体画布尺寸解耦的覆盖层绘制（GL 纹理、经典视图 overlay 组件共用）
  void paintPresentationOverlayTo(juce::Graphics& g, float w, float h);
  // M23 声场分析仪表盘（2D 叠加层绘制在 GL 帧上）：声道能量 / 31 子带 / 位置分布 / 整体定位
  void paintVizAnalysisOverlay(juce::Graphics& g, int w, int h, const VizAnalysisModel* am);
  void updatePresentationOverlayMode();
  void paintSphere(juce::Graphics& g, juce::Rectangle<float> area);
  // ---- A07 工程模式·分析（PRD §7.5 / §7.9：Cmd/Ctrl+Shift+E 切换）----
  void toggleEngineering();
  void exitEngineering();
  void paintEngineering(juce::Graphics& g);
  void paintChannelMap(juce::Graphics& g);
  void handleEngineeringClick(juce::Point<int> p);
  void exportChannelMapCsv();
  // M8 首次引导（PRD §6.13 / §7.8 流程 3）：从哪出声音 → 逐只试音 → 完成
  void openOnboarding();
  void setOnboardStep(int step);
  void finishOnboarding();
  void skipOnboarding();
  void paintOnboardDialog(juce::Graphics& g);
  void handleOnboardClick(juce::Point<int> p);
  // 设置对话框：解码引擎 / 输出扬声器布局 / 输出矩阵
  void openEngineDialog();
  void closeEngineDialog();
  void selectEngineTab(int tab);
  void prepareLayoutTab();
  void leaveLayoutTab();
  void paintEngineDialog(juce::Graphics& g);
  void paintEngineLayoutTab(juce::Graphics& g);
  void handleEngineDialogClick(juce::Point<int> p);
  bool handleLayoutTabClick(juce::Point<int> p);
  bool handleMatrixTabClick(juce::Point<int> p);
  void beginDownmixAttenuationEdit(int row, const std::string& channel);
  void commitDownmixEdit(bool apply);
  juce::String platformEngineNote() const;
  juce::String actualJocSummary(const PlayerSnapshot& s) const;
  // 输出扬声器布局页签（设备切换 + 房间布局 + 逐只试音 + 延迟校准）
  void refreshRoomSpeakerState();
  void startRoomToneQueue(bool allSpeakers);
  bool beginRoomToneSlot(int slot);
  void stopRoomTone();
  // M13 输出设备选择：设备下拉菜单（A05 与首次引导共用）
  void refreshOutputDevices(bool rescan);
  void chooseOutputDevice(const std::string& uid);
  bool handleOutputDeviceMenuClick(juce::Point<int> p);
  void paintOutputDeviceMenu(juce::Graphics& g, juce::Rectangle<int> anchor, float fs, float sx, float sy);
  // M16 A05 声学回环延迟校准：回环输入设备下拉 + 开始/取消校准 + 结果展示
  void refreshInputDevices();
  void chooseInputDevice(const std::string& name);
  bool handleInputDeviceMenuClick(juce::Point<int> p);
  void paintInputDeviceMenu(juce::Graphics& g, float fs, float sx, float sy);
  void startOrCancelLoopbackCalibration();
  // M8 无障碍：Tab 焦点环（1.5px 金 + 3px 15% 金光）、键盘激活与 VoiceOver 文字摘要
  struct FocusTarget {
    juce::Rectangle<int> rect;
    juce::String label;
    std::function<void()> activate;
  };
  std::vector<FocusTarget> collectFocusTargets();
  void paintFocusRing(juce::Graphics& g);
  bool moveKeyboardFocus(bool backwards);
  bool activateFocusedTarget();
  void announceFocusTarget();
  juce::String buildSpatialSummary(const PlayerSnapshot& s) const;
  juce::String accessibleTitle();
  juce::String accessibleDescription();
  juce::String channelMeterAccessibleSummary() const;
  void showPlayerToast(const juce::String& text);
  struct EngCheck {
    bool warn = false;
    juce::String text;
    juce::String ts;
  };
  std::vector<EngCheck> computeEngineeringChecks(const ic::MeterFrame& m, const PlayerSnapshot& s) const;
  // 隐藏诊断导出（A07 内 Ctrl/Cmd+Alt+Shift+D）：只导出解析/解码/渲染日志与探针/引擎信息；
  // 不再提供面向用户的响度/指标报告按钮（PRD §16.5 报告导出归 owlocus）。
  void exportDiagnosticReport();
  // M14 诊断：本地按天滚动日志（保留 7 天，不上传）与一键诊断 zip（隐藏调试快捷键）
  juce::File logsDirectory() const;
  void appendLog(const juce::String& module, const juce::String& event);
  juce::File exportDiagnosticZip();
  juce::File reportDirectory() const;
  // M9 工程文件（PRD §6.11 .lumenproj）：打开/保存/另存 + 媒体 XXH64 校验 + 标记（Marker）
  bool loadProjectFile(const juce::File& projectFile);
  void saveProject(bool saveAs);
  bool saveProjectToFile(const juce::File& projectFile);
  void openMarkerDialog();
  void closeMarkerDialog();
  void confirmMarkerDialog();
  void paintMarkerDialog(juce::Graphics& g);
  void handleMarkerDialogClick(juce::Point<int> p);
  void loadFile(const juce::File& f);
  void loadDemo();
  void openChooser();
  void goWelcome();
  // 播放闸门：打开后等待音画资源就绪；准备期慢暗闪且不可起播，就绪后恢复金色
  void requestTogglePlay();
  bool isAwaitingPlayReady() const { return awaitingPlayReady_; }
  juce::String prepHintText() const;
  void resetPlaybackPreparation();
  // A01 最近播放：本地 JSON 持久化（最多 3 条，只保留真实存在文件）
  struct RecentEntry {
    juce::String path;
    juce::String name;
    juce::String meta;
    double durationSec = 0.0;
    juce::int64 lastOpenedMs = 0;
  };
  juce::File recentStoreFile() const;
  void loadRecent();
  void saveRecent() const;
  void rememberRecentFile(const juce::File& f, const PlayerSnapshot& s);
  // 设置持久化：目标房间布局（A05 应用后记住，下次启动沿用）
  juce::File settingsStoreFile() const;
  void loadSettings();
  void saveSettings() const;
  void toggleVizMode();
  // OpenGL 不可用（如 Windows 基本显示适配器只有 OpenGL 1.1）时自动退回经典金球软件绘制，
  // 并锁定视图切换，避免再次挂载 GL 触发驱动/空函数指针崩溃。
  void activateClassicVizFallback(const juce::String& reason);
  void toggleVideoWall();
  // 独立窗口：视频播放 / 可视化多球（可拖到任意扩展屏并全屏）
  void toggleVideoDetachedWindow();
  void openVideoDetachedWindow();
  void closeVideoDetachedWindow();
  void toggleVizDetachedWindow();
  void openVizDetachedWindow();
  void reattachVizToMain();
  void removeVizFromDetachedWindow(bool reattachToMain);
  void toggleVizDetachedFullscreen();
  void setMainVizVisible(bool shouldShow);
  void paintDetachedVizChrome(juce::Graphics& g, int w, int h);
  // 主窗声场分析（多球独立后的软件绘制路径）：静态层/数值层缓存 + 每帧只画光条与光点，
  // 避免 22 行对象电平 + 31 子带 RTA + 声像图的成百上千字形在 UI 线程 30 Hz 软件重排（实测 ~60 ms/帧）。
  void paintVizAnalysisOverlayFast(juce::Graphics& g, int w, int h, const VizAnalysisModel* am);
  void buildAnalysisStaticLayer(int w, int h, const VizAnalysisModel& m, bool sourceMode,
                                std::vector<const lp::JocSourceMeterRow*>& bedRows,
                                std::vector<const lp::JocSourceMeterRow*>& objRows);
  bool canDetachViz() const { return volumeViz_ && vizStyle_ == 0; }
  bool hasVideoVisual() const { return videoFrame_.isValid() || videoWin_ != nullptr; }
  void syncVizLayout();
  void seekBy(double deltaSec);
  // A02 主音量/静音（滑杆、静音按钮、上下方向键；持久化到 settings.json）
  void setPlayerVolume(float volume, bool unmuteIfRaised, bool persist);
  void adjustPlayerVolume(float delta);
  void togglePlayerMute(bool persist);
  void applyVolumeFromSliderX(int x);
  bool isVolumeSliderFocused();
  juce::String volumeStatusText() const;
  void updatePresentationCursor();

  PlayerEngine engine_;
  View view_ = View::Welcome;
  // 中区可视化：默认「体积渲染」（复用原 Luminous 的 AudioAnalyzer + VolumeRenderer 成型方案），
  // 可切换回 M2 的「经典金球」（2D 射线视图，见 paintSphere）——两套共用同一个真实引擎数据源
  std::unique_ptr<LuminousVizView> viz_;
  // 可视化多球独立到副窗后，主窗原位置自动切换为「声场分析」：纯 2D 软件绘制视图，
  // 不创建第二个 OpenGL 上下文，避免双 GL 窗口在 2 核/核显机器上互相抢资源导致分析滞后。
  std::unique_ptr<LuminousVizView> analysisView_;
  juce::Image analysisStatic_;   // 静态背景/面板/固定标签（UI 线程独占）
  juce::Image analysisValues_;   // 动态数值文字层，低频刷新（约 3–4 Hz）
  int analysisStaticW_ = 0, analysisStaticH_ = 0;
  juce::uint64 analysisStaticKey_ = 0;
  double analysisValuesMs_ = 0.0;
  bool analysisValuesHadSignal_ = false;
  // M6 视频预览：左栏 232×232 动态封面（以音频主时钟同步，不改变中区可视化布局）
  std::unique_ptr<VideoPreview> videoPreview_;
  std::unique_ptr<VideoCacheBuilder> cacheBuilder_; // 渐进式视频缓存（片头就绪后可继续后台补齐）
    juce::Image videoFrame_;
  uint64_t videoSeq_ = 0;
  std::unique_ptr<PresentationOverlay> overlay_;
  bool volumeViz_ = true;
  // M21：GL 可视化风格（0=体积多球 1=声波池 2=金丝声弦 3=声幕极光）；volumeViz_=false 时为经典金球对照
  int vizStyle_ = 0;
  int savedVizStyle_ = 0;        // settings.json 里已保存的风格（LP_VIZ_STYLE 覆盖启动时保留，避免覆盖写回）
  bool vizStyleEnvOverride_ = false;
  bool videoWall_ = true; // M20：前墙视频投影像素默认开启（仅在有视频画面时出现）
  juce::String vizLayoutKey_;
  // A03 演示全屏状态（隐藏全部控件，仅可视化 + 巨型时间码 + 标题；3 s 无鼠标移动隐藏光标）
  bool presentation_ = false;
  // A07 工程模式：全窗分析面板（需隐藏 GL 子窗口，否则原生子 HWND 会盖住自绘内容）
  bool engineering_ = false;
  juce::String engToast_;
  juce::Rectangle<int> engBackRect_;
  juce::Rectangle<int> gearRect_;
  juce::Rectangle<int> backBtnRect_;
  juce::Rectangle<int> engineTabRects_[3], engineCloseRect_; // 页签：0 解码引擎 / 1 输出扬声器布局 / 2 输出矩阵
  int engineDlgTab_ = 0;
  bool engineDlg_ = false;
  bool layoutTabPrepared_ = false;
  // 输出矩阵页签：Downmix To ST 开关 + 各渲染声道 ST 目标/衰减量编辑
  juce::Rectangle<int> downmixToggleRect_;
  std::array<juce::Rectangle<int>, 12> downmixTargetRects_{};
  std::array<juce::Rectangle<int>, 12> downmixAttenRects_{};
  int downmixRowCount_ = 0;
  juce::TextEditor downmixEditor_;
  juce::String downmixEditChannel_;
  int downmixEditRow_ = -1;
  // 输出扬声器布局页签状态（与首次引导复用 roomChoice_ / 试音队列 / roomSlotRoutable_）
  int roomChoice_ = 4; // 0=2.0 1=5.1 2=7.1 3=5.1.4 4=7.1.4
  // M8 首次引导状态（与 A05 复用 roomChoice_ / 试音队列 / roomSlotRoutable_）
  bool onboardDlg_ = false;
  bool firstRunDone_ = false;
  int onboardStep_ = 0;    // 0 从哪出声音 / 1 逐只试音 / 2 完成
  int onboardChoice_ = 2;  // 0 耳机 2.0 / 1 电视 5.1 / 2 多只音箱 7.1.4
  std::array<juce::Rectangle<int>, 3> onboardOptRect_{};
  juce::Rectangle<int> onboardPrevRect_, onboardNextRect_, onboardSkipRect_, onboardToneStartRect_;
  bool roomSlotRoutable_[12] = {};
  bool roomToneRunning_ = false;
  int roomToneActiveSlot_ = -1;
  double roomToneUntilMs_ = 0.0;
  std::vector<int> roomToneQueue_;
  size_t roomToneQueueIdx_ = 0;
  juce::String roomNotice_;
  juce::String roomStatus_;
  juce::Rectangle<int> roomCardRect_[6], roomSpeakerRect_[12];
  juce::Rectangle<int> roomStartRect_, roomRecalRect_, roomApplyRect_;
  std::vector<ic::AudioDeviceInfo> outputDevices_;
  bool outputDeviceMenuOpen_ = false;
  std::vector<juce::Rectangle<int>> outputDeviceItemRects_;
  juce::Rectangle<int> outputDeviceMenuRect_;
  juce::Rectangle<int> roomDeviceRect_, roomDeviceRefreshRect_, onboardDeviceRect_;
  // M16 A05 声学回环校准
  std::vector<lp::InputDeviceInfo> inputDevices_;
  std::string roomInputName_;
  bool inputDeviceMenuOpen_ = false;
  std::vector<juce::Rectangle<int>> inputDeviceItemRects_;
  juce::Rectangle<int> inputDeviceMenuRect_;
  juce::Rectangle<int> roomInputRect_, roomCalibStartRect_;
  bool roomCalibWaiting_ = false;
  double roomCalibDelayMs_ = -1.0; // 当前界面展示的回环实测值（-1=未校准/无）；成功一次后更新
  double roomCalibCorr_ = 0.0;
  juce::String roomCalibError_;
  // settings.json 持久化的上次成功校准（跨重启保留；失败不覆盖）
  double savedLoopbackDelayMs_ = -1.0;
  double savedLoopbackCorr_ = 0.0;
  juce::String savedLoopbackInput_;
  juce::String startupDeviceNotice_;
  juce::String playerToast_;
  juce::uint32 playerToastUntilMs_ = 0;
  // M9 工程状态：projectPath_ 空 = 未保存为工程；project_ 保存工程模板（名称/相机/分析/校准等）
  juce::String projectPath_;
  lp::Project project_;
  bool hasProject_ = false;
  std::vector<lp::ProjectMarker> projectMarkers_;
  juce::String projectWarning_; // 媒体 hash 不一致等持久提示（状态条金色显示）
  bool markerDlg_ = false;
  double markerTimeSec_ = 0.0;
  juce::TextEditor markerEditor_;
  juce::Rectangle<int> markerEditRect_, markerOkRect_, markerCancelRect_;
  // M11 崩溃恢复（PRD §6.13）：播放中每 5 s 写 recovery.json，下次启动在欢迎页提供继续播放
  juce::File recoveryStoreFile() const;
  void loadRecovery();
  void writeRecovery();
  void clearRecoveryFile();
  void resumeLastPlayback();
  juce::String recoveryPath_, recoveryName_, recoveryProjectPath_;
  double recoveryPosSec_ = 0.0, recoveryDurSec_ = 0.0;
  juce::uint32 lastRecoveryWriteMs_ = 0;
  juce::Rectangle<int> resumeRect_;
  juce::String trackPath_;
  // M10 开源许可页
  bool licenseDlg_ = false;
  juce::Rectangle<int> licenseLinkRect_, licenseCloseRect_;
  void openLicenseDialog();
  void closeLicenseDialog();
  void paintLicenseDialog(juce::Graphics& g);
  juce::Rectangle<int> engTabAnalysisRect_, engTabMapRect_, engMapCsvRect_, engMapBackRect_;
  int engPage_ = 0; // 0 = A07 分析，1 = A08 通道映射
  // GL 线程读：演示模式且处于体积渲染时，由 LuminousVizView 把覆盖层文字合成进 GL 帧
  std::atomic<bool> glOverlayActive_{false};
  std::atomic<bool> analysisOverlayActive_{false};
  // 独立窗口状态
  std::unique_ptr<DetachedVideoWindow> videoWin_;
  std::unique_ptr<DetachedVizWindow> vizWin_;
  bool vizDetached_ = false;
  std::atomic<bool> vizDetachedFullscreen_{false};
  std::atomic<bool> detachedChromeActive_{false};
  // 演示模式文字快照：GL 线程不能裸读消息线程正在改写的 juce::String，统一经锁拷贝
  struct PresentationModel {
    double posSec = 0.0;
    double durSec = 0.0;
    juce::String trackName;
    juce::String trackSub;
    juce::String layoutText;
    juce::String engineLabel;
  };
  mutable juce::CriticalSection presentationModelLock_;
  PresentationModel presentationModel_;
  void publishPresentationModel();
  double lastMouseActivityMs_ = 0.0;
  bool cursorHidden_ = false;
  juce::Point<float> lastMouseScreenPos_;
  bool playing_ = false;
  // 打开文件后不自动起播：并行准备音频头段与视频首帧，全部就绪后由用户按播放键同步启动
  bool awaitingPlayReady_ = false; // 准备中：播放键暗闪并锁定
  bool playReady_ = false;         // 音画均就绪，可同步起播（播放键常态金色）
  bool audioPrepared_ = false;
  bool videoPrepared_ = false;
  bool vizPrepared_ = false;      // 可视化首帧已渲染（静态房间可见后才放行播放键）
  bool vizGlUnsupported_ = false; // 本机 GL 不可用，永久使用经典金球软件回退
  bool videoHeadPending_ = false;
  bool videoPreviewMounted_ = false;
  bool playbackStartedOnce_ = false;
  double videoHeadProgress_ = 0.0;
  double playBufferStartMs_ = 0.0;
  double videoHeadStartMs_ = 0.0;
  int videoHeadLastFrames_ = -1;
  double videoHeadLastAdvanceMs_ = 0.0;
  double videoPreviewStartMs_ = 0.0;
  double lastPulseRepaintMs_ = 0.0;
  double lastMeterRepaintMs_ = 0.0;
  bool dragOver_ = false;
  int focusIdx_ = -1; // 当前 Tab 焦点控件序号（-1 = 不显示焦点环）
  std::array<float, 3> energy_{}; // 平滑后的声场能量重心（M8 文字摘要）
  juce::String spatialSummary_{U8("打开文件后，这里会用一句话描述声场能量方向与扩散度。")};
  double lastA11yNotifyMs_ = 0.0;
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
  juce::String layoutText_{"7.1.4"};
  juce::String engineLabel_{U8("Luminous 自研渲染")};
  // JOC 状态（左栏状态卡，全部来自自研 LP-JOC 诊断）
  juce::String jocMode_;
  juce::String jocMessage_;
  juce::String jocRenderSummary_;
  juce::String jocPrepareStatus_;
  juce::String jocError_;
  juce::String jocRenderMode_;
  double lastUiPaintMs_ = 0.0; // 整窗 repaint 节流，给渲染线程让出 CPU
  bool jocPreparing_ = false;
  bool demo_ = false;

  // 布局（A02 像素级：标准 1440×900 顶栏 72 / 左右栏 272 / 控制条 92 / 状态条 30；
  // 小屏/1280×720 走 compactUi_：顶栏 54 / 左右栏 224–248 / 控制条 68 / 状态条 26，全部控件保持可见）
  bool compactUi_ = false;
  int uiTopH_ = 72;
  int uiSideW_ = 272;
  int uiTransportH_ = 92;
  int uiStatusH_ = 30;
  int uiCoverSize_ = 232;
  int uiLeftPad_ = 20;
  juce::Rectangle<int> topBar_, leftBar_, rightBar_, center_, transport_, statusBar_;
  juce::Rectangle<int> logoRect_, openFileRect_, topCloseRect_, dropZone_, chooseBtn_, playBtn_, backRect_, progressRect_;
  juce::Rectangle<int> ctrlMuteRect_, ctrlVolumeRect_, ctrlVolumePercentRect_;
  float volume_ = 1.0f; // A02 主音量 0..1（线性数字增益；1.0 为单位增益）
  bool muted_ = false;
  bool draggingVolume_ = false;
  std::vector<RecentEntry> recent_;
  std::array<juce::Rectangle<int>, 3> recentRects_{};
  juce::Rectangle<int> vizToggleRect_, videoWallRect_, vizRect_;
  juce::Rectangle<int> vizPopBtnRect_, videoPopBtnRect_;
  juce::Rectangle<int> topFullRect_, ctrlFullRect_;
  std::unique_ptr<juce::FileChooser> chooser_;
};