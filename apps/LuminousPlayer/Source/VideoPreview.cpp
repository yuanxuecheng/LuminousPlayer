#include "VideoPreview.h"
#include "VideoSyncPolicy.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

}  // namespace

struct VideoPreview::Impl {
  int size = 232;
  int fps = 30;
  size_t frameBytes = 0;
  std::string path;

  std::thread worker;
  std::atomic<bool> stop{false};
  std::atomic<bool> running{false};
  std::atomic<bool> restartRequested{false};
  std::atomic<double> restartStartSec{0.0};

  // 音频主时钟（UI 线程写，解码线程读）
  std::atomic<double> audioPosSec{0.0};
  std::atomic<bool> audioPlaying{false};
  std::atomic<double> lastUiPosSec{-1.0};

  // 流状态（解码线程写，UI 线程读以判断是否落后）
  std::atomic<double> streamBaseSec{0.0};
  std::atomic<std::int64_t> framesRead{0};
  std::atomic<std::int64_t> framesShown{0};
  std::atomic<std::int64_t> syncDropped{0};
  std::atomic<std::int64_t> restarts{0};
  std::atomic<bool> streamEnded{false};
  // 每次重启/新建 ffmpeg 流的墙钟时刻：启动+Seek 首帧可能耗时数百毫秒到 2 秒，
  // 在这段宽限期内不用「流落后音频」判据反复重启，避免陷入永远等首帧的活锁。
  std::atomic<std::int64_t> streamResetWallMs{0};

  // 最新帧（解码线程写，UI 线程读）
  std::mutex frameMutex;
  std::vector<std::uint8_t> latest;
  std::uint64_t seq = 0;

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

  bool spawnProcess(double startSec) {
#ifdef _WIN32
    std::string exe = envOrEmpty("LP_FFMPEG");
    if (exe.empty()) exe = "ffmpeg";
    std::wstring wcmd = L"\"" + widenUtf8(exe) + L"\" -v error -nostdin -ss " +
                        widenUtf8(formatSec(startSec)) + L" -i \"" + widenUtf8(path) +
                        L"\" -map 0:v:0 -an -sn -vf \"fps=" + std::to_wstring(fps) +
                        L",scale=" + std::to_wstring(size) + L":" + std::to_wstring(size) +
                        L":force_original_aspect_ratio=decrease,pad=" + std::to_wstring(size) + L":" +
                        std::to_wstring(size) + L":(ow-iw)/2:(oh-ih)/2:color=0x0B0908\" -f rawvideo -pix_fmt rgb24 pipe:1";
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = nul;
    si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    std::wstring cmdCopy = wcmd;
    const BOOL ok = CreateProcessW(nullptr, cmdCopy.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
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
      const std::string sz = std::to_string(size);
      const std::string fr = std::to_string(fps);
      const std::string vf = "fps=" + fr + ",scale=" + sz + ":" + sz +
                             ":force_original_aspect_ratio=decrease,pad=" + sz + ":" + sz +
                             ":(ow-iw)/2:(oh-ih)/2:color=0x0B0908";
      execlp(exe.c_str(), exe.c_str(), "-v", "error", "-nostdin", "-ss", start.c_str(), "-i", path.c_str(),
             "-map", "0:v:0", "-an", "-sn", "-vf", vf.c_str(), "-f", "rawvideo",
             "-pix_fmt", "rgb24", "pipe:1", static_cast<char*>(nullptr));
      _exit(127);
    }
    close(fds[1]);
    pipeFd = fds[0];
    childPid = pid;
    return true;
#endif
  }

  bool readExact(std::uint8_t* dst, size_t want) {
    size_t got = 0;
#ifdef _WIN32
    while (got < want && !stop.load(std::memory_order_relaxed)) {
      DWORD n = 0;
      const BOOL ok = ReadFile(hRead, dst + got, static_cast<DWORD>(want - got), &n, nullptr);
      if (!ok || n == 0) break;
      got += static_cast<size_t>(n);
    }
#else
    while (got < want && !stop.load(std::memory_order_relaxed)) {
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

  void storeFrame(const std::uint8_t* data, size_t bytes) {
    std::lock_guard<std::mutex> g(frameMutex);
    if (latest.size() != bytes) latest.resize(bytes);
    std::memcpy(latest.data(), data, bytes);
    ++seq;
  }

  void run() {
    using namespace std::chrono_literals;
    double base = 0.0;
    std::int64_t index = 0;
    bool haveProcess = false;
    std::vector<std::uint8_t> buf(frameBytes);

    while (!stop.load(std::memory_order_acquire)) {
      if (restartRequested.exchange(false, std::memory_order_acq_rel)) {
        if (haveProcess) {
          restarts.fetch_add(1, std::memory_order_relaxed);
          closeProcess();
          haveProcess = false;
        }
        base = std::max(0.0, restartStartSec.load(std::memory_order_relaxed));
        index = 0;
        streamBaseSec.store(base, std::memory_order_relaxed);
        framesRead.store(0, std::memory_order_relaxed);
        streamEnded.store(false, std::memory_order_relaxed);
        streamResetWallMs.store(steadyNowMs(), std::memory_order_relaxed);
        if (spawnProcess(base)) {
          haveProcess = true;
        } else {
          streamEnded.store(true, std::memory_order_relaxed);
          std::this_thread::sleep_for(30ms);
          continue;
        }
      }
      if (!haveProcess) {
        std::this_thread::sleep_for(20ms);
        continue;
      }

      if (!readExact(buf.data(), buf.size())) {
        closeProcess();
        haveProcess = false;
        streamEnded.store(true, std::memory_order_relaxed);
        std::this_thread::sleep_for(30ms);
        continue;
      }

      const double framePts = base + static_cast<double>(index) / static_cast<double>(fps);
      bool drop = false;
      bool syncDrop = false;
      for (;;) {
        if (stop.load(std::memory_order_acquire)) {
          drop = true;
          break;
        }
        if (restartRequested.load(std::memory_order_acquire)) {
          drop = true;
          break;
        }
        const double pos = audioPosSec.load(std::memory_order_relaxed);
        const bool playing = audioPlaying.load(std::memory_order_relaxed);
        const double lead = framePts - pos;
        // 视频超前音频 > 80 ms：停一帧等待；暂停时等下一帧超过 +80 ms 后也停住。
        if (lead > 0.08) {
          std::this_thread::sleep_for(8ms);
          continue;
        }
        // 视频落后音频 > 80 ms：丢帧追赶（播放中才丢；暂停时保留最近一帧方便定位）。
        if (playing && (pos - framePts) > 0.08) {
          drop = true;
          syncDrop = true;
          break;
        }
        storeFrame(buf.data(), buf.size());
        framesShown.fetch_add(1, std::memory_order_relaxed);
        break;
      }
      if (syncDrop) syncDropped.fetch_add(1, std::memory_order_relaxed);
      (void)drop;
      ++index;
      framesRead.store(index, std::memory_order_relaxed);
    }
    if (haveProcess) closeProcess();
  }
};

VideoPreview::VideoPreview() : impl_(std::make_unique<Impl>()) {}
VideoPreview::~VideoPreview() { stop(); }

bool VideoPreview::start(const std::string& utf8Path, int squareSize, int fps) {
  stop();
  if (!impl_ || utf8Path.empty() || squareSize <= 0 || fps <= 0) return false;
  impl_->size = squareSize;
  impl_->fps = fps;
  impl_->frameBytes = static_cast<size_t>(squareSize) * static_cast<size_t>(squareSize) * 3;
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
  impl_->restartRequested.store(true);
  impl_->stop.store(false);
  {
    std::lock_guard<std::mutex> g(impl_->frameMutex);
    impl_->latest.assign(impl_->frameBytes, 0);
    impl_->seq = 0;
  }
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
  impl_->restartRequested.store(false);
}

bool VideoPreview::active() const { return impl_ && impl_->running.load(std::memory_order_acquire); }

void VideoPreview::update(double posSec, bool playing) {
  if (!impl_ || !impl_->running.load(std::memory_order_acquire)) return;
  if (!(posSec >= 0.0)) posSec = 0.0;
  impl_->audioPosSec.store(posSec, std::memory_order_relaxed);
  impl_->audioPlaying.store(playing, std::memory_order_relaxed);

  const double last = impl_->lastUiPosSec.exchange(posSec, std::memory_order_acq_rel);
  const double base = impl_->streamBaseSec.load(std::memory_order_relaxed);
  const double frames = static_cast<double>(impl_->framesRead.load(std::memory_order_relaxed));
  const std::int64_t sinceResetMs = steadyNowMs() - impl_->streamResetWallMs.load(std::memory_order_relaxed);
  const lp::video::SyncDecision d = lp::video::decideRestart(
      {posSec, last, base, frames, impl_->fps, sinceResetMs});
  if (d.restart) {
    impl_->restartStartSec.store(d.restartStartSec, std::memory_order_relaxed);
    impl_->restartRequested.store(true, std::memory_order_release);
  }
}

bool VideoPreview::copyFrameIfNew(std::uint64_t& seq, int& size, std::vector<std::uint8_t>& rgb) {
  if (!impl_) return false;
  std::lock_guard<std::mutex> g(impl_->frameMutex);
  if (impl_->seq == 0 || impl_->seq == seq || impl_->latest.size() != impl_->frameBytes) return false;
  rgb = impl_->latest;
  seq = impl_->seq;
  size = impl_->size;
  return true;
}

std::string VideoPreview::stats() const {
  if (!impl_) return {};
  const auto shown = impl_->framesShown.load(std::memory_order_relaxed);
  const auto dropped = impl_->syncDropped.load(std::memory_order_relaxed);
  const auto restarts = impl_->restarts.load(std::memory_order_relaxed);
  if (shown == 0 && dropped == 0 && restarts == 0) return {};
  char buf[160];
  std::snprintf(buf, sizeof buf, "视频预览 %d fps：显示 %lld 帧，同步丢帧 %lld，重开 %lld 次", impl_->fps,
                static_cast<long long>(shown), static_cast<long long>(dropped), static_cast<long long>(restarts));
  return buf;
}