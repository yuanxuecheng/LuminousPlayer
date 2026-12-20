#pragma once
#include "ic/probe.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace lp {

// OpenJOC 实际采用的声像模式与子进程日志（线程安全，供 UI 如实标注与隐藏诊断导出）。
// renderMode: "objects"（OAMD 对象坐标声像）/ "compatibility"（兼容渲染器）/ "unknown"。
struct OpenJocDiagnostics {
  mutable std::mutex m;
  std::string openjocExe;
  std::string ffmpegExe;
  std::string renderMode;
  std::string summary;
  std::string log;
  std::string cachePath;
  bool fromCache = false;
  bool sanitized = false;
  bool realtime = false; // M19：由 OpenJOC C ABI 流式实时解码器产生（不做整段预渲染）
  int skippedAccessUnits = 0;
};

// M3 JOC 对象渲染后端（OpenJOC CLI 子进程，过渡实现；对应 PRD §6.4.1 / M3）。
// 流程：ffmpeg 抽取 E-AC-3 裸流 → openjoc render-joc --layout <target> → 缓存 WAV。
// 说明：
//  - OpenJOC CLI 只能整段渲染到 WAV，因此首次打开 JOC 文件会在后台线程渲染（约几十秒），
//    结果按 输入路径+大小+修改时间+布局 哈希缓存到本地，之后秒开；
//  - 某些真实 Dolby 流（如官方 OTT Kit ChID_voices）首个访问单元带 trim OAMD，
//    OpenJOC 0.22.1 会以 reserved OAMD object size index 拒绝整条流；本类用
//    `openjoc inspect --json` 定位 MALFORMED_OAMD_METADATA 的 AU 并跳过该 AU 后重试
//    （每跳过一个 AU 损失约 32 ms，仅用于此类异常元数据帧，并在状态里如实记录）；
//  - 输出的 WAVEFORMATEXTENSIBLE 通道顺序按 dwChannelMask 位序解码，再重排成
//    ic::LayoutTarget 的规范通道顺序（7.1.4 的 Lb/Rb 与 Ls/Rs 顺序与 WAV 掩码不同）。
class OpenJocCliDecoder final : public ic::IDecoder {
public:
  explicit OpenJocCliDecoder(std::string openjocExe = {}, std::string ffmpegExe = {});
  ~OpenJocCliDecoder() override;
  OpenJocCliDecoder(const OpenJocCliDecoder&) = delete;
  OpenJocCliDecoder& operator=(const OpenJocCliDecoder&) = delete;

  bool open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) override;
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override;
  void seek(int64_t ptsUs) override;
  double durationSec() const override;
  int sampleRate() const override;

  bool isPreparing() const override;
  std::string preparingStatus() const override;
  void cancel() override;

  std::string lastError() const override;
  bool available() const;
  bool wasSanitized() const;
  int skippedAccessUnits() const;
  std::shared_ptr<OpenJocDiagnostics> diagnostics() const { return diag_; }

  static std::string locateOpenJoc();

  struct State;

private:
  std::shared_ptr<State> st_;
  std::shared_ptr<OpenJocDiagnostics> diag_;
};

} // namespace lp