#include "ic/session.h"

#include "ic/backend.h"
#include "ic/decision.h"
#include "ic/probe.h"

#include "analysis/analyzer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#elif (defined(__x86_64__) || defined(__i386__))
#include <xmmintrin.h>
#endif

namespace ic {
namespace {

// 静音/极安静段落里，IIR 滤波器（可视化三段分频、响度滤波等）的状态会衰减到
// float 非规格化数（subnormal，1e-38 以下）。x86 处理非规格化乘法有上百周期惩罚，
// 实测会让分析线程从 2ms/跳 暴涨到 24ms/跳，进而可视化追不上音频。
// MXCSR 的 FTZ/DAZ 把这些极小数直接当 0 处理，数值上无损，性能上彻底消除。
inline void enableFlushDenormalsForThread() noexcept {
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))) || defined(__x86_64__) || defined(__i386__)
  _mm_setcsr(_mm_getcsr() | 0x8040u);  // bit15 FTZ + bit6 DAZ
#elif defined(__aarch64__) && defined(__GNUC__)
  // Apple Silicon / ARMv8：FPCR bit24 FZ (flush-to-zero) + bit25 DN (default NaN)。
  std::uint64_t fpcr = 0;
  __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
  fpcr |= (1ull << 24) | (1ull << 25);
  __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#endif
}

#ifdef _WIN32
// 兼容旧 SDK：动态取 SetThreadDescription，给解码/分析线程起可读名便于诊断页与性能采样辨认
void setCurrentThreadDescription(const wchar_t* name) {
  using Fn = long(__stdcall*)(void*, const wchar_t*);
  static Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (fn) fn(GetCurrentThread(), name);
  if (std::getenv("LP_THREAD_LOG")) {
    const char* tmp = std::getenv("TEMP");
    if (tmp) {
      std::string p = std::string(tmp) + "\\lp_thread_ids.log";
      if (FILE* f = std::fopen(p.c_str(), "a")) {
        char narrow[64];
        size_t i = 0;
        for (; name[i] && i < sizeof(narrow) - 1; ++i) narrow[i] = static_cast<char>(name[i]);
        narrow[i] = 0;
        std::fprintf(f, "%s %lu\n", narrow, static_cast<unsigned long>(GetCurrentThreadId()));
        std::fclose(f);
      }
    }
  }
}
#endif

constexpr int kMaxChannels = 32;
// 分析/可视化队列需容纳整个环形缓冲的提前解码量（约 4 s → ≤ ~730 个 10 ms 块，
// 16 声道时约 22 MB），避免实时 JOC 提前解码时把待分析块当「旧块」丢掉。
constexpr int kAnalysisQueueDepth = 1024; // 指标帧队列深度上限，满则丢最旧
// 分析/可视化与播放实时的最大超前量：解码可领先数秒，但电平和 Luminous 可视化只跟随当前发声位置
constexpr int64_t kAnalysisLookaheadUs = 50000;

// ---------- SPSC 无锁环形缓冲（float 采样，交织存储） ----------
class SpscRing {
public:
  void reset(size_t capacityPow2) {
    cap_ = capacityPow2 < 2 ? 2 : capacityPow2;
    mask_ = cap_ - 1;
    buf_.assign(cap_, 0.0f);
    head_.store(0, std::memory_order_relaxed);
    tail_.store(0, std::memory_order_relaxed);
  }
  size_t capacity() const noexcept { return cap_; }
  size_t size() const noexcept {
    return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire);
  }
  size_t freeSpace() const noexcept { return cap_ - size(); }

  // 单生产者（解码线程）
  size_t push(const float* src, size_t n) noexcept {
    const size_t h = head_.load(std::memory_order_relaxed);
    const size_t t = tail_.load(std::memory_order_acquire);
    const size_t space = cap_ - (h - t);
    const size_t m = std::min(n, space);
    for (size_t i = 0; i < m; ++i) buf_[(h + i) & mask_] = src[i];
    head_.store(h + m, std::memory_order_release);
    return m;
  }

  // 单消费者（音频 RT 线程）
  size_t pop(float* dst, size_t n) noexcept {
    const size_t t = tail_.load(std::memory_order_relaxed);
    const size_t h = head_.load(std::memory_order_acquire);
    const size_t avail = h - t;
    const size_t m = std::min(n, avail);
    for (size_t i = 0; i < m; ++i) dst[i] = buf_[(t + i) & mask_];
    tail_.store(t + m, std::memory_order_release);
    return m;
  }

  // 仅当生产者已停止时调用
  void clear() noexcept { tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release); }

private:
  std::vector<float> buf_;
  size_t cap_ = 0;
  size_t mask_ = 0;
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
};

size_t nextPow2(size_t v) {
  size_t p = 1;
  while (p < v) p <<= 1;
  return p;
}

LayoutTarget builtinLayoutForChannels(int channels) {
  switch (channels) {
    case 2: return makeBuiltinLayout("2.0");
    case 6: return makeBuiltinLayout("5.1");
    case 8: return makeBuiltinLayout("7.1");
    case 10: return makeBuiltinLayout("5.1.4");
    case 12: return makeBuiltinLayout("7.1.4");
    case 16: return makeBuiltinLayout("9.1.6");
    default: return {};
  }
}

// 默认解码器：静音源（无限时长）。保证没有注入解码器时状态机仍可完整跑通。
class SilentDecoder final : public IDecoder {
public:
  SilentDecoder(LayoutTarget layout, int sampleRate) : layout_(std::move(layout)), fs_(sampleRate) {}
  bool open(const MediaInfo&, const TrackInfo&, const LayoutTarget& target) override {
    if (!target.empty()) layout_ = target;
    return true;
  }
  int readFrames(float* const* planar, int maxFrames) override {
    if (!planar) return 0;
    for (int c = 0; c < layout_.channelCount() && c < kMaxChannels; ++c)
      if (planar[c]) std::memset(planar[c], 0, static_cast<size_t>(maxFrames) * sizeof(float));
    return maxFrames;
  }
  const LayoutTarget& outputLayout() const override { return layout_; }
  void seek(int64_t) override {}
  double durationSec() const override { return 0.0; }
  int sampleRate() const override { return fs_; }

private:
  LayoutTarget layout_;
  int fs_ = 48000;
};

} // namespace

struct Session::Impl {
  struct Block {
    int64_t ptsUs = 0;
    int64_t hostNs = 0;
    int frames = 0;
    int channels = 0;
    std::vector<float> interleaved;
  };

  // ---- 配置与依赖 ----
  OpenOptions opts;
  IAudioOutput* output = nullptr;
  ICapture* capture = nullptr;
  std::shared_ptr<IMediaProbe> probe;
  std::unique_ptr<IDecoder> decoder;

  // ---- 串行化控制接口 ----
  std::mutex ctrl;

  // ---- 回调与统计 ----
  std::mutex cbMutex;
  std::function<void(const Event&)> eventCb;
  std::function<void(const MeterFrame&)> meterCb;
  PcmTapCallback pcmTapCb;
  double tapSeconds = 0.0; // 仅分析线程读写
  // 解码线程在队列满时丢弃的块采样数；分析线程下一块前把可视化时钟补上，避免丢弃后时间戳永久性落后。
  std::atomic<uint64_t> tapSkippedSamples{0};
  MeterFrame lastFrame;
  SessionStats statsData;

  // 分析线程调用：把一块渲染布局 PCM 交给可视化抽头（无回调时直接返回）
  void callPcmTap(const float* const* channels, int ch, int frames) noexcept {
    PcmTapCallback cb;
    {
      std::lock_guard<std::mutex> g(cbMutex);
      if (!pcmTapCb) return;
      cb = pcmTapCb;
    }
    const int sr = sampleRate > 0 ? sampleRate : 48000;
    const uint64_t skipped = tapSkippedSamples.exchange(0, std::memory_order_acq_rel);
    if (skipped > 0) tapSeconds += static_cast<double>(skipped) / static_cast<double>(sr);
    if (cb) cb(channels, ch, frames, sr, tapSeconds);
    tapSeconds += static_cast<double>(frames) / static_cast<double>(sr);
  }

  // ---- 状态 ----
  std::atomic<SessionState> state{SessionState::Idle};
  std::atomic<int64_t> framesDecoded{0};
  std::atomic<int64_t> framesPlayed{0}; // 已从环形缓冲送入输出回调的媒体采样帧（M6 音频主时钟）
  std::atomic<int> outputLatencyFrames{0}; // 最近一次打开输出时驱动报告的延迟帧数
  std::atomic<uint64_t> underruns{0};
  int64_t durationUs = 0;
  int sampleRate = 48000;
  int renderChannels = 0;
  int outChannels = 0;
  MediaInfo info;
  TrackInfo audioTrack;
  ChannelMap chmap;
  LayoutTarget target;
  LayoutTarget deviceLayout;
  Decision decision;
  EngineId activeEngine = EngineId::None;
  std::vector<int> devToRender; // 输出通道 d <- 渲染通道 r（-1 静音）
  // 播放端 Downmix To ST（RT 线程无锁读取 atomics）
  std::atomic<bool> downmixEnabled{false};
  std::array<std::atomic<float>, kMaxChannels> downmixGainL{};
  std::array<std::atomic<float>, kMaxChannels> downmixGainR{};
  int downmixDevL = -1, downmixDevR = -1;

  Impl() {
    for (int i = 0; i < kMaxChannels; ++i) {
      downmixGainL[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
      downmixGainR[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
    }
  }

  // ---- 音频链路 ----
  SpscRing ring;
  int hopSize = 480;
  int analysisChannels = 0;
  std::unique_ptr<analysis::Analyzer> analyzer;

  // ---- 线程 ----
  std::thread decodeThread;
  std::thread analysisThread;
  std::thread waitReadyThread;
  std::atomic<bool> waitReadyRunning{false};
  std::atomic<bool> stopDecode{false};
  std::atomic<bool> stopAnalysis{false};
  std::atomic<bool> eof{false};        // 解码器已读到流末尾
  std::atomic<bool> endEmitted{false}; // Ended 已发出（一次性）
  std::atomic<bool> outputStarted{false};
  std::atomic<bool> outputOpened{false};

  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::deque<Block> queue;

  ~Impl() { shutdownThreads(); }

  void emit(EventType t, int64_t ptsUs = 0, std::string code = {}, std::string msg = {}) {
    std::function<void(const Event&)> cb;
    {
      std::lock_guard<std::mutex> g(cbMutex);
      cb = eventCb;
    }
    if (cb) {
      Event e;
      e.type = t;
      e.ptsUs = ptsUs;
      e.code = std::move(code);
      e.msg = std::move(msg);
      cb(e);
    }
  }

  void setState(SessionState s) {
    const SessionState old = state.exchange(s);
    if (old != s) emit(EventType::StateChanged, positionUs(), toString(s));
  }

  int64_t positionUs() const {
    // M6 ClockMaster（音频主时钟）：以输出端实际取走的采样为准，而非解码/预卷进度。
    // 解码线程会领先预卷 200 ms 并填满环形缓冲，若用 framesDecoded 会让 UI/可视化
    // 比分发声提前数百毫秒；这里改用输出回调消费的帧数，播放中减去驱动报告延迟。
    int64_t played = framesPlayed.load(std::memory_order_relaxed);
    if (state.load(std::memory_order_relaxed) == SessionState::Playing && outputStarted.load(std::memory_order_relaxed)) {
      played -= static_cast<int64_t>(outputLatencyFrames.load(std::memory_order_relaxed));
    }
    if (played < 0) played = 0;
    const double us = static_cast<double>(played) * 1e6 / static_cast<double>(sampleRate);
    return static_cast<int64_t>(us);
  }

  // ---- 音频 RT 回调：只读环形缓冲 + 写设备缓冲，无锁、无分配、无日志 ----
  static void rtRender(Impl* self, float* const* planar, int channels, int frames) noexcept {
    if (!self || !planar) return;
    const int srcCh = self->renderChannels;
    float tmp[kMaxChannels];
    int done = 0;
    while (done < frames) {
      const size_t got = self->ring.pop(tmp, static_cast<size_t>(srcCh));
      if (got < static_cast<size_t>(srcCh)) {
        for (int d = 0; d < channels; ++d) {
          if (!planar[d]) continue;
          for (int i = done; i < frames; ++i) planar[d][i] = 0.0f;
        }
        // 已到 EOF 的尾块补零属于正常收尾，不计入欠载
        if (!self->eof.load(std::memory_order_acquire))
          self->underruns.fetch_add(static_cast<uint64_t>(frames - done), std::memory_order_relaxed);
        break;
      }
      const bool downmix = self->downmixEnabled.load(std::memory_order_acquire) &&
                           self->downmixDevL >= 0 && self->downmixDevR >= 0 &&
                           self->downmixDevL < channels && self->downmixDevR < channels;
      if (downmix) {
        float l = 0.0f, r = 0.0f;
        for (int c = 0; c < srcCh; ++c) {
          const float x = tmp[c];
          l += x * self->downmixGainL[static_cast<size_t>(c)].load(std::memory_order_relaxed);
          r += x * self->downmixGainR[static_cast<size_t>(c)].load(std::memory_order_relaxed);
        }
        for (int d = 0; d < channels; ++d)
          if (planar[d]) planar[d][done] = 0.0f;
        planar[self->downmixDevL][done] = l;
        planar[self->downmixDevR][done] = r;
      } else {
        for (int d = 0; d < channels; ++d) {
          if (!planar[d]) continue;
          const int r = d < static_cast<int>(self->devToRender.size()) ? self->devToRender[static_cast<size_t>(d)] : -1;
          planar[d][done] = (r >= 0 && r < srcCh) ? tmp[r] : 0.0f;
        }
      }
      ++done;
      self->framesPlayed.fetch_add(1, std::memory_order_relaxed);
    }
  }

  void pushAnalysisBlock(const std::vector<std::vector<float>>& planarBuf, int frames, int64_t ptsUs, int64_t hostNs) {
    Block b;
    b.ptsUs = ptsUs;
    b.hostNs = hostNs;
    b.frames = frames;
    b.channels = analysisChannels;
    b.interleaved.resize(static_cast<size_t>(frames) * static_cast<size_t>(analysisChannels));
    for (int c = 0; c < analysisChannels; ++c) {
      const float* src = planarBuf[static_cast<size_t>(c)].data();
      for (int i = 0; i < frames; ++i)
        b.interleaved[static_cast<size_t>(i) * static_cast<size_t>(analysisChannels) + static_cast<size_t>(c)] = src[i];
    }
    uint32_t dropped = 0;
    uint64_t droppedSamples = 0;
    {
      std::lock_guard<std::mutex> g(queueMutex);
      while (queue.size() >= static_cast<size_t>(kAnalysisQueueDepth)) {
        droppedSamples += static_cast<uint64_t>(std::max(0, queue.front().frames));
        queue.pop_front();
        ++dropped;
      }
      queue.push_back(std::move(b));
    }
    if (droppedSamples > 0) tapSkippedSamples.fetch_add(droppedSamples, std::memory_order_acq_rel);
    if (dropped > 0) {
      std::lock_guard<std::mutex> g(cbMutex);
      statsData.meterDropped += dropped;
    }
    queueCv.notify_one();
  }

  void decodeLoop() {
    const int C = renderChannels;
    if (!decoder || C <= 0 || C > kMaxChannels) return;
    std::vector<std::vector<float>> buf(static_cast<size_t>(C),
                                        std::vector<float>(static_cast<size_t>(hopSize), 0.0f));
    std::vector<float*> ptrs(static_cast<size_t>(C));
    std::vector<float> inter(static_cast<size_t>(hopSize) * static_cast<size_t>(C));
    const auto t0 = std::chrono::steady_clock::now();
    int64_t samplesSinceStart = framesDecoded.load(std::memory_order_relaxed);

    while (!stopDecode.load(std::memory_order_acquire)) {
      for (int c = 0; c < C; ++c) ptrs[static_cast<size_t>(c)] = buf[static_cast<size_t>(c)].data();
      const int f = decoder->readFrames(ptrs.data(), hopSize);
      if (f <= 0) {
        if (f == 0) {
          // 解码到 EOF：不立即置 Ended —— 等环形缓冲中的残余音频被输出端消费完再结束（见 analysisLoop 的收尾检查）
          eof.store(true, std::memory_order_release);
        } else {
          setState(SessionState::Error);
          emit(EventType::ErrorRaised, positionUs(), "E_DECODE_FALLBACK", "decode error");
        }
        break;
      }
      const int64_t blockPts = static_cast<int64_t>(static_cast<double>(samplesSinceStart) * 1e6 /
                                                    static_cast<double>(sampleRate));
      const int64_t hostNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now() - t0)
                                 .count();

      // 交织后写入 PCM 环形缓冲（500 ms）
      for (int i = 0; i < f; ++i)
        for (int c = 0; c < C; ++c)
          inter[static_cast<size_t>(i) * static_cast<size_t>(C) + static_cast<size_t>(c)] =
              buf[static_cast<size_t>(c)][static_cast<size_t>(i)];

      size_t total = static_cast<size_t>(f) * static_cast<size_t>(C);
      size_t offset = 0;
      while (offset < total && !stopDecode.load(std::memory_order_acquire)) {
        const size_t pushed = ring.push(inter.data() + offset, total - offset);
        offset += pushed;
        if (pushed == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      if (stopDecode.load(std::memory_order_acquire)) break;

      if (analysisChannels > 0) pushAnalysisBlock(buf, f, blockPts, hostNs);

      samplesSinceStart += f;
      framesDecoded.store(samplesSinceStart, std::memory_order_relaxed);
    }
  }

  void analysisLoop() {
    enableFlushDenormalsForThread();
    std::vector<std::vector<float>> planar;
    std::vector<const float*> ptrs;
    std::vector<const float*> silentPtrs;
    std::vector<analysis::AnalyzerOutput> outs;
    auto lastSilenceFeed = std::chrono::steady_clock::now() - std::chrono::hours(1);
    while (true) {
      Block b;
      {
        std::unique_lock<std::mutex> lk(queueMutex);
        queueCv.wait_for(lk, std::chrono::milliseconds(5),
                         [this] { return stopAnalysis.load() || !queue.empty(); });
        if (queue.empty()) {
          if (stopAnalysis.load()) break;
          // 收尾：解码已到 EOF 且环形缓冲被输出端消费完 → Ended（一次性）
          if (eof.load(std::memory_order_acquire) && ring.size() == 0 && !endEmitted.exchange(true)) {
            setState(SessionState::Ended);
            emit(EventType::Ended, positionUs());
          }
          // 可视化抽头：暂停 / 结束时空闲等待期间按 10ms hop 节拍喂静音，
          // 让 AudioAnalyzer 的包络与球簇自然衰减（不写 ic 分析器、不发 MeterFrame）。
          const SessionState st = state.load();
          if (st == SessionState::Paused || st == SessionState::Ended) {
            const auto now = std::chrono::steady_clock::now();
            const auto period = std::chrono::microseconds(
                static_cast<int64_t>(static_cast<double>(std::max(1, hopSize)) * 1e6 /
                                     static_cast<double>(std::max(1, sampleRate))));
            if (now - lastSilenceFeed >= period) {
              lastSilenceFeed = now;
              const int C = std::max(1, analysisChannels);
              if (static_cast<int>(silentPtrs.size()) != C) silentPtrs.assign(static_cast<size_t>(C), nullptr);
              callPcmTap(silentPtrs.data(), C, std::max(1, hopSize));
            }
          }
          continue;
        }
        // 播放同步闸门：解码线程可提前数秒填满环形缓冲，但分析器（响度/电平/HOA）与
        // Luminous PCM 抽头必须跟随实际发声位置，最多超前 50 ms；否则电平与可视化会领先声音数秒。
        {
          const SessionState st = state.load();
          if (st == SessionState::Playing || st == SessionState::Ready) {
            const int64_t dueUs = queue.front().ptsUs;
            const int64_t aheadUs = dueUs - positionUs();
            if (aheadUs > kAnalysisLookaheadUs) {
              lk.unlock();
              const auto waitUs = std::min<int64_t>(aheadUs - kAnalysisLookaheadUs, 4000);
              std::this_thread::sleep_for(std::chrono::microseconds(std::max<int64_t>(500, waitUs)));
              continue;
            }
          }
        }
        b = std::move(queue.front());
        queue.pop_front();
      }
      if (!analyzer) continue;
      // 实时追帧：若分析线程因短时抢占落后音频时钟超过 250 ms，直接丢弃过旧块并把可视化时钟补到当前，
      // 绝不让积压滚雪球（此前积压到队列上限后会丢块且 tapSeconds 不计跳过时长，视觉永久落后十余秒）。
      if (state.load(std::memory_order_relaxed) == SessionState::Playing &&
          positionUs() - b.ptsUs > 250000) {
        const int srSkip = sampleRate > 0 ? sampleRate : 48000;
        tapSeconds += static_cast<double>(std::max(0, b.frames)) / static_cast<double>(srSkip);
        continue;
      }
      const int C = std::max(1, b.channels);
      if (static_cast<int>(planar.size()) != C) {
        planar.assign(static_cast<size_t>(C), {});
        ptrs.assign(static_cast<size_t>(C), nullptr);
      }
      for (int c = 0; c < C; ++c) {
        planar[static_cast<size_t>(c)].resize(static_cast<size_t>(b.frames));
        ptrs[static_cast<size_t>(c)] = planar[static_cast<size_t>(c)].data();
      }
      for (int i = 0; i < b.frames; ++i)
        for (int c = 0; c < C; ++c)
          planar[static_cast<size_t>(c)][static_cast<size_t>(i)] =
              b.interleaved[static_cast<size_t>(i) * static_cast<size_t>(C) + static_cast<size_t>(c)];

      outs.clear();
      const auto dbgT0 = std::chrono::steady_clock::now();
      analyzer->process(ptrs.data(), b.frames, b.ptsUs, b.hostNs, outs);
      const auto dbgT1 = std::chrono::steady_clock::now();
      // 可视化抽头：与 ic 分析器并行，同一块渲染布局 PCM（不进 RT 音频线程）
      callPcmTap(ptrs.data(), C, b.frames);
      const auto dbgT2 = std::chrono::steady_clock::now();
      if (std::getenv("LP_SYNC_DEBUG")) {
        static double dbgProcMs = 0.0, dbgTapMs = 0.0, dbgWallMs = 0.0;
        static int dbgBlocks = 0;
        static auto dbgLast = std::chrono::steady_clock::now();
        dbgProcMs += std::chrono::duration<double, std::milli>(dbgT1 - dbgT0).count();
        dbgTapMs += std::chrono::duration<double, std::milli>(dbgT2 - dbgT1).count();
        ++dbgBlocks;
        const auto dbgNow = std::chrono::steady_clock::now();
        const double dbgWinMs = std::chrono::duration<double, std::milli>(dbgNow - dbgLast).count();
        if (dbgWinMs >= 1000.0) {
          size_t qsz = 0;
          {
            std::lock_guard<std::mutex> g(queueMutex);
            qsz = queue.size();
          }
          const char* tmp = std::getenv("TEMP");
          const std::string p = std::string(tmp ? tmp : ".") + "\\lp_sync_debug.log";
          if (std::FILE* f = std::fopen(p.c_str(), "a")) {
            std::fprintf(f,
                         "ana blocks=%d proc=%.1fms tap=%.1fms total=%.1fms q=%zu pos=%.2f tapSec=%.2f\n",
                         dbgBlocks, dbgProcMs / dbgBlocks, dbgTapMs / dbgBlocks,
                         (dbgProcMs + dbgTapMs) / dbgBlocks, qsz,
                         static_cast<double>(positionUs()) / 1e6, tapSeconds);
            std::fclose(f);
          }
          dbgProcMs = dbgTapMs = 0.0; dbgBlocks = 0; dbgLast = dbgNow;
        }
      }
      for (auto& o : outs) {
        MeterFrame mf = std::move(o.frame);
        mf.truePeakDb = o.truePeakDb;
        mf.lra = o.lra;
        for (int m = 0; m < 9; ++m) mf.hoa[m] = o.hoa[m];
        std::function<void(const MeterFrame&)> cb;
        {
          std::lock_guard<std::mutex> g(cbMutex);
          lastFrame = mf;
          statsData.meterFrames++;
          cb = meterCb;
        }
        if (cb) cb(mf);
      }
    }
  }

  void startDecodeThread() {
    stopDecode.store(false);
    decodeThread = std::thread([this] {
      // M19：实时 JOC 流式渲染吞吐余量有限（约 1.2× 实时），必须优先于可视化/界面绘制，
      // 否则核显机器上体积渲染抢占 CPU 会让解码跌到 1× 以下导致欠载。
#ifdef _WIN32
      setCurrentThreadDescription(L"lp-decode");
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
      decodeLoop();
    });
  }
  void joinWaitReadyThread() {
    if (waitReadyThread.joinable()) waitReadyThread.join();
  }
  void joinDecodeThread() {
    stopDecode.store(true);
    if (decodeThread.joinable()) decodeThread.join();
  }
  void startAnalysisThread() {
    stopAnalysis.store(false);
    analysisThread = std::thread([this] {
#ifdef _WIN32
      // 分析线程（电平/HOA/Luminous 抽头）必须跟上实际发声位置：此前 BELOW_NORMAL 在
      // 2 核机满载时被后台解码/绘制饿死，队列积压会让可视化和电平表比声音慢数秒。
      // 实时解码仍为 HIGHEST 保障音频不欠载；分析线程同样提到 HIGHEST：
      // 它被墙钟按 10 ms 一块喂入，一旦被抢占就永久性积压（视觉滞后数秒），优先级必须与解码同级。
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
      setCurrentThreadDescription(L"lp-analysis");
#endif
      analysisLoop();
    });
  }
  void joinAnalysisThread() {
    stopAnalysis.store(true);
    queueCv.notify_all();
    if (analysisThread.joinable()) analysisThread.join();
  }
  void stopAudioOutput() {
    if (output && outputStarted.exchange(false)) output->stop();
  }
  void shutdownThreads() {
    // 若解码器仍在异步准备（如 LP-JOC 边渲染边播缓存），先取消以免 join 卡住
    stopDecode.store(true);
    if (decoder) decoder->cancel();
    joinWaitReadyThread();
    joinDecodeThread();
    // 停止分析线程前先唤醒并丢弃未处理块（避免退出卡在等待）
    {
      std::lock_guard<std::mutex> g(queueMutex);
      queue.clear();
    }
    joinAnalysisThread();
    stopAudioOutput();
    if (output && outputOpened.exchange(false)) output->close();
  }

  bool ensureDecoderOpen() {
    if (!decoder) {
      decoder = std::make_unique<SilentDecoder>(target, sampleRate);
      decoder->open(info, audioTrack, target);
    } else {
      if (!decoder->open(info, audioTrack, target)) {
        // 降级：静音源 + 告警（PRD E_DECODE_FALLBACK）
        decoder = std::make_unique<SilentDecoder>(target, sampleRate);
        decoder->open(info, audioTrack, target);
        emit(EventType::WarningRaised, 0, "E_DECODE_FALLBACK", "decoder open failed, fallback to silent");
      }
    }
    if (decoder->sampleRate() > 0) sampleRate = decoder->sampleRate();
    const LayoutTarget& outLayout = decoder->outputLayout().empty() ? target : decoder->outputLayout();
    renderChannels = outLayout.channelCount();
    analysisChannels = renderChannels;
    hopSize = std::max(1, sampleRate / 100); // 10 ms

    // 环形缓冲：JOC 缓存解码首播时后台仍在渲染（约 5–9× 实时），吞吐存在短时抖动，
    // 500 ms 缓冲会周期性欠载；加大到约 4 s（按 2 的幂取整，7.1.4 约 7.3 s / 16 MB），
    // 起播预卷后再由解码线程持续补满，吸收渲染抖动，同时不影响打开即播。
    ring.reset(nextPow2(static_cast<size_t>(sampleRate) * 4u * static_cast<size_t>(std::max(1, renderChannels))));

    // 分析器
    analysis::AnalyzerConfig ac;
    ac.sampleRate = sampleRate;
    ac.hopMs = 10;
    ac.windowMs = 400;
    ac.shortTermMs = 3000;
    ac.layout = outLayout;
    ac.computeTruePeak = true;
    ac.computeCorrelation = true;
    ac.computeHoa = true;
    analyzer = std::make_unique<analysis::Analyzer>(ac);
    analysisChannels = analyzer->channels();

    // 设备布局：通道数匹配的内置布局，否则按目标布局
    deviceLayout = builtinLayoutForChannels(outChannels);
    if (deviceLayout.empty()) deviceLayout = target;
    if (deviceLayout.channelCount() != outChannels) {
      deviceLayout = target;
      deviceLayout.name = target.name + " (device-truncated)";
      while (deviceLayout.channelCount() > outChannels) deviceLayout.speakers.pop_back();
    }
    chmap = buildChannelMap(outLayout, outLayout, deviceLayout);
    devToRender = chmap.deviceToRender();
    downmixDevL = deviceLayout.indexOf("L");
    downmixDevR = deviceLayout.indexOf("R");
    if (downmixDevL < 0 || downmixDevR < 0 || downmixDevL >= outChannels || downmixDevR >= outChannels) {
      downmixDevL = outChannels >= 2 ? 0 : -1;
      downmixDevR = outChannels >= 2 ? 1 : -1;
    }
    return true;
  }

  bool openOutputIfNeeded() {
    if (!output) return true;
    if (!outputOpened.load()) {
      OutputConfig cfg;
      cfg.deviceUid = "";
      cfg.channels = outChannels;
      cfg.sampleRate = sampleRate;
      cfg.bufferFrames = 512;
      if (!output->open(cfg)) return false;
      outputOpened.store(true);
    }
    return true;
  }

  // 起播预卷：等解码线程把环形缓冲填到 minFloats（最多等 timeoutMs），避免设备一启动就欠载
  void preroll(size_t minFloats, int timeoutMs) {
    if (minFloats == 0) return;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (ring.size() < minFloats && !eof.load(std::memory_order_acquire) &&
           state.load(std::memory_order_acquire) != SessionState::Error &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  size_t prerollFloats() const noexcept {
    if (renderChannels <= 0 || sampleRate <= 0) return 0;
    // 起播预卷 900 ms：平衡「打开即播」等待（JOC 约 0.5–0.8 s 起播）与首段渲染抖动余量；
    // 缓存/快速解码器几乎瞬间填满，不增加可感知等待。
    const size_t want = static_cast<size_t>(static_cast<double>(sampleRate) * 0.9) * static_cast<size_t>(renderChannels);
    const size_t capHalf = ring.capacity() / 2;
    return std::min(want, capHalf);
  }

  std::string audioStartFailMsg() const {
    std::string msg = "audio output start failed";
    if (output) {
      const std::string why = output->lastError();
      if (!why.empty()) msg += ": " + why;
    }
    return msg;
  }

  bool startOutput() {
    if (!output) return true;
    if (outputStarted.load()) return true;
    if (!openOutputIfNeeded()) return false;
    OutputConfig cfg = output->config();
    if (cfg.channels <= 0) cfg.channels = outChannels;
    outputLatencyFrames.store(output->latencyFrames(), std::memory_order_relaxed);
    const bool ok = output->start([this](float* const* p, int ch, int n) { rtRender(this, p, ch, n); });
    if (ok) outputStarted.store(true);
    return ok;
  }
};

// ---------------- Session ----------------

Session::Session() : impl_(std::make_unique<Impl>()) {}
Session::~Session() {
  if (impl_) {
    std::lock_guard<std::mutex> g(impl_->ctrl);
    impl_->shutdownThreads();
  }
}

std::unique_ptr<Session> Session::create(OpenOptions opts, IAudioOutput* output, ICapture* capture) {
  std::unique_ptr<Session> s(new Session());
  s->impl_->opts = std::move(opts);
  s->impl_->output = output;
  s->impl_->capture = capture;
  return s;
}

void Session::setProbe(std::shared_ptr<IMediaProbe> probe) { impl_->probe = std::move(probe); }

void Session::setDecoder(std::unique_ptr<IDecoder> decoder) { impl_->decoder = std::move(decoder); }

void Session::setEventCallback(std::function<void(const Event&)> cb) {
  std::lock_guard<std::mutex> g(impl_->cbMutex);
  impl_->eventCb = std::move(cb);
}

void Session::setMeterCallback(std::function<void(const MeterFrame&)> cb) {
  std::lock_guard<std::mutex> g(impl_->cbMutex);
  impl_->meterCb = std::move(cb);
}

void Session::setPcmTapCallback(PcmTapCallback cb) {
  std::lock_guard<std::mutex> g(impl_->cbMutex);
  impl_->pcmTapCb = std::move(cb);
}

void Session::setStereoDownmix(bool enabled, const std::vector<float>& gainL, const std::vector<float>& gainR) {
  if (!impl_) return;
  Impl& s = *impl_;
  for (int i = 0; i < kMaxChannels; ++i) {
    const size_t idx = static_cast<size_t>(i);
    const float gl = i < static_cast<int>(gainL.size()) && std::isfinite(gainL[idx]) ? std::max(0.0f, gainL[idx]) : 0.0f;
    const float gr = i < static_cast<int>(gainR.size()) && std::isfinite(gainR[idx]) ? std::max(0.0f, gainR[idx]) : 0.0f;
    s.downmixGainL[idx].store(gl, std::memory_order_relaxed);
    s.downmixGainR[idx].store(gr, std::memory_order_relaxed);
  }
  s.downmixEnabled.store(enabled, std::memory_order_release);
}

bool Session::open() {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  if (s.state.load() == SessionState::Playing || s.state.load() == SessionState::Opening) return false;

  s.setState(SessionState::Opening);
  s.eof.store(false);
  s.endEmitted.store(false);
  s.framesDecoded.store(0);
  s.framesPlayed.store(0);
  s.underruns.store(0);

  if (s.opts.path.empty()) {
    s.setState(SessionState::Error);
    s.emit(EventType::ErrorRaised, 0, "E_PROBE_FAIL", "empty path");
    return false;
  }

  s.info = MediaInfo{};
  s.info.path = s.opts.path;
  if (s.probe) {
    s.info = s.probe->probe(s.opts.path);
    if (s.info.container == Container::Unknown && s.info.tracks.empty()) {
      s.setState(SessionState::Error);
      s.emit(EventType::ErrorRaised, 0, "E_PROBE_FAIL", "probe failed");
      return false;
    }
  } else {
    // 无探针注入：按扩展名推断容器 + 生成一个占位音轨，并给出告警
    const auto dot = s.opts.path.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : s.opts.path.substr(dot + 1);
    s.info.container = containerFromName(ext);
    s.info.conf = ProbeConfidence::Low;
    TrackInfo ti;
    ti.index = 0;
    ti.type = TrackType::Audio;
    ti.codec = Codec::Unknown;
    ti.codecName = "unknown";
    ti.sampleRate = s.opts.preferredSampleRate;
    ti.channels = 6;
    ti.layoutName = "5.1";
    s.info.tracks.push_back(ti);
    s.info.warnings.push_back({"WARN_PROBE_FALLBACK", "no probe injected; container inferred from extension"});
  }

  const TrackInfo* at = s.info.firstAudio();
  if (!at) {
    s.setState(SessionState::Error);
    s.emit(EventType::ErrorRaised, 0, "E_NO_AUDIO", "no audio track");
    return false;
  }
  s.audioTrack = *at;
  if (s.info.durationSec <= 0.0 && s.audioTrack.durationSec > 0.0) s.info.durationSec = s.audioTrack.durationSec;
  s.durationUs = static_cast<int64_t>(s.info.durationSec * 1e6);

  // 目标布局
  s.target = s.opts.target.empty() ? makeBuiltinLayout("7.1.4") : s.opts.target;
  if (s.target.channelCount() > kMaxChannels) {
    s.target.speakers.resize(kMaxChannels);
  }
  s.sampleRate = s.opts.preferredSampleRate > 0 ? s.opts.preferredSampleRate : 48000;

  // 设备通道数
  int deviceChannels = 0;
  if (s.output) {
    const auto devs = s.output->devices();
    const AudioDeviceInfo* chosen = nullptr;
    for (const auto& d : devs)
      if (d.isDefault) chosen = &d;
    if (!chosen && !devs.empty()) chosen = &devs.front();
    deviceChannels = chosen ? chosen->maxOutputChannels : 0;
  }
  if (deviceChannels <= 0) deviceChannels = s.target.channelCount();
  s.outChannels = deviceChannels;

  // 引擎决策（PRD §4）
  DecisionInput di;
  di.userPreference = s.opts.engine;
  di.container = s.info.container;
  di.acodec = s.audioTrack.codec;
  di.hasJOC = s.audioTrack.hasJOC;
  di.hasMAT = s.audioTrack.hasMAT != MatchLevel::No;
  di.deviceChannels = deviceChannels;
  di.osMajor = 14; // M0 Mock 平台：按 macOS 14.2 能力评估；真实平台层接入后由平台查询
  di.osMinor = 2;
  di.tapPermission = s.capture && s.capture->isAvailable();
  di.jocRendererAvailable = (IC_WITH_JOC != 0);
  di.durationSec = s.info.durationSec;
  s.decision = decideEngine(di);
  s.activeEngine = s.decision.recommended;

  // 预警事件（不致命）
  for (const auto& w : s.info.warnings) s.emit(EventType::WarningRaised, 0, w.code, w.message);
  for (const auto& w : s.decision.warnings) s.emit(EventType::WarningRaised, 0, w, "");

  s.emit(EventType::ProbeReady, 0, toString(s.info.container), s.audioTrack.codecName);

  s.ensureDecoderOpen();
  s.setState(SessionState::Ready);
  s.emit(EventType::Opened, 0, "", s.opts.path);
  return true;
}

bool Session::play() {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  const SessionState st = s.state.load();
  if (st != SessionState::Ready && st != SessionState::Paused && st != SessionState::Ended &&
      st != SessionState::Error)
    return false;
  if (st == SessionState::Ready && s.decoder && s.decoder->isPreparing() && s.waitReadyRunning.load())
    return true; // 已在等待后台渲染完成，幂等（不阻塞调用线程）

  if (st == SessionState::Ended) {
    // 从头重播：M19 修复——EOF 后 decodeThread 已退出但仍 joinable()，
    // 旧实现只重置 ring/eof 而不 join，导致 if(!joinable) 判定为假、解码线程永不重启；
    // 输出回调继续运行却取不到 PCM → 计时恒 00:00、欠载几乎按实时速率无限上涨。
    // 正确顺序：停输出 → 回收已退出的线程（waitReady / decode）→ 重置状态 → 重新起线程与输出。
    s.stopAudioOutput();
    s.joinWaitReadyThread();
    s.joinDecodeThread(); // 置 stopDecode=true 并 join 已结束的线程
    s.framesDecoded.store(0);
    s.framesPlayed.store(0);
    s.underruns.store(0);
    s.ring.clear();
    s.eof.store(false);
    s.endEmitted.store(false);
    {
      std::lock_guard<std::mutex> qg(s.queueMutex);
      s.queue.clear();
    }
    if (s.decoder) s.decoder->seek(0);
    if (s.analyzer) s.analyzer->reset();
  } else if (st == SessionState::Error) {
    return false;
  }
  if (!s.analyzer) s.ensureDecoderOpen();

  if (!s.analysisThread.joinable()) s.startAnalysisThread();
  if (!s.decodeThread.joinable()) s.startDecodeThread();
  if (s.waitReadyThread.joinable()) s.waitReadyThread.join();
  if (s.decoder && s.decoder->isPreparing()) {
    // JOC 对象渲染在后台进行：先不启动输出（避免 30 秒静音欠载），
    // 解码线程在 readFrames 等待就绪；准备完成后由等待线程预卷并启动输出
    s.waitReadyRunning.store(true, std::memory_order_release);
    s.waitReadyThread = std::thread([&s] {
      struct RunningGuard {
        std::atomic<bool>& flag;
        ~RunningGuard() { flag.store(false, std::memory_order_release); }
      } guard{s.waitReadyRunning};
      while (!s.stopDecode.load(std::memory_order_acquire)) {
        if (!s.decoder || !s.decoder->isPreparing()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      if (s.stopDecode.load(std::memory_order_acquire)) return;
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      // 用 try_lock 获取控制权（避免与析构持锁 join 本线程形成死锁）
      for (;;) {
        if (s.stopDecode.load(std::memory_order_acquire)) return;
        std::unique_lock<std::mutex> g(s.ctrl, std::try_to_lock);
        if (!g.owns_lock()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          continue;
        }
        if (s.stopDecode.load(std::memory_order_acquire) || s.state.load() == SessionState::Error) return;
        if (s.decoder && s.decoder->isPreparing()) {
          g.unlock();
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          continue;
        }
        if (s.state.load() != SessionState::Ready) return;
        s.preroll(s.prerollFloats(), 3000);
        if (s.stopDecode.load(std::memory_order_acquire) || s.state.load() != SessionState::Ready) return;
        if (!s.startOutput()) {
          s.setState(SessionState::Error);
          s.emit(EventType::ErrorRaised, s.positionUs(), "E_PROBE_FAIL", s.audioStartFailMsg());
          return;
        }
        s.setState(SessionState::Playing);
        s.emit(EventType::Playing, s.positionUs());
        return;
      }
    });
    return true;
  }
  s.preroll(s.prerollFloats(), 3000);
  if (!s.startOutput()) {
    s.joinDecodeThread();
    s.emit(EventType::ErrorRaised, 0, "E_PROBE_FAIL", s.audioStartFailMsg());
    return false;
  }
  s.setState(SessionState::Playing);
  s.emit(EventType::Playing, s.positionUs());
  return true;
}

bool Session::pause() {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  if (s.state.load() != SessionState::Playing) return false;
  s.joinDecodeThread();
  s.stopAudioOutput();
  s.setState(SessionState::Paused);
  s.emit(EventType::Paused, s.positionUs());
  return true;
}

bool Session::seek(int64_t ptsUs) {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  const SessionState st = s.state.load();
  if (st == SessionState::Idle || st == SessionState::Opening || st == SessionState::Error) return false;
  if (ptsUs < 0) ptsUs = 0;
  if (s.durationUs > 0 && ptsUs > s.durationUs) ptsUs = s.durationUs;
  const bool wasPlaying = (st == SessionState::Playing);
  if (wasPlaying || st == SessionState::Ended) {
    // Ended 时输出回调仍在运行（tail 静音）；拖动进度条后必须停掉输出并回收已退出的解码线程，
    // 否则清掉 eof 后回调会立刻把等待数据误计为欠载。
    s.joinWaitReadyThread();
    s.joinDecodeThread();
    s.stopAudioOutput();
  }
  s.ring.clear();
  s.eof.store(false);
  s.endEmitted.store(false);
  {
    std::lock_guard<std::mutex> qg(s.queueMutex);
    s.queue.clear();
  }
  if (s.decoder) s.decoder->seek(ptsUs);
  if (s.analyzer) s.analyzer->reset();
  s.framesDecoded.store(static_cast<int64_t>(static_cast<double>(ptsUs) * s.sampleRate / 1e6));
  s.framesPlayed.store(s.framesDecoded.load(std::memory_order_relaxed));
  s.setState(SessionState::Paused);
  s.emit(EventType::Seeked, ptsUs);
  if (wasPlaying) {
    s.startDecodeThread();
    s.preroll(s.prerollFloats(), 3000);
    if (s.startOutput()) {
      s.setState(SessionState::Playing);
    } else {
      s.joinDecodeThread();
    }
  }
  return true;
}

bool Session::switchEngine(EnginePreference pref) {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  if (s.state.load() == SessionState::Idle || s.state.load() == SessionState::Opening) return false;
  s.opts.engine = pref;
  DecisionInput di;
  di.userPreference = pref;
  di.container = s.info.container;
  di.acodec = s.audioTrack.codec;
  di.hasJOC = s.audioTrack.hasJOC;
  di.hasMAT = s.audioTrack.hasMAT != MatchLevel::No;
  di.deviceChannels = s.outChannels;
  di.osMajor = 14;
  di.osMinor = 2;
  di.tapPermission = s.capture && s.capture->isAvailable();
  di.jocRendererAvailable = (IC_WITH_JOC != 0);
  di.durationSec = s.info.durationSec;
  s.decision = decideEngine(di);
  s.activeEngine = s.decision.recommended;
  // M0：切换为逻辑切换（位置、环形缓冲保持不动）；真实管线在 M3/M7 接入
  for (const auto& w : s.decision.warnings) s.emit(EventType::WarningRaised, s.positionUs(), w, "");
  s.emit(EventType::EngineSwitched, s.positionUs(), toString(s.activeEngine), s.decision.reasonKey);
  return true;
}

bool Session::setLayout(const LayoutTarget& target) {
  Impl& s = *impl_;
  std::lock_guard<std::mutex> g(s.ctrl);
  if (target.empty() || target.channelCount() > kMaxChannels) return false;
  const SessionState st = s.state.load();
  if (st == SessionState::Playing) return false; // 播放中改布局需重建管线，后续里程碑支持
  if (st == SessionState::Idle) {
    s.opts.target = target;
    return true;
  }
  s.target = target;
  s.ensureDecoderOpen();
  return true;
}

const MediaInfo& Session::mediaInfo() const { return impl_->info; }
const ChannelMap& Session::channelMap() const { return impl_->chmap; }
SessionState Session::state() const { return impl_->state.load(); }
EngineId Session::activeEngine() const { return impl_->activeEngine; }
const Decision& Session::decision() const { return impl_->decision; }
const LayoutTarget& Session::targetLayout() const { return impl_->target; }
bool Session::decoderPreparing() const { return impl_->decoder && impl_->decoder->isPreparing(); }
std::string Session::decoderPreparingStatus() const {
  return impl_->decoder ? impl_->decoder->preparingStatus() : std::string();
}
std::string Session::decoderError() const {
  return impl_->decoder ? impl_->decoder->lastError() : std::string();
}
int64_t Session::positionUs() const { return impl_->positionUs(); }
int64_t Session::durationUs() const { return impl_->durationUs; }

SessionStats Session::stats() const {
  std::lock_guard<std::mutex> g(impl_->cbMutex);
  SessionStats st = impl_->statsData;
  st.framesUnderrun = impl_->underruns.load(std::memory_order_relaxed);
  st.framesRendered = static_cast<uint64_t>(std::max<int64_t>(0, impl_->framesDecoded.load(std::memory_order_relaxed)));
  return st;
}

const MeterFrame& Session::lastMeterFrame() const { return impl_->lastFrame; }

} // namespace ic