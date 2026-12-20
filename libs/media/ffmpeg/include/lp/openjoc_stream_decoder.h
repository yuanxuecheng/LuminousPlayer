#pragma once
// M19：OpenJOC 0.22.x 框架无关 C ABI（openjoc.h）流式实时 JOC 解码器。
//
// 与旧 OpenJocCliDecoder 的整段离线渲染（openjoc render-joc → 缓存 WAV）不同：
//   ffmpeg 只做容器解复用（-c:a copy 抽 E-AC-3 裸流，不重新编码）
//     → 本类按 E-AC-3 同步字切出完整访问单元（AU）
//     → openjoc_stream_decoder_send_chunk / receive_frame 实时解码 + 渲染
//     → 按 OpenJOC 公布的通道语义标签重排成 ic::LayoutTarget 规范顺序。
// 首帧通常在开始喂数据后几十毫秒内产出，因此「打开文件后立刻可播放」，不再等待整段预渲染。
//
// 设计约束：
//  - 渲染核心仍是 OpenJOC 的兼容/相位重建渲染器（5.X + Phase）——OpenJOC 对
//    未携带受支持 OAMD 对象绑定的素材本就使用兼容渲染；本类不夸大也不伪造对象渲染。
//  - 某些真实 Dolby 流（如官方 OTT Kit ChID_voices）首个 AU 带 reserved OAMD 元数据，
//    0.22.1 会返回 DECODE_ERROR；本类与旧 CLI 一致的策略是 reset() 后跳过该 AU 继续，
//    每个跳过的 AU 约损失 32 ms，并在诊断里如实记录。
//  - seek 使用 ffmpeg 输入端精确跳转（-ss 预卷 0.5 s）+ 丢弃预卷采样；定位精度
//    约 ±1 个 E-AC-3 访问单元（32 ms），与旧解码器同一量级。
//  - 未找到/未编译 OpenJOC C ABI 时 supported() 为 false，open() 返回明确错误；
//    PlayerEngine 会降级为 FFmpeg 声道床解码（仍然立即可播）。
//  - 未来 macOS 版使用同一 C ABI 动态库，仅需在 CMake 中找到对应 dylib 并随应用包部署。

#include "ic/probe.h"
#include "lp/openjoc_cli_decoder.h" // 复用 OpenJocDiagnostics（共享诊断结构）

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace lp {

class OpenJocStreamDecoder final : public ic::IDecoder {
public:
  explicit OpenJocStreamDecoder(std::string ffmpegExe = {});
  ~OpenJocStreamDecoder() override;
  OpenJocStreamDecoder(const OpenJocStreamDecoder&) = delete;
  OpenJocStreamDecoder& operator=(const OpenJocStreamDecoder&) = delete;

  /// 编译期是否带 OpenJOC C ABI（LP_HAVE_OPENJOC_CAPI）。
  static bool supported() noexcept;

  bool open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) override;
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t ptsUs) override;
  double durationSec() const override { return durationSec_; }
  int sampleRate() const override { return sampleRate_; }

  std::string lastError() const override { return err_; }
  void cancel() override { cancel_.store(true, std::memory_order_release); }

  std::shared_ptr<OpenJocDiagnostics> diagnostics() const { return diag_; }
  /// 当前布局/输出信息（诊断与测试用）：布局名、采样率、通道数。
  std::string outputLayoutName() const { return layout_.name; }
  int skippedAccessUnits() const { return skipped_.load(std::memory_order_relaxed); }
  int emittedFrames() const { return emittedFrames_.load(std::memory_order_relaxed); }

  struct State;

private:
  std::shared_ptr<State> st_;
  std::shared_ptr<OpenJocDiagnostics> diag_;
  ic::LayoutTarget layout_;
  int sampleRate_ = 48000;
  double durationSec_ = 0.0;
  std::string err_;
  std::atomic<bool> cancel_{false};
  std::atomic<int> skipped_{0};
  std::atomic<int> emittedFrames_{0};
};

} // namespace lp