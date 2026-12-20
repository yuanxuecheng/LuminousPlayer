#pragma once
// 解码用 ffmpeg 子进程输出 232×232 rgb24 rawvideo（默认 30 fps，与 UI 30 Hz 刷新匹配），独立线程按音频位置节流：
//   * 视频超前音频 > 80 ms：等待（停一帧）；
//   * 视频落后音频 > 80 ms：丢帧；
//   * Seek / 大跳变：重开 ffmpeg（-ss 精确定位到目标前 50 ms）。
// 不做音频迁就视频；A02 中区仍是可视化，视频只作为左栏动态封面，不改变 PRD 画面优先布局。

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class VideoPreview {
public:
  VideoPreview();
  ~VideoPreview();
  VideoPreview(const VideoPreview&) = delete;
  VideoPreview& operator=(const VideoPreview&) = delete;

  /// 启动指定视频文件的预览解码（squareSize=232，fps=30）。返回是否成功创建线程。
  bool start(const std::string& utf8Path, int squareSize = 232, int fps = 30);
  void stop();
  bool active() const;

  /// 由 UI 定时器（30 Hz）调用：告诉预览线程当前音频主时钟位置与播放态。
  void update(double posSec, bool playing);

  /// 有新帧时复制到 rgb（size×size×3，RGB24）并返回 true。
  bool copyFrameIfNew(std::uint64_t& seq, int& size, std::vector<std::uint8_t>& rgb);
  /// 本轮预览的帧统计（用于日志核实是否真的持续丢帧）；无帧时返回空串。
  std::string stats() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};