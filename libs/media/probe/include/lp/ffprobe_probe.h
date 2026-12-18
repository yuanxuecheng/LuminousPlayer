#pragma once
#include "ic/probe.h"

#include <string>

namespace lp {

// M01 过渡实现：调用外部 ffprobe（JSON 输出）做探测（PRD §6.1.3 兜底路径）。
// 后续里程碑替换为进程内 FFmpeg avformat 探针，接口不变。
class FfprobeCliProbe final : public ic::IMediaProbe {
public:
  explicit FfprobeCliProbe(std::string ffprobePath = {});
  ic::MediaInfo probe(const std::string& path) override;

  // 查找 ffprobe：环境变量 LP_FFPROBE → 已设置路径 → PATH 中常见位置。找不到返回空串。
  static std::string locateFfprobe();
  const std::string& lastError() const noexcept { return lastError_; }

private:
  std::string ffprobe_;
  std::string lastError_;
};

// 解析 ffprobe -print_format json 的输出文本（独立出来便于单测）
bool parseFfprobeJson(const std::string& jsonText, const std::string& mediaPath, ic::MediaInfo& out,
                      std::string* error = nullptr);

// 按 WAVE 声道掩码表（PRD 附录 C）由通道布局名得到 dwChannelMask；未知返回 0
uint64_t waveMaskFromLayout(const std::string& layoutName);

// 查找 ffmpeg（用于 M1 码流级 JOC 检测：抽取 ≤1 s E-AC-3 裸流）：
// 环境变量 LP_FFMPEG → PATH。找不到返回空串。
std::string locateFfmpeg();

} // namespace lp