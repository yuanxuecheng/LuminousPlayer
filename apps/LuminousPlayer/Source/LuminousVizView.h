#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_opengl/juce_opengl.h>

#include "PlayerEngine.h"

#include "FeatureMapper.h"
#include "VolumeParams.h"
#include "VolumeRenderer.h"
#include "VizHistoryModel.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct VideoFrameMailbox;

// M21：声波池用的逐扬声器电平历史样本（实现见 VizHistoryModel.h，GL 线程独占）
using VizSpeakerHistoryEntry = lp::ui::VizHistoryEntry;

// 声场分析视图的每帧真实数据快照（GL 线程填充，交给叠加层 2D 仪表盘绘制）。
// 所有数值均来自 AudioVisualData / ISA 电平 / 扬声器布局，不含程序化装饰数据。
struct VizAnalysisModel {
  bool valid = false;
  bool playing = false;
  std::array<int, 12> slotPresent{};              // 该 ISA 槽在当前布局中是否有对应扬声器
  std::array<float, 12> slotEnergy{};             // 0..1（-60..0 dBFS 口径；LFE 用独立低频电平）
  std::array<float, 12> slotFreq{};               // 0..1，40 Hz–16 kHz 对数轴谱质心
  std::array<luminous::render::GlVec3, 12> slotPos{}; // GL 空间：x 右 / y 上 / z 前
  std::array<float, 31> subBandEnergy{};          // 31 子带 0..1
  std::array<float, 31> subBandHz{};
  int subBandCount = 31;
  float fullEnergy = 0.0f;                        // 整体 RMS 能量 0..1
  float diffusion = 0.0f;                         // 扩散度 0..1
  float correlation = 0.0f;                       // 相关系数 -1..1
  float freq = 0.5f;                              // 谱质心归一值 0..1
  float posX = 0.0f, posY = 0.0f, posZ = 0.0f;    // 能量重心，核心坐标（米）：右 / 前 / 上
  float vecX = 0.0f, vecY = 0.0f, vecZ = 0.0f;    // 整体定位向量方向（核心坐标：右 / 前 / 上）
  float vecMag = 0.0f;                            // |rE| 0..1
  // DD+JOC 源侧声床/对象电平与 OAMD 位置（LP-JOC 解码器逐 AU 计算；非 LP-JOC 时 false）
  bool jocLpJoc = false;          // 当前解码链路为 LP-JOC（即使尚未播放出首帧也按源电平面板呈现）
  bool jocSourceValid = false;    // 已收到有效边车电平帧
  std::vector<lp::JocSourceMeterRow> jocRows;
  // 声场分析页电平跟随主窗 12 通道电平表的 attack/hold/release 动态：
  // 下列 hold 字段为峰值保持（dBFS 归一后 0..1；jocHoldDb 对齐 jocRows 的 dBFS 值）。
  std::array<float, 12> slotHoldEnergy{};
  std::array<float, 31> subBandHoldEnergy{};
  std::vector<float> jocHoldDb;
};

// Luminous 体积渲染视图 —— 直接复用原有 Luminous 项目反复调试过的成型方案：
//   AudioAnalyzer（core，31 子带 / rE / 扩散度 / NCC）→ FeatureMapper → VolumeRenderer
//   （GL 3.3 core，RGBA16F HDR，volume.frag 112 步光线步进 + ACES 色调映射）
// 画面：光核、信号驱动球簇、房间盒、3D 扬声器箱体、喷射物（粒子束 / 波形体）、LFE 低频光池。
//
// 线程：
//   分析线程（Session PCM 抽头）→ PlayerEngine::vizLatest()（三缓冲）
//   GL 线程（juce::OpenGLContext 独立线程）→ 每帧取一帧分析结果做球簇平滑并渲染
//   消息线程（MainComponent）→ setLayout()（带锁写静态参数）
class LuminousVizView final : public juce::Component,
                              private juce::OpenGLRenderer,
                              private juce::Timer {
public:
  explicit LuminousVizView(PlayerEngine& engine, bool softwareAnalysisOnly = false);
  ~LuminousVizView() override;
  bool isSoftwareAnalysisOnly() const noexcept { return softwareOnly_; }
  void setSpaceKeyHandler(std::function<void()> handler) { onSpaceKey_ = std::move(handler); }

  // 设置扬声器布局（消息线程；必须与 PlayerEngine 喂给分析器的布局一致）
  void setLayout(const luminous::SpeakerLayout& layout);
  void setJetStyle(luminous::render::JetStyle style);
  // M21：可视化风格（音量多球 / 声波池 / 金丝声弦 / 声幕极光），消息线程写、GL 线程读。
  void setVizStyle(luminous::render::VizStyle style) noexcept {
    if (softwareOnly_) return;
    vizStyle_.store(static_cast<int>(style), std::memory_order_relaxed);
  }
  void resetCamera();

  // M20：前墙视频画面。mailbox 由 VideoPreview 解码线程发布最新帧、这里在 GL 线程上传为纹理；
  // 关闭后前墙回到原来的 FRONT 字样样式（不显示视频）。
  void setVideoMailbox(std::shared_ptr<VideoFrameMailbox> mailbox);
  void setVideoWallEnabled(bool enabled) noexcept {
    videoWallEnabled_.store(enabled, std::memory_order_relaxed);
  }

  // 叠加层绘制回调（消息线程设置，GL 线程每帧取快照）。
  // 用途：Windows 上 JUCE OpenGLContext 是独立原生子窗口，会盖住普通 JUCE 兄弟组件，
  // 因此 A03 演示模式的时间码/标题必须作为纹理合成进 GL 帧（而不是放在子组件里）。
  // 回调拿到的是逻辑像素坐标系，尺寸与组件 getWidth()/getHeight() 一致。
  using OverlayPainter = std::function<void(juce::Graphics&, int width, int height, const VizAnalysisModel* analysis)>;
  void setOverlayPainter(OverlayPainter painter);
  // 通知 GL 线程下一帧重建叠加纹理（消息线程可调；例如进入/退出演示模式后）
  void invalidateOverlay() noexcept { overlayDirty_.store(true, std::memory_order_relaxed); }
  // 仅在 A03 演示模式开启叠加层；普通播放时 GL 线程完全不建图/传纹理（避免 15 Hz 全屏 CPU 开销）
  void setOverlayEnabled(bool enabled) noexcept { overlayEnabled_.store(enabled, std::memory_order_relaxed); }
  // 叠加层是否含逐帧变化内容（演示时间码 / 声场分析仪表盘）。独立窗静态 chrome 只需脏标记触发重建，
  // 避免 GL 线程 15–30 Hz 空转软件绘图层。
  void setOverlayPeriodic(bool periodic) noexcept {
    overlayPeriodic_.store(periodic, std::memory_order_relaxed);
    overlayDirty_.store(true, std::memory_order_relaxed);
  }

  // 独立窗口支持：把同一个 GL 组件从主界面搬到独立 DocumentWindow（或搬回），
  // 先 detach 旧 OpenGLContext 再在新顶层窗口 attach，避免原生 GL 子 HWND 留在旧窗口。
  void detachOpenGL();
  void attachOpenGL();
  // 独立窗口右上角「全屏 / 收回主窗」按钮几何（GL 叠加层绘制与鼠标命中共用同一套坐标）
  static juce::Rectangle<float> detachedFullscreenButtonBounds(float w, float h);
  static juce::Rectangle<float> detachedReattachButtonBounds(float w, float h);
  void setDetachedChromeEnabled(bool enabled, std::function<void()> onToggleFullscreen,
                                std::function<void()> onReattach);
  void setDetachedFullscreen(bool fullscreen) noexcept {
    detachedFullscreen_.store(fullscreen, std::memory_order_relaxed);
    overlayDirty_.store(true, std::memory_order_relaxed);
  }
  bool detachedChromeEnabled() const noexcept { return detachedChromeEnabled_.load(std::memory_order_relaxed); }

  bool glReady() const noexcept { return ready_.load(); }
  // 首帧真正完成 render() 后置 true（比 glReady 更严格：确保静态房间已可见再允许同步起播）
  bool hasRenderedFrame() const noexcept { return frameRendered_.load(); }
  juce::String lastGlError() const;

  // Component
  void paint(juce::Graphics& g) override;
  bool keyPressed(const juce::KeyPress& key) override;
  void mouseMove(const juce::MouseEvent& e) override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
  void mouseDoubleClick(const juce::MouseEvent& e) override;

private:
  // Timer：体积渲染按最小帧间隔限帧（JOC 实时约 15 fps / 其它约 30 fps；原 60 Hz 连续重绘在核显机器上会抢占 JOC 实时解码）
  void timerCallback() override;

  // OpenGLRenderer
  void newOpenGLContextCreated() override;
  void renderOpenGL() override;
  void openGLContextClosing() override;

  void saveSnapshot(int width, int height);
  void paintSoftwareAnalysis(juce::Graphics& g);
  void updateAnalysisModel(bool playing, const luminous::AudioVisualData& frame,
                           const luminous::render::VolumeParams& params,
                           const std::array<int, luminous::render::kMaxSpeakers>& speakerSlots);
  void applyCameraFromEnvironment();
  void applyEnvOverrides();

  // GL 叠加层（仅在 GL 线程调用）
  void initOverlayGl();
  void releaseOverlayGl();
  void renderOverlayGl(int pixelWidth, int pixelHeight);

  // M20 前墙视频纹理（仅在 GL 线程调用）
  void releaseVideoGl();
  void updateVideoTexture(const std::shared_ptr<VideoFrameMailbox>& mailbox);

  PlayerEngine& engine_;
  bool softwareOnly_ = false; // true：纯 2D 声场分析视图（主窗在多球独立后使用，不创建 OpenGL 上下文）
  std::function<void()> onSpaceKey_;
  juce::OpenGLContext context_;
  bool contextAttached_ = false;
  luminous::render::VolumeRenderer renderer_;

  mutable juce::CriticalSection paramsLock_;
  luminous::render::VolumeParams baseParams_;  // 扬声器 / 曝光 / 喷射方式等静态字段
  std::array<int, luminous::render::kMaxSpeakers> speakerIsaSlot_{}; // 扬声器 → ISA 12 槽位
  luminous::render::VisualGains gains_;        // 默认全 1.0（完全采用分析结果）
  juce::String layoutName_;
  OverlayPainter overlayPainter_;              // 受 paramsLock_ 保护

  // GL 叠加层资源（GL 线程独占；用 unsigned int 避免头文件依赖 GL）
  unsigned int overlayProgram_ = 0;
  unsigned int overlayVao_ = 0;
  unsigned int overlayTex_ = 0;
  int overlayTexW_ = 0;
  int overlayTexH_ = 0;
  double overlayFrameStampMs_ = -1.0;
  // GL 线程独占：复用叠加层软件画布与 RGBA 缓冲，避免 30 fps 下每帧分配 1.7 MB 图像/向量
  juce::Image overlayImage_;
  std::vector<juce::uint8> overlayRgba_;
  std::atomic<bool> overlayDirty_{true};
  std::atomic<bool> overlayEnabled_{false};
  std::atomic<bool> overlayPeriodic_{false};

  // 独立窗口 chrome（GL 叠加层按钮）：消息线程写，GL/鼠标线程读
  std::atomic<bool> detachedChromeEnabled_{false};
  std::atomic<bool> detachedFullscreen_{false};
  std::function<void()> onDetachedFullscreen_;
  std::function<void()> onDetachedReattach_;

  // GL 线程独占：球簇逐帧平滑（渲染时钟驱动）
  luminous::render::BeadSmoother smoother_;

  // M21：可视化风格（0 体积多球 / 1 声场分析），消息线程写、GL 线程读。
  std::atomic<int> vizStyle_{0};
  std::vector<VizSpeakerHistoryEntry> speakerHistoryEntries_;
  VizAnalysisModel analysisModel_; // GL 线程独占，与 renderOverlayGl 同线程读取
  // 声场分析电平/RTA 的 attack/hold/release 平滑状态（GL 线程独占）
  struct AnalysisDynamicsState {
    bool primed = false;
    double lastMs = 0.0;
    std::array<float, 12> slotDb{};
    std::array<float, 12> slotHoldDb{};
    std::array<float, 31> subDb{};
    std::array<float, 31> subHoldDb{};
    std::vector<float> jocDb;
    std::vector<float> jocHoldDb;
    std::vector<unsigned long long> jocKeys;
  };
  AnalysisDynamicsState analysisDyn_;

  // M20：前墙视频（mailbox 受 paramsLock_ 保护；纹理资源仅 GL 线程访问）
  std::shared_ptr<VideoFrameMailbox> videoMailbox_;
  std::atomic<bool> videoWallEnabled_{true};
  unsigned int videoTexture_ = 0;
  int videoTexW_ = 0;
  int videoTexH_ = 0;
  std::uint64_t videoSeenSeq_ = 0;
  bool videoWallActive_ = false;
  std::vector<std::uint8_t> videoScratch_;

  // 相机（消息线程写，GL 线程读）
  std::atomic<float> cameraYaw_{0.0f};
  std::atomic<float> cameraPitch_{0.0364f};   // asin(0.2 / 5.5036)，与原 Luminous 默认机位一致
  std::atomic<float> cameraDistance_{5.5036f};
  bool dragging_ = false;
  juce::Point<int> dragStart_;
  float dragStartYaw_ = 0.0f;
  float dragStartPitch_ = 0.0f;

  // 状态
  std::atomic<bool> ready_{false};
  std::atomic<bool> frameRendered_{false};
  mutable juce::CriticalSection errLock_;
  juce::String lastError_;
  double startSeconds_ = 0.0;
  double lastRenderStartMs_ = -1.0;
  double lastTriggerMs_ = -1.0;   // 仅消息线程：限制 context_.triggerRepaint() 频率
  int diagRenderLogged_ = 0;      // 临时诊断：attach 后前几帧日志
  float renderScaleOverride_ = 0.0f; // LP_VIZ_RENDER_SCALE 诊断覆盖；<=0 用自动策略

  // 回归截图（GL 帧缓冲直接导出，避免远程桌面 / 虚拟显示驱动下 PrintWindow 截到空白）
  juce::String snapshotPath_;
  double snapshotDelaySeconds_ = 2.0;
  bool snapshotTaken_ = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LuminousVizView)
};