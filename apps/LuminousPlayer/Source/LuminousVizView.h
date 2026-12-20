#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_opengl/juce_opengl.h>

#include "PlayerEngine.h"

#include "FeatureMapper.h"
#include "VolumeParams.h"
#include "VolumeRenderer.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct VideoFrameMailbox;

// M21：声波池用的逐扬声器电平历史样本（GL 线程独占）
struct VizSpeakerHistoryEntry {
  double t = 0.0;
  std::array<float, luminous::render::kMaxSpeakers> level{};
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
  explicit LuminousVizView(PlayerEngine& engine);
  ~LuminousVizView() override;

  // 设置扬声器布局（消息线程；必须与 PlayerEngine 喂给分析器的布局一致）
  void setLayout(const luminous::SpeakerLayout& layout);
  void setJetStyle(luminous::render::JetStyle style);
  // M21：可视化风格（音量多球 / 声波池 / 金丝声弦 / 声幕极光），消息线程写、GL 线程读。
  void setVizStyle(luminous::render::VizStyle style) noexcept {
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
  using OverlayPainter = std::function<void(juce::Graphics&, int width, int height)>;
  void setOverlayPainter(OverlayPainter painter);
  // 通知 GL 线程下一帧重建叠加纹理（消息线程可调；例如进入/退出演示模式后）
  void invalidateOverlay() noexcept { overlayDirty_.store(true, std::memory_order_relaxed); }
  // 仅在 A03 演示模式开启叠加层；普通播放时 GL 线程完全不建图/传纹理（避免 15 Hz 全屏 CPU 开销）
  void setOverlayEnabled(bool enabled) noexcept { overlayEnabled_.store(enabled, std::memory_order_relaxed); }

  bool glReady() const noexcept { return ready_.load(); }
  juce::String lastGlError() const;

  // Component
  void paint(juce::Graphics& g) override;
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
  juce::OpenGLContext context_;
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
  std::atomic<bool> overlayDirty_{true};
  std::atomic<bool> overlayEnabled_{false};

  // GL 线程独占：球簇逐帧平滑（渲染时钟驱动）
  luminous::render::BeadSmoother smoother_;

  // M21：可视化风格 + 声波池用的音频电平历史（GL 线程独占）
  std::atomic<int> vizStyle_{0};
  std::vector<VizSpeakerHistoryEntry> speakerHistoryEntries_;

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
  mutable juce::CriticalSection errLock_;
  juce::String lastError_;
  double startSeconds_ = 0.0;
  double lastRenderStartMs_ = -1.0;

  // 回归截图（GL 帧缓冲直接导出，避免远程桌面 / 虚拟显示驱动下 PrintWindow 截到空白）
  juce::String snapshotPath_;
  double snapshotDelaySeconds_ = 2.0;
  bool snapshotTaken_ = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LuminousVizView)
};