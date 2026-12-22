#pragma once
// M20 视频预览 / 前墙画面解码：
//   * 渐进式预抽取缓存（首选）：首次打开带视频的媒体时，VideoCacheBuilder 先用普通
//     优先级快速解出片头 headSec 秒（960×540 MJPEG @24 fps），随后保持
//     NORMAL 优先级、按 1.2× 实时节奏节流后台补齐整片（避免 BELOW_NORMAL 在满载
//     2 核机上被饿死，也避免全速抽取抢前台 CPU）；片头就绪即可开播，播放时按音频
//     主时钟直接 seek 读帧，零 seek 空白/重启。缓存完整后写 .done 标记，下次打开秒开。
//   * 旧实时解码（回退）：若缓存不可用（生成失败/磁盘只读等），退回独立线程
//     ffmpeg 子进程输出 480×270 RGB24 帧并对齐音频主时钟（超前等待、落后丢帧、
//     大跳变重启）；不再使用 HIGH_PRIORITY_CLASS，避免饿死 UI。
//   * 最新帧放入线程安全的 VideoFrameMailbox：左栏动态封面与 Luminous 房间前墙 GL 纹理各取所新，互不阻塞。
// 不做音频迁就视频；A02 中区仍是声场可视化，视频画面只是左栏封面 + 可选前墙投影。

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

/// 解码线程写、UI / GL 线程读的“最新一帧”信箱（M20）。
struct VideoFrameMailbox {
  mutable std::mutex mutex;
  std::vector<std::uint8_t> rgb;  // RGB24，width*height*3（前墙 GL 纹理使用）
  std::vector<std::uint8_t> argb; // BGRA 8888（JUCE PixelARGB 内存布局），UI 线程可直接 memcpy 零转换
  int width = 0;
  int height = 0;
  std::uint64_t seq = 0; // 每次发布/清空都自增；清空后 width/height=0
  double ptsSec = 0.0;

  /// 清空为“无画面”（换文件 / 停止预览时调用），seq 自增以便消费方感知失效。
  void clear();
  /// 发布一帧（由 VideoPreview 解码线程或缓存读帧线程调用）。
  void publish(int w, int h, const std::uint8_t* data, double pts);
  /// 自 seenSeq 之后有变化时复制最新状态并返回 true；清空状态会返回 w=h=0 且 rgb 为空。
  bool copyIfNew(std::uint64_t& seenSeq, int& w, int& h, std::vector<std::uint8_t>& out, double* pts = nullptr) const;
  /// 同上，但复制预转换好的 BGRA 像素（独立视频窗 / 左栏封面直接贴图，省去 UI 线程逐像素转换）。
  bool copyARGBIfNew(std::uint64_t& seenSeq, int& w, int& h, std::vector<std::uint8_t>& out, double* pts = nullptr) const;
};

/// 渐进式视频缓存构建器：导入期只等片头 headSec 秒（缓存足够开播即返回），
/// 其余帧由后台线程继续读取 ffmpeg 管道追加到同一缓存文件；整片完成后写 .done 标记。
/// 播放期 VideoPreview::start() 可挂载仍在增长中的缓存文件，按音频时钟读已落盘帧。
class VideoCacheBuilder {
public:
  VideoCacheBuilder();
  ~VideoCacheBuilder();
  VideoCacheBuilder(const VideoCacheBuilder&) = delete;
  VideoCacheBuilder& operator=(const VideoCacheBuilder&) = delete;

  /// 启动异步构建（立即返回；缓存已完整时 headReady/complete 直接为 true）。
  bool start(const std::string& utf8Path, int width, int height, int fps,
             double durationSec, double headSec = 4.0);
  /// 取消后台构建并清理未完成缓存（已完整缓存保留）；阻塞直到 ffmpeg 退出/线程结束。
  void cancel();
  bool active() const;
  bool headReady() const;
  bool failed() const;
  bool complete() const;
  int framesReady() const;
  int headFrames() const;
  double headProgress() const; // 0..1（片头目标进度）
  std::string cachePath() const;
  /// 播放期调低后台补齐进程优先级（暂停/准备期恢复 NORMAL），避免抢占音频/可视化/UI 的 CPU。
  void setPlaybackActive(bool active);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class VideoPreview {
public:
  VideoPreview();
  ~VideoPreview();
  VideoPreview(const VideoPreview&) = delete;
  VideoPreview& operator=(const VideoPreview&) = delete;

  /// 启动指定视频文件的预览（默认 480×270、24 fps）。若对应预抽取缓存已存在则直接
  /// 挂载缓存按音频位置取帧；否则回退实时 ffmpeg 解码线程。返回是否成功激活。
  bool start(const std::string& utf8Path, int width = 480, int height = 270, int fps = 24);
  void stop();
  bool active() const;

  /// 旧同步导入接口（供批处理/工具调用；UI 用 VideoCacheBuilder 渐进式构建）：
  ///   * 缓存路径由源文件路径 + 大小 + 修改时间 + 分辨率/帧率决定，自动失效；
  ///   * 直接写正式缓存文件，整片完成后才写 .done 标记；半成品不会被下次启动误用；
  ///   * onProgress 收到 0..1 进度（durationSec>0 时按输出字节数估算）；
  ///   * shouldCancel 返回 true 时终止 ffmpeg 并清理未完成缓存；
  ///   * 缓存已完整存在时直接返回 true。
  static bool prepareCache(const std::string& utf8Path, int width, int height, int fps,
                    double durationSec = 0.0,
                    const std::function<void(double)>& onProgress = {},
                    const std::function<bool()>& shouldCancel = {});

  /// 预抽取缓存是否已完整存在（必须存在 .done 标记且文件帧数与标记一致）。
  static bool cacheReady(const std::string& utf8Path, int width, int height, int fps);

  /// 该源文件 + 规格对应的缓存文件绝对路径（UTF-8，诊断/日志用）。
  static std::string cachePathFor(const std::string& utf8Path, int width, int height, int fps);

  /// 是否正在使用预抽取缓存（不启动 ffmpeg 子进程）。
  bool usingCache() const;

  /// 由 UI 定时器调用：告诉预览线程/缓存读取器当前音频主时钟位置与播放态。
  void update(double posSec, bool playing);

  /// 供左栏封面 / 兼容旧调用：有新帧时复制到 rgb（width×height×3 RGB24）。
  /// 返回 true 表示信箱已更新；若 width/height 为 0 表示信箱被清空（Seek/换文件），调用方应隐藏旧帧。
  bool copyFrameIfNew(std::uint64_t& seq, int& width, int& height, std::vector<std::uint8_t>& argb);

  /// 左栏封面与前墙 GL 纹理共享的帧信箱。
  std::shared_ptr<VideoFrameMailbox> mailbox() const;

  /// 本轮预览的帧统计（用于日志核实）；无帧时返回空串。
  std::string stats() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};