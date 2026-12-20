#include "VideoPreview.h"
#include "VideoSyncPolicy.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

std::string envOrEmpty(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string();
}

#ifdef _WIN32
std::wstring widenUtf8(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
#endif

std::string formatSec(double sec) {
  if (!(sec > 0.0)) sec = 0.0;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.3f", sec);
  return buf;
}

std::int64_t steadyNowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// 隐藏诊断：设 LP_VIDEO_DEBUG=1 时把预览线程关键事件追加到临时目录 lp_video_debug.log（默认不写任何文件）。
void vdbg(const char* fmt, ...) {
  static std::mutex m;
  static std::FILE* f = nullptr;
  static bool init = false;
  std::lock_guard<std::mutex> g(m);
  if (!init) {
    init = true;
    if (std::getenv("LP_VIDEO_DEBUG")) {
#ifdef _WIN32
      std::string p = envOrEmpty("TEMP");
      if (p.empty()) p = ".";
      f = std::fopen((p + "\\lp_video_debug.log").c_str(), "a");
#else
      std::string p = envOrEmpty("TMPDIR");
      if (p.empty()) p = "/tmp";
      f = std::fopen((p + "/lp_video_debug.log").c_str(), "a");
#endif
    }
  }
  if (!f) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(f, fmt, ap);
  va_end(ap);
  std::fputc('\n', f);
  std::fflush(f);
}

// 前墙与左栏缩略图共用的宽高（16:9）。ffmpeg 用 pad 把非 16:9 片源补黑边成固定尺寸，帧字节数恒定。
int gDefaultW = 480;
int gDefaultH = 270;
constexpr double kAheadToleranceSec = 0.12;
constexpr double kCatchupToleranceSec = 0.25;

}  // namespace

void VideoFrameMailbox::clear() {
  std::lock_guard<std::mutex> g(mutex);
  rgb.clear();
  width = 0;
  height = 0;
  ptsSec = 0.0;
  ++seq;
}

void VideoFrameMailbox::publish(int w, int h, const std::uint8_t* data, double pts) {
  if (!data || w <= 0 || h <= 0) return;
  const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 3u;
  std::lock_guard<std::mutex> g(mutex);
  if (rgb.size() != bytes) rgb.resize(bytes);
  std::memcpy(rgb.data(), data, bytes);
  width = w;
  height = h;
  ptsSec = pts;
  ++seq;
}

bool VideoFrameMailbox::copyIfNew(std::uint64_t& seenSeq, int& w, int& h, std::vector<std::uint8_t>& out,
                                  double* pts) const {
  std::lock_guard<std::mutex> g(mutex);
  if (seq == seenSeq) return false;
  seenSeq = seq;
  w = width;
  h = height;
  out = rgb;
  if (pts) *pts = ptsSec;
  return true;
}

struct VideoPreview::Impl {
  int width = 480;
  int height = 270;
  int fps = 24;
  size_t frameBytes = 0;
  std::string path;
  std::shared_ptr<VideoFrameMailbox> mailbox = std::make_shared<VideoFrameMailbox>();

  std::thread worker;
  std::atomic<bool> stop{false};
  std::atomic<bool> running{false};
  // 重启协议（M20 修复）：
  //   restartPending = 有排队/未领取的重启请求；respawning = 解码线程正在 close+spawn（可能耗时数秒）。
  //   UI 线程只要看到二者之一为真就只更新目标位置、不再判落后，避免「重启进行中又被判落后」连续排请求。
  std::atomic<bool> restartPending{false};
  std::atomic<bool> respawning{false};
  std::atomic<double> restartStartSec{0.0};

  // 音频主时钟（UI 线程写，解码线程读）
  std::atomic<double> audioPosSec{0.0};
  std::atomic<bool> audioPlaying{false};
  std::atomic<double> lastUiPosSec{-1.0};
  double lastUiWallMs = -1.0; // 仅 UI 线程读写：用于区分真实 Seek 与 UI 卡顿

  // 流状态（解码线程写，UI 线程读以判断是否落后）
  std::atomic<double> streamBaseSec{0.0};
  std::atomic<std::int64_t> framesRead{0};
  std::atomic<std::int64_t> framesShown{0};
  std::atomic<std::int64_t> syncDropped{0};
  std::atomic<std::int64_t> restarts{0};
  std::atomic<bool> streamEnded{false};
  std::atomic<std::int64_t> streamResetWallMs{0};

#ifdef _WIN32
  HANDLE hRead = nullptr;
  HANDLE hChild = nullptr;
#else
  int pipeFd = -1;
  pid_t childPid = -1;
#endif

  void closeProcess() {
#ifdef _WIN32
    if (hChild) {
      TerminateProcess(hChild, 0);
      WaitForSingleObject(hChild, 500);
      CloseHandle(hChild);
      hChild = nullptr;
    }
    if (hRead) {
      CloseHandle(hRead);
      hRead = nullptr;
    }
#else
    if (childPid > 0) {
      kill(childPid, SIGTERM);
      int st = 0;
      waitpid(childPid, &st, 0);
      childPid = -1;
    }
    if (pipeFd >= 0) {
      close(pipeFd);
      pipeFd = -1;
    }
#endif
  }

  // 统一的滤镜链：源帧率归一化 + 等比缩放到 width×height 内 + 居中补黑边到固定 16:9 帧。
  std::string videoFilter() const {
    return "fps=" + std::to_string(fps) + ",scale=" + std::to_string(width) + ":" + std::to_string(height) +
           ":force_original_aspect_ratio=decrease:flags=fast_bilinear,pad=" + std::to_string(width) + ":" +
           std::to_string(height) + ":(ow-iw)/2:(oh-ih)/2:color=0x0B0908";
  }

  bool spawnProcess(double startSec) {
#ifdef _WIN32
    std::string exe = envOrEmpty("LP_FFMPEG");
    if (exe.empty()) exe = "ffmpeg";
    std::wstring wcmd = L"\"" + widenUtf8(exe) + L"\" -v error -nostdin -ss " + widenUtf8(formatSec(startSec)) +
                        L" -i \"" + widenUtf8(path) + L"\" -map 0:v:0 -an -sn -vf \"" + widenUtf8(videoFilter()) +
                        L"\" -f rawvideo -pix_fmt rgb24 pipe:1";
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    // LP_VIDEO_DEBUG=1 时把 stderr 追加到临时目录便于排查；默认丢弃。
    HANDLE errFile = INVALID_HANDLE_VALUE;
    si.hStdError = nul;
    if (std::getenv("LP_VIDEO_DEBUG")) {
      wchar_t tmp[MAX_PATH] = {};
      const DWORD n = GetEnvironmentVariableW(L"TEMP", tmp, MAX_PATH);
      std::wstring p = (n > 0 ? std::wstring(tmp, n) : std::wstring(L".")) + L"\\lp_preview_stderr.log";
      errFile = CreateFileW(p.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
      if (errFile != INVALID_HANDLE_VALUE) si.hStdError = errFile;
    }
    si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    std::wstring cmdCopy = wcmd;
    const BOOL ok = CreateProcessW(nullptr, cmdCopy.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si, &pi);
    CloseHandle(wr);
    if (errFile != INVALID_HANDLE_VALUE) CloseHandle(errFile);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
      CloseHandle(rd);
      return false;
    }
    CloseHandle(pi.hThread);
    hRead = rd;
    hChild = pi.hProcess;
    return true;
#else
    std::string exe = envOrEmpty("LP_FFMPEG");
    if (exe.empty()) exe = "ffmpeg";
    int fds[2];
    if (pipe(fds) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) {
      close(fds[0]);
      close(fds[1]);
      return false;
    }
    if (pid == 0) {
      dup2(fds[1], STDOUT_FILENO);
      close(fds[0]);
      close(fds[1]);
      int devnull = open("/dev/null", O_RDONLY);
      if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (devnull > 2) close(devnull);
      }
      const std::string start = formatSec(startSec);
      const std::string vf = videoFilter();
      execlp(exe.c_str(), exe.c_str(), "-v", "error", "-nostdin", "-ss", start.c_str(), "-i", path.c_str(), "-map",
             "0:v:0", "-an", "-sn", "-vf", vf.c_str(), "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1",
             static_cast<char*>(nullptr));
      _exit(127);
    }
    close(fds[1]);
    pipeFd = fds[0];
    childPid = pid;
    return true;
#endif
  }

  // 可中断读取：以 3~20 ms 粒度轮询管道，收到 stop / restartPending 立即返回 false。
  // （旧实现阻塞在 ReadFile，ffmpeg 正卡在启动/seek 时无法响应重启请求，会把旧请求拖 2~6 s，
  //   期间缩略图与前墙纹理一直停在上一个画面。）
  // 返回 false 有两种含义：被 stop/restart 取消，或管道 EOF/出错；调用方据标志位区分。
  bool readExact(std::uint8_t* dst, size_t want) {
    size_t got = 0;
#ifdef _WIN32
    const std::int64_t waitStart = steadyNowMs();
    bool waitLogged = false;
    while (got < want) {
      if (stop.load(std::memory_order_acquire) || restartPending.load(std::memory_order_acquire)) return false;
      DWORD avail = 0;
      if (!PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr)) return false;
      if (avail == 0) {
        if (!waitLogged && steadyNowMs() - waitStart > 1500) {
          waitLogged = true;
          vdbg("readWait got=%zu/%zu pos=%.3f t=%lld", got, want, audioPosSec.load(), (long long)steadyNowMs());
        }
        Sleep(3);
        continue;
      }
      const DWORD chunk = static_cast<DWORD>(std::min<size_t>(want - got, static_cast<size_t>(avail)));
      DWORD n = 0;
      if (!ReadFile(hRead, dst + got, chunk, &n, nullptr) || n == 0) return false;
      got += static_cast<size_t>(n);
    }
#else
    while (got < want) {
      if (stop.load(std::memory_order_acquire) || restartPending.load(std::memory_order_acquire)) return false;
      pollfd p{};
      p.fd = pipeFd;
      p.events = POLLIN;
      const int pr = ::poll(&p, 1, 20);
      if (pr < 0) {
        if (errno == EINTR) continue;
        return false;
      }
      if (pr == 0) continue;
      const ssize_t n = read(pipeFd, dst + got, want - got);
      if (n > 0) {
        got += static_cast<size_t>(n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
#endif
    return got == want;
  }

  void startStreamLocked(double base, bool& haveProcess, std::int64_t& index, std::vector<std::uint8_t>& buf) {
    (void)buf;
    if (haveProcess) {
      restarts.fetch_add(1, std::memory_order_relaxed);
      const std::int64_t tc = steadyNowMs();
      closeProcess();
      haveProcess = false;
      vdbg("closedOld cost=%lldms t=%lld", (long long)(steadyNowMs() - tc), (long long)steadyNowMs());
    }
    base = std::max(0.0, base);
    index = 0;
    streamBaseSec.store(base, std::memory_order_relaxed);
    framesRead.store(0, std::memory_order_relaxed);
    streamEnded.store(false, std::memory_order_relaxed);
    if (spawnProcess(base)) {
      haveProcess = true;
      streamResetWallMs.store(steadyNowMs(), std::memory_order_relaxed); // 宽限期从 ffmpeg 真正启动后算
      vdbg("spawn base=%.3f pos=%.3f t=%lld", base, audioPosSec.load(), (long long)steadyNowMs());
    } else {
      streamResetWallMs.store(steadyNowMs(), std::memory_order_relaxed);
      streamEnded.store(true, std::memory_order_relaxed);
      vdbg("spawn failed base=%.3f", base);
    }
  }

  void run() {
    using namespace std::chrono_literals;
    double base = 0.0;
    std::int64_t index = 0;
    bool haveProcess = false;
    std::vector<std::uint8_t> buf(frameBytes);

    while (!stop.load(std::memory_order_acquire)) {
      if (restartPending.load(std::memory_order_acquire)) {
        // 先亮 respawning 再清 pending：UI 在 closeProcess+CreateProcess 的数秒里也一直视为「重启中」，
        // 期间只有真正的新 Seek 才会覆盖 restartStartSec 并重新排队，不会被旧流的 framesRead 误判。
        respawning.store(true, std::memory_order_release);
        const double uiTarget = restartStartSec.load(std::memory_order_relaxed);
        restartPending.store(false, std::memory_order_release);
        // 用真正要 spawn 这一刻的音频位置（前 30 ms）而不是 UI 决定重启那一刻的位置：
        // closeProcess + CreateProcess + 播放继续前进的 0.4~1.5 s 不再白白变成新流的起点滞后。
        const double nowPos = audioPosSec.load(std::memory_order_relaxed);
        base = std::max(0.0, (nowPos > 0.0 ? nowPos : uiTarget) - lp::video::kSeekBackoffSec);
        const std::int64_t t0 = steadyNowMs();
        vdbg("restartBegin base=%.3f pos=%.3f t=%lld", base, audioPosSec.load(), (long long)t0);
        // Seek/落后重启期间立即清空旧帧：左栏封面与前墙先隐藏视频（显示房间占位），
        // 等 ffmpeg 追到目标位置后再出新帧；不再把旧位置的画面挂在墙上误导声画对账。
        mailbox->clear();
        startStreamLocked(base, haveProcess, index, buf);
        respawning.store(false, std::memory_order_release);
        vdbg("restartDone base=%.3f pos=%.3f cost=%lldms t=%lld", base, audioPosSec.load(),
             (long long)(steadyNowMs() - t0), (long long)steadyNowMs());
        if (!haveProcess) {
          std::this_thread::sleep_for(30ms);
          continue;
        }
      }
      if (!haveProcess) {
        std::this_thread::sleep_for(20ms);
        continue;
      }

      if (!readExact(buf.data(), buf.size())) {
        if (stop.load(std::memory_order_acquire)) break;
        if (restartPending.load(std::memory_order_acquire)) continue; // 被重启请求打断：立即回顶部处理
        vdbg("readEOF base=%.3f index=%lld pos=%.3f t=%lld", base, (long long)index, audioPosSec.load(),
             (long long)steadyNowMs());
        closeProcess();
        haveProcess = false;
        streamEnded.store(true, std::memory_order_relaxed);
        std::this_thread::sleep_for(30ms);
        continue;
      }

      const double framePts = base + static_cast<double>(index) / static_cast<double>(fps);
      for (;;) {
        if (stop.load(std::memory_order_acquire)) break;
        if (restartPending.load(std::memory_order_acquire)) break; // 丢弃本帧，回到循环顶部重启
        const double pos = audioPosSec.load(std::memory_order_relaxed);
        const bool playing = audioPlaying.load(std::memory_order_relaxed);
        const double lead = framePts - pos;
        if (lead > kAheadToleranceSec) {
          std::this_thread::sleep_for(5ms); // 视频超前：停在这一帧等音频追上
          continue;
        }
        if (playing && (pos - framePts) > kCatchupToleranceSec) {
          syncDropped.fetch_add(1, std::memory_order_relaxed); // 视频明显落后：丢帧追赶
          break;
        }
        mailbox->publish(width, height, buf.data(), framePts);
        const auto shown = framesShown.fetch_add(1, std::memory_order_relaxed) + 1;
        if ((shown % 24) == 1)
          vdbg("show base=%.3f framePts=%.3f pos=%.3f idx=%lld shown=%lld t=%lld", base, framePts, pos,
               (long long)index, (long long)shown, (long long)steadyNowMs());
        break;
      }
      ++index;
      framesRead.store(index, std::memory_order_relaxed);
    }
    if (haveProcess) closeProcess();
  }
};

VideoPreview::VideoPreview() : impl_(std::make_unique<Impl>()) {}
VideoPreview::~VideoPreview() { stop(); }

bool VideoPreview::start(const std::string& utf8Path, int width, int height, int fps) {
  stop();
  if (!impl_ || utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return false;
  impl_->width = width;
  impl_->height = height;
  impl_->fps = fps;
  impl_->frameBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 3;
  impl_->path = utf8Path;
  impl_->audioPosSec.store(0.0);
  impl_->audioPlaying.store(false);
  impl_->lastUiPosSec.store(-1.0);
  impl_->streamBaseSec.store(0.0);
  impl_->framesRead.store(0);
  impl_->framesShown.store(0);
  impl_->syncDropped.store(0);
  impl_->restarts.store(0);
  impl_->streamEnded.store(false);
  impl_->streamResetWallMs.store(steadyNowMs());
  impl_->restartStartSec.store(0.0);
  impl_->mailbox->clear();
  impl_->respawning.store(false);
  impl_->restartPending.store(true);
  impl_->lastUiWallMs = -1.0;
  impl_->stop.store(false);
  impl_->running.store(true);
  impl_->worker = std::thread([impl = impl_.get()] {
#ifdef _WIN32
    using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
    static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-video");
#endif
    impl->run();
  });
  return true;
}

void VideoPreview::stop() {
  if (!impl_) return;
  impl_->stop.store(true, std::memory_order_release);
  if (impl_->worker.joinable()) impl_->worker.join();
  impl_->closeProcess();
  impl_->running.store(false, std::memory_order_release);
  impl_->restartPending.store(false);
  impl_->respawning.store(false);
  impl_->mailbox->clear();
}

bool VideoPreview::active() const { return impl_ && impl_->running.load(std::memory_order_acquire); }

void VideoPreview::update(double posSec, bool playing) {
  if (!impl_ || !impl_->running.load(std::memory_order_acquire)) return;
  if (!(posSec >= 0.0)) posSec = 0.0;
  impl_->audioPosSec.store(posSec, std::memory_order_relaxed);
  impl_->audioPlaying.store(playing, std::memory_order_relaxed);

  const double nowMs = steadyNowMs();
  const double elapsedMs = impl_->lastUiWallMs >= 0.0 ? nowMs - impl_->lastUiWallMs : 0.0;
  impl_->lastUiWallMs = nowMs;
  const double last = impl_->lastUiPosSec.exchange(posSec, std::memory_order_acq_rel);
  // Seek 大跳变还必须「比墙钟快得多」：30 Hz UI 偶尔卡 0.4~0.6 s 时播放位置也会前进 0.4~0.6 s，
  // 旧判据只看位置差 >0.4 s，会把一次 UI 卡顿误判成 Seek 并重启（M20 实机日志已观察到）。
  const double delta = std::fabs(posSec - last);
  const bool bigJump = last >= 0.0 && delta > lp::video::kBigJumpSec &&
                       (elapsedMs <= 0.0 || delta > elapsedMs * 0.001 * 1.6 + 0.25);
  // 重启排队中 / ffmpeg 正在 close+spawn 时，不再判落后；只有再次发生真实 Seek 才覆盖目标并重新排队。
  const bool pending = impl_->restartPending.load() || impl_->respawning.load();
  if (pending) {
    if (bigJump) {
      impl_->restartStartSec.store(std::max(0.0, posSec - lp::video::kSeekBackoffSec), std::memory_order_relaxed);
      impl_->restartPending.store(true);
    }
    return;
  }
  const double base = impl_->streamBaseSec.load(std::memory_order_relaxed);
  const double frames = static_cast<double>(impl_->framesRead.load(std::memory_order_relaxed));
  const std::int64_t sinceResetMs = nowMs - impl_->streamResetWallMs.load(std::memory_order_relaxed);
  lp::video::SyncInput in;
  in.posSec = posSec;
  in.lastUiPosSec = last;
  in.streamBaseSec = base;
  in.framesRead = frames;
  in.fps = impl_->fps;
  in.sinceResetMs = sinceResetMs;
  in.elapsedMs = elapsedMs;
  const lp::video::SyncDecision d = lp::video::decideRestart(in);
  if (d.restart) {
    impl_->restartStartSec.store(d.restartStartSec, std::memory_order_relaxed);
    impl_->restartPending.store(true);
    vdbg("decideRestart pos=%.3f last=%.3f dt=%.0fms base=%.3f frames=%.1f big=%d behind=%d since=%lld -> start=%.3f",
         posSec, last, elapsedMs, base, frames, (int)d.bigJump, (int)d.wayBehindStream, (long long)sinceResetMs,
         d.restartStartSec);
  }
}

bool VideoPreview::copyFrameIfNew(std::uint64_t& seq, int& width, int& height, std::vector<std::uint8_t>& rgb) {
  if (!impl_) return false;
  int w = 0, h = 0;
  std::uint64_t s = seq;
  std::vector<std::uint8_t> tmp;
  if (!impl_->mailbox->copyIfNew(s, w, h, tmp)) return false;
  seq = s;
  width = w;
  height = h;
  rgb.swap(tmp);
  return true; // 清空信箱（w=h=0）也返回 true，供调用方立即隐藏旧帧，避免 Seek 后继续显示过期画面
}

std::shared_ptr<VideoFrameMailbox> VideoPreview::mailbox() const { return impl_ ? impl_->mailbox : nullptr; }

std::string VideoPreview::stats() const {
  if (!impl_) return {};
  const auto shown = impl_->framesShown.load(std::memory_order_relaxed);
  const auto dropped = impl_->syncDropped.load(std::memory_order_relaxed);
  const auto restarts = impl_->restarts.load(std::memory_order_relaxed);
  if (shown == 0 && dropped == 0 && restarts == 0) return {};
  char buf[180];
  std::snprintf(buf, sizeof buf, "视频预览 %d×%d %d fps：显示 %lld 帧，同步丢帧 %lld，重开 %lld 次", impl_->width,
                impl_->height, impl_->fps, static_cast<long long>(shown), static_cast<long long>(dropped),
                static_cast<long long>(restarts));
  return buf;
}