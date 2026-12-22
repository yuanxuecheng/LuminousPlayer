#pragma once
// ic::IDecoder 适配器：把自研 lpjoc::LpJocDecoder 包装为沉浸式内核解码器接口。
//
// 依赖边界（与 libs/lpjoc/CMakeLists.txt 中 LPJOC_BUILD_IC_ADAPTER 段一致）：
//   · 仅头文件依赖 libs/immersive-core/include，不链接 immersive-core 静态库；
//   · 本适配器只引用 ic::IDecoder 虚基类与 MediaInfo / TrackInfo / LayoutTarget / Speaker
//     等 POD 结构，不调用 layout.cpp 中任何非内联符号（indexOf / direction /
//     makeBuiltinLayout），因此不存在未解析的 ic 库符号。
//
// 输出格式（遵循 ic/probe.h 注释约定）：planar float32，通道数 = outputLayout().channelCount()，
// 采样率 = sampleRate()。内核当前渲染 7.1.4（FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR，12 通道）。
//
// 延迟与补偿（QMF 群延迟）：
//   E-AC-3 JOC 的 QMF 分析 + 综合固有往返群延迟为 577 样本（48 kHz 下 12.02 ms），
//   实测全程恒定、无漂移（见 Docs/lpjoc/impl/Night-Progress-Report.md §4.3 / §5.1，
//   及单测 qmf_roundtrip_snr_delay）。内核床/LFE 直通路径已内置 577 样本环形延迟线与对象路径对齐；
//   本适配器对外暴露的 latencySamples() 即该群延迟。
//
// 补偿方案权衡后选择「双轨」：
//   1) 默认（compensate = false）：不丢弃任何样本，由调用方按 latencySamples() 外部对齐
//      （播放器按 QMF 延迟 577 同步，与其他解码通路对齐时使用）。适配器不改动解码器内部行为。
//   2) setLatencyCompensation(true)：open 成功后预热丢弃输出最前 577 个样本，
//      readFrames 返回的 PCM 已与床 PCM 时域对齐；seek 回卷后同样重新预热。
//   两种方式都不修改 LpJocDecoder 内核；是否补偿只影响适配器侧的 lead-in 丢弃。
#include <cstdint>
#include <string>
#include <vector>

#include "lpjoc/lp_joc_decoder.h"
#include "ic/probe.h"

namespace lpjoc {

class LpJocIcDecoder : public ic::IDecoder {
 public:
  // QMF 分析+综合固有往返群延迟（样本，48 kHz 下 12.02 ms），实测恒定。
  static constexpr int kQmfLatencySamples = 577;

  LpJocIcDecoder();
  ~LpJocIcDecoder() override;

  // ---- 扩展配置（不属于 ic::IDecoder；由宿主在 open() 之前注入 ES / 床 PCM）----

  // 注入整段 ES（拷贝持有，保证解码期间指针有效）。
  void setEsData(std::vector<uint8_t> es);
  // 注入床 PCM（planar，channels × frames，拷贝持有）。可为空：载波按静音处理，
  // 仅 LFE 旁路不接通（与 LpJocDecoder::open 的 bed=nullptr 口径一致）。
  void setBedPlanar(const float* const* bed, int channels, int frames);
  // 覆盖采样率（默认 48000；open() 时以 TrackInfo.sampleRate 为准）。
  void setSampleRate(int sampleRate);
  // 便捷入口：读 ES 文件 + 注床 + 走 open() 一步完成；失败返回 false 并填 error。
  bool openFromFile(const std::string& esPath, const float* const* bed, int bedChannels,
                    int bedFrames, int sampleRate, std::string* error);

  // ---- 延迟查询与补偿 ----

  // 恒返回 QMF 群延迟 577 样本（与是否开启内部补偿无关）。
  int latencySamples() const { return kQmfLatencySamples; }
  // 开启后：open / seek 成功即预热丢弃前 577 个输出样本，readFrames 输出已对齐床 PCM；
  // 关闭（默认）：不丢弃，由调用方按 latencySamples() 外部对齐。
  void setLatencyCompensation(bool enabled);

  // ---- ic::IDecoder 接口实现 ----
  bool open(const ic::MediaInfo& info, const ic::TrackInfo& track,
            const ic::LayoutTarget& target) override;
  // 返回写入帧数；0 = EOF；<0 = 解码错误。
  int readFrames(float* const* planar, int maxFrames) override;
  const ic::LayoutTarget& outputLayout() const override;
  // 当前内核整段持有 ES，不支持按 ptsUs 跳转；seek 语义为回到流首并重新预热。
  void seek(int64_t ptsUs) override;
  double durationSec() const override;
  int sampleRate() const override;
  bool isPreparing() const override { return false; }
  std::string lastError() const override { return lastError_; }
  void cancel() override {}

  // 内核诊断（透传，只读）。
  const LpJocDiagnostics& diagnostics() const { return decoder_.diagnostics(); }

 private:
  // 把 ic 布局换算为内核 RenderTarget（注意方位角符号约定见 .cpp 注释），并回填 outputLayout_。
  bool configureTarget(const ic::LayoutTarget& target);
  // 预热丢弃前 kQmfLatencySamples 个输出样本；返回是否完整丢弃。
  bool warmupDiscardLatency();

  LpJocDecoder decoder_;
  ic::LayoutTarget outputLayout_;

  std::vector<uint8_t> es_;
  std::vector<std::vector<float>> bedBuf_;
  std::vector<const float*> bedPtr_;
  int bedChannels_ = 0;
  int bedFrames_ = 0;
  int sampleRate_ = 48000;
  double durationSec_ = 0.0;

  std::string lastError_;
  bool open_ = false;
  bool compensate_ = false;
};

}  // namespace lpjoc
