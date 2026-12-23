#pragma once
#include "export.h"
#include "layout.h"
#include "media_info.h"

#include <cstdint>
#include <string>

namespace ic {

// M01 媒体探针接口。实现：FfprobeCliProbe（libs/media/probe，M1 过渡）、
// 后续进程内 FFmpeg 探针（M1+）。
class IMediaProbe {
public:
  virtual ~IMediaProbe() = default;
  virtual MediaInfo probe(const std::string& path) = 0;
};

// 解码器抽象（PRD §6.3 的 ic 版）。readFrames 在解码线程（T3）调用。
// 输出：planar float32，通道数 = outputLayout().channelCount()，采样率 = sampleRate()。
class IDecoder {
public:
  virtual ~IDecoder() = default;
  virtual bool open(const MediaInfo& info, const TrackInfo& track, const LayoutTarget& target) = 0;
  // 返回写入的帧数；0 = EOF；<0 = 解码错误
  virtual int readFrames(float* const* planar, int maxFrames) = 0;
  virtual const LayoutTarget& outputLayout() const = 0;
  virtual void seek(int64_t ptsUs) = 0;
  virtual double durationSec() const = 0;
  virtual int sampleRate() const = 0;

  // 可选：后台准备（如 LP-JOC 边渲染边播缓存）状态；默认同步解码器无需实现
  virtual bool isPreparing() const { return false; }
  virtual std::string preparingStatus() const { return {}; }
  virtual std::string lastError() const { return {}; }
  // 销毁/关闭会话时取消尚未完成的异步准备（默认无操作）
  virtual void cancel() {}
};

} // namespace ic