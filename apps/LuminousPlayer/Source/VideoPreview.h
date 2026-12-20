#pragma once
// M20 视频预览 / 前墙画面解码：
//   * 独立线程用 ffmpeg 子进程输出 480×270（16:9，源非 16:9 时补黑边）RGB24 帧，默认 24 fps；
//   * 与音频主时钟对齐：超前 > 120 ms 等待、落后 > 250 ms 丢帧追赶，大跳变/持续落后则从当前播放位置前 30 ms
//     重新 -ss 精确定位（不再从旧起点逐帧追赶，避免 CPU 紧张时缩略图停在几十秒前的旧帧）；
//   * 最新帧放入线程安全的 VideoFrameMailbox：左栏动态封面与 Luminous 房间前墙 GL 纹理各取所新，互不阻塞。
// 不做音频迁就视频；A02 中区仍是声场可视化，视频画面只是左栏封面 + 可选前墙投影。

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

/// 解码线程写、UI / GL 线程读的“最新一帧”信箱（M20）。
struct VideoFrameMailbox {
  mutable std::mutex mutex;
  std::vector<std::uint8_t> rgb; // RGB24，width*height*3
  int width = 0;
  int height = 0;
  std::uint64_t seq = 0; // 每次发布/清空都自增；清空后 width/height=0
  double ptsSec = 0.0;

  /// 清空为“无画面”（换文件 / 停止预览时调用），seq 自增以便消费方感知失效。
  void clear();
  /// 发布一帧（由 VideoPreview 解码线程调用）。
  void publish(int w, int h, const std::uint8_t* data, double pts);
  /// 自 seenSeq 之后有变化时复制最新状态并返回 true；清空状态会返回 w=h=0 且 rgb 为空。
  bool copyIfNew(std::uint64_t& seenSeq, int& w, int& h, std::vector<std::uint8_t>& out, double* pts = nullptr) const;
};

class VideoPreview {
public:
  VideoPreview();
  ~VideoPreview();
  VideoPreview(const VideoPreview&) = delete;
  VideoPreview& operator=(const VideoPreview&) = delete;

  /// 启动指定视频文件的预览解码（默认 480×270、24 fps）。返回是否成功创建线程。
  bool start(const std::string& utf8Path, int width = 480, int height = 270, int fps = 24);
  void stop();
  bool active() const;

  /// 由 UI 定时器调用：告诉预览线程当前音频主时钟位置与播放态。
  void update(double posSec, bool playing);

  /// 供左栏封面 / 兼容旧调用：有新帧时复制到 rgb（width×height×3 RGB24）。
  /// 返回 true 表示信箱已更新；若 width/height 为 0 表示信箱被清空（Seek/换文件），调用方应隐藏旧帧。
  bool copyFrameIfNew(std::uint64_t& seq, int& width, int& height, std::vector<std::uint8_t>& rgb);

  /// 左栏封面与前墙 GL 纹理共享的帧信箱。
  std::shared_ptr<VideoFrameMailbox> mailbox() const;

  /// 本轮预览的帧统计（用于日志核实）；无帧时返回空串。
  std::string stats() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};