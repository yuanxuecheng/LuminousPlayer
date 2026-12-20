#include "lp/openjoc_stream_decoder.h"

#include "ic/layout.h"
#include "lp/ffmpeg_cli_decoder.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(LP_HAVE_OPENJOC_CAPI) && LP_HAVE_OPENJOC_CAPI
#include "openjoc.h"
#define LP_OJ_STREAM 1
#else
#define LP_OJ_STREAM 0
#endif

namespace lp {
namespace {

constexpr int64_t kNoPendingSeek = -2;
constexpr int64_t kSeekPrerollUs = 500000; // seek 预卷 0.5 s，让 JOC 元数据/相位重建进入稳态
constexpr int kMaxSkippedAccessUnits = 64;
constexpr size_t kMaxAuBytes = 8192;       // E-AC-3 frmsiz 最大 4096 B，留冗余防误同步

#ifdef _WIN32
std::wstring toWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
#endif

bool isSupportedPreset(const std::string& p) {
  return p == "2.0" || p == "5.1" || p == "7.1" || p == "5.1.4" || p == "7.1.4" || p == "9.1.6";
}

std::string inferPreset(int channels) {
  switch (channels) {
    case 2: return "2.0";
    case 6: return "5.1";
    case 8: return "7.1";
    case 10: return "5.1.4";
    case 12: return "7.1.4";
    case 16: return "9.1.6";
    default: return {};
  }
}

// OpenJOC / BS.2051 标签 → 本工程 ic::LayoutTarget 规范声道名。
// OpenJOC 7.1.4 语义顺序：FL FR FC LFE BL BR SL SR TFL TFR TBL TBR
// 本工程 7.1.4 规范顺序：L  R  C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr
const char* icNameForOpenJocLabel(const char* label) {
  if (!label) return nullptr;
  if (std::strcmp(label, "FL") == 0) return "L";
  if (std::strcmp(label, "FR") == 0) return "R";
  if (std::strcmp(label, "FC") == 0) return "C";
  if (std::strcmp(label, "LFE") == 0 || std::strcmp(label, "LFE1") == 0) return "LFE";
  if (std::strcmp(label, "SL") == 0) return "Ls";
  if (std::strcmp(label, "SR") == 0) return "Rs";
  if (std::strcmp(label, "BL") == 0) return "Lb";
  if (std::strcmp(label, "BR") == 0) return "Rb";
  if (std::strcmp(label, "WL") == 0) return "Lw";
  if (std::strcmp(label, "WR") == 0) return "Rw";
  if (std::strcmp(label, "TFL") == 0) return "Ltf";
  if (std::strcmp(label, "TFR") == 0) return "Rtf";
  if (std::strcmp(label, "TSL") == 0) return "Ltm";
  if (std::strcmp(label, "TSR") == 0) return "Rtm";
  if (std::strcmp(label, "TBL") == 0) return "Ltr";
  if (std::strcmp(label, "TBR") == 0) return "Rtr";
  return nullptr;
}

#if LP_OJ_STREAM
const char* statusName(openjoc_status s) {
  switch (s) {
    case OPENJOC_STATUS_OK: return "OK";
    case OPENJOC_STATUS_NEED_MORE_INPUT: return "NEED_MORE_INPUT";
    case OPENJOC_STATUS_FRAME_AVAILABLE: return "FRAME_AVAILABLE";
    case OPENJOC_STATUS_END_OF_STREAM: return "END_OF_STREAM";
    case OPENJOC_STATUS_OUTPUT_PENDING: return "OUTPUT_PENDING";
    case OPENJOC_STATUS_UNSUPPORTED: return "UNSUPPORTED";
    case OPENJOC_STATUS_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case OPENJOC_STATUS_DECODE_ERROR: return "DECODE_ERROR";
    case OPENJOC_STATUS_RENDER_ERROR: return "RENDER_ERROR";
    case OPENJOC_STATUS_FORMAT_CHANGED: return "FORMAT_CHANGED";
    case OPENJOC_STATUS_REQUIRE_RESET: return "REQUIRE_RESET";
    case OPENJOC_STATUS_NOT_JOC: return "NOT_JOC";
    case OPENJOC_STATUS_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
    case OPENJOC_STATUS_EXTERNAL_ERROR: return "EXTERNAL_ERROR";
  }
  return "UNKNOWN";
}
#endif

} // namespace

struct OpenJocStreamDecoder::State {
  std::string ffmpegExe;
  std::string path;
  int streamIndex = -1;
  double durationSec = 0.0;
  std::string preset;

  int srcChannels = 0;
  int srcRate = 48000;
  int outChannels = 0;
  std::vector<int> outFromSrc; // [outCh] = OpenJOC 源通道下标

#if LP_OJ_STREAM
  openjoc_stream_decoder* dec = nullptr;
#endif

  // ffmpeg 输出 → 按 E-AC-3 同步字切出的完整访问单元
  std::vector<uint8_t> raw;
  std::deque<std::vector<uint8_t>> aus;
  size_t totalAus = 0;

  // 已按规范顺序重排、仍为交织 float 的 PCM
  std::vector<float> fifo;
  size_t fifoPos = 0;
  int64_t skipRemaining = 0;

  bool pipeEof = false;
  bool eos = false;
  bool fatal = false;
  bool liveDiagDone = false;
  std::string err;
  std::string log;
  size_t firstFrameMs = 0;
  std::chrono::steady_clock::time_point streamStartTime;

  std::atomic<int64_t> pendingSeek{kNoPendingSeek};

#ifdef _WIN32
  HANDLE pipe = nullptr;
  HANDLE proc = nullptr;
#else
  std::FILE* pipe = nullptr;
#endif

  size_t fifoAvailable() const {
    const size_t ch = static_cast<size_t>(std::max(1, outChannels));
    return fifoPos <= fifo.size() ? (fifo.size() - fifoPos) / ch : 0;
  }

  void appendLog(const std::string& line) {
    if (!line.empty()) log += line + "\n";
  }

  void syncDiagLog(OpenJocStreamDecoder& owner) {
    std::lock_guard<std::mutex> lk(owner.diag_->m);
    owner.diag_->log = log;
    owner.diag_->skippedAccessUnits = owner.skipped_.load(std::memory_order_relaxed);
    owner.diag_->sanitized = owner.skipped_.load(std::memory_order_relaxed) > 0;
  }

  void clearStreamState() {
    raw.clear();
    aus.clear();
    fifo.clear();
    fifoPos = 0;
    skipRemaining = 0;
    pipeEof = false;
    eos = false;
    fatal = false;
    liveDiagDone = false;
    firstFrameMs = 0;
    err.clear();
  }

  void stopProcess() {
#ifdef _WIN32
    if (pipe) {
      CloseHandle(pipe);
      pipe = nullptr;
    }
    if (proc) {
      HANDLE h = proc;
      proc = nullptr;
      if (WaitForSingleObject(h, 200) == WAIT_TIMEOUT) {
        TerminateProcess(h, 1);
        WaitForSingleObject(h, 500);
      }
      CloseHandle(h);
    }
#else
    if (pipe) {
      std::FILE* f = pipe;
      pipe = nullptr;
      pclose(f);
    }
#endif
  }

#if LP_OJ_STREAM
  bool createDecoder(std::string& outDescriptor) {
    openjoc_decoder_config cfg;
    openjoc_status s = openjoc_decoder_config_init_v1_7(&cfg);
    if (s != OPENJOC_STATUS_OK) {
      err = std::string("openjoc_decoder_config_init_v1_7: ") + statusName(s);
      return false;
    }
    cfg.render_mode = OPENJOC_RENDER_SPEAKER;
    cfg.speaker_layout = preset.c_str();
    cfg.validation_profile = OPENJOC_VALIDATION_AUTO;
    openjoc_stream_decoder* d = nullptr;
    s = openjoc_stream_decoder_create(&cfg, &d);
    if (s != OPENJOC_STATUS_OK || !d) {
      err = std::string("openjoc_stream_decoder_create: ") + statusName(s);
      if (d) {
        const char* le = openjoc_stream_decoder_last_error(d);
        if (le && *le) err += std::string(" · ") + le;
        openjoc_stream_decoder_destroy(d);
      }
      return false;
    }
    dec = d;
    const char* desc = openjoc_stream_decoder_get_config_descriptor(dec);
    outDescriptor = desc ? desc : "";
    return true;
  }

  void updateDiag(OpenJocStreamDecoder& owner, bool finalPass) {
    openjoc_live_inspection_snapshot snap{};
    snap.struct_size = sizeof(snap);
    std::string profile, carriers, programmeLayout, compat, kind;
    bool haveSnap = dec && openjoc_stream_decoder_get_live_inspection_snapshot(dec, &snap) == OPENJOC_STATUS_OK;
    if (haveSnap) {
      profile = snap.profile_display_name;
      carriers = snap.reconstruction_carriers;
      programmeLayout = snap.programme_layout;
      compat = snap.deployed_compatibility;
      kind = snap.inspection_kind;
    }
    std::ostringstream ss;
    ss << "OpenJOC C ABI " << OPENJOC_ABI_VERSION_MAJOR << "." << OPENJOC_ABI_VERSION_MINOR << " 流式实时解码";
    ss << " · 布局 " << preset;
    if (!profile.empty()) ss << " · " << profile;
    if (!programmeLayout.empty()) ss << " · 节目布局 " << programmeLayout;
    if (!carriers.empty()) ss << " · 重建载波 " << carriers;
    if (!compat.empty()) ss << " · 兼容性 " << compat;
    const int skip = owner.skipped_.load(std::memory_order_relaxed);
    if (skip > 0) ss << " · 跳过 " << skip << " 个异常 OAMD 访问单元";
    if (finalPass) ss << " · 共 " << owner.emittedFrames_.load(std::memory_order_relaxed) << " 帧";

    std::lock_guard<std::mutex> lk(owner.diag_->m);
    // OpenJOC 0.22.1 默认配置下物理扬声器渲染为兼容/相位重建（5.X + Phase）时，
    // 如实标注 compatibility；不把兼容渲染冒充对象坐标声像。
    owner.diag_->renderMode = "compatibility";
    owner.diag_->summary = ss.str();
    owner.diag_->log = log;
    owner.diag_->skippedAccessUnits = skip;
    owner.diag_->sanitized = skip > 0;
    owner.diag_->realtime = true;
    if (finalPass && haveSnap) {
      std::vector<char> js(16384, 0);
      size_t need = 0;
      if (openjoc_stream_decoder_copy_live_inspection_json(dec, js.data(), js.size(), &need) == OPENJOC_STATUS_OK)
        owner.diag_->log += std::string("live_inspection_json: ") + js.data() + "\n";
    }
  }

  bool appendFrame(const openjoc_pcm_frame& f, OpenJocStreamDecoder& owner) {
    if (!f.data || f.sample_count == 0 || static_cast<int>(f.channel_count) < srcChannels || outChannels <= 0)
      return true;
    size_t start = 0;
    if (skipRemaining > 0) {
      const size_t drop = static_cast<size_t>(std::min<int64_t>(skipRemaining, static_cast<int64_t>(f.sample_count)));
      start = drop;
      skipRemaining -= static_cast<int64_t>(drop);
      if (start >= f.sample_count) return true;
    }
    const size_t srcCh = static_cast<size_t>(f.channel_count);
    const size_t addSamples = f.sample_count - start;
    const size_t oldSize = fifo.size();
    // 直接 resize + 指针写入，避免逐采样 push_back 在 Debug 构建中的巨大开销
    fifo.resize(oldSize + addSamples * static_cast<size_t>(outChannels));
    float* dst = fifo.data() + oldSize;
    for (size_t i = 0; i < addSamples; ++i) {
      const float* row = f.data + (start + i) * srcCh;
      float* out = dst + i * static_cast<size_t>(outChannels);
      for (int o = 0; o < outChannels; ++o)
        out[o] = row[static_cast<size_t>(outFromSrc[static_cast<size_t>(o)])];
    }
    owner.emittedFrames_.fetch_add(1, std::memory_order_relaxed);
    if (firstFrameMs == 0) {
      firstFrameMs = static_cast<size_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now() - streamStartTime)
                                             .count()) +
                     1;
      appendLog("first_output_frame after " + std::to_string(firstFrameMs) + " ms · samples=" +
                std::to_string(f.sample_count) + " ch=" + std::to_string(f.channel_count) + " · aus_fed=" +
                std::to_string(totalAus));
    }
    if (!liveDiagDone) {
      liveDiagDone = true;
      updateDiag(owner, false);
    }
    return true;
  }

  void receiveAll(OpenJocStreamDecoder& owner, bool finalPass) {
    if (!dec) return;
    for (int guard = 0; guard < 64; ++guard) {
      if (owner.cancel_.load(std::memory_order_acquire)) return;
      openjoc_pcm_frame f{};
      f.struct_size = sizeof(f);
      openjoc_status r = openjoc_stream_decoder_receive_frame(dec, &f);
      if (r == OPENJOC_STATUS_FRAME_AVAILABLE) {
        appendFrame(f, owner);
        continue;
      }
      if (r == OPENJOC_STATUS_OUTPUT_PENDING) {
        if (!finalPass) return; // 常规喂流：等待更多输入
        openjoc_stream_decoder_drain(dec);
        continue;
      }
      if (r == OPENJOC_STATUS_NEED_MORE_INPUT || r == OPENJOC_STATUS_OK || r == OPENJOC_STATUS_END_OF_STREAM)
        return;
      appendLog(std::string("receive_frame: ") + statusName(r) + " · " +
                (openjoc_stream_decoder_last_error(dec) ? openjoc_stream_decoder_last_error(dec) : ""));
      if (r == OPENJOC_STATUS_REQUIRE_RESET) {
        openjoc_status rs = openjoc_stream_decoder_reset(dec);
        appendLog(std::string("auto reset: ") + statusName(rs));
      }
      return;
    }
  }

  bool feedAu(const std::vector<uint8_t>& au, OpenJocStreamDecoder& owner) {
    if (!dec) {
      fatal = true;
      err = "OpenJOC 流式解码器未初始化";
      return false;
    }
    const uint64_t auNo = static_cast<uint64_t>(totalAus);
    openjoc_status s = openjoc_stream_decoder_send_chunk(dec, au.data(), au.size(), OPENJOC_NO_PTS, 0);
    if (s == OPENJOC_STATUS_OK || s == OPENJOC_STATUS_NEED_MORE_INPUT || s == OPENJOC_STATUS_FRAME_AVAILABLE ||
        s == OPENJOC_STATUS_OUTPUT_PENDING) {
      receiveAll(owner, false);
      return true;
    }
    const char* le = openjoc_stream_decoder_last_error(dec);
    const std::string emsg = le ? le : "";
    const int skippedNow = owner.skipped_.fetch_add(1, std::memory_order_relaxed) + 1;
    appendLog("AU #" + std::to_string(auNo) + " send=" + statusName(s) + " · " + emsg + " → reset & skip");
    if (skippedNow > kMaxSkippedAccessUnits) {
      fatal = true;
      err = "异常 OAMD/解码错误访问单元超过上限（" + std::to_string(skippedNow) + " 个）：" + emsg;
      return false;
    }
    openjoc_status rs = openjoc_stream_decoder_reset(dec);
    if (rs != OPENJOC_STATUS_OK) {
      openjoc_status fl = openjoc_stream_decoder_flush(dec);
      appendLog(std::string("reset=") + statusName(rs) + " flush=" + statusName(fl));
      if (fl != OPENJOC_STATUS_OK) {
        fatal = true;
        err = "OpenJOC reset/flush 失败：" + emsg;
        return false;
      }
    } else {
      appendLog("reset=" + std::string(statusName(rs)));
    }
    syncDiagLog(owner);
    return true;
  }

  void parseAus() {
    size_t i = 0;
    const size_t n = raw.size();
    while (true) {
      while (i + 1 < n && !(raw[i] == 0x0B && raw[i + 1] == 0x77)) ++i;
      if (i + 4 > n) break;
      const unsigned words = (((static_cast<unsigned>(raw[i + 2]) & 0x07u) << 8) | raw[i + 3]) + 1u;
      const size_t len = static_cast<size_t>(words) * 2u;
      if (len < 10 || len > kMaxAuBytes) {
        i += 2;
        continue;
      }
      if (i + len > n) break;
      aus.emplace_back(raw.begin() + static_cast<std::ptrdiff_t>(i), raw.begin() + static_cast<std::ptrdiff_t>(i + len));
      ++totalAus;
      i += len;
    }
    if (i >= n)
      raw.clear();
    else
      raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(i));
  }

  void finalize(OpenJocStreamDecoder& owner) {
    if (eos) return;
    if (owner.cancel_.load(std::memory_order_acquire)) {
      eos = true;
      return;
    }
    if (!dec) {
      fatal = true;
      eos = true;
      return;
    }
    openjoc_status ds = openjoc_stream_decoder_drain(dec);
    appendLog(std::string("drain=") + statusName(ds));
    if (ds == OPENJOC_STATUS_OK || ds == OPENJOC_STATUS_FRAME_AVAILABLE || ds == OPENJOC_STATUS_END_OF_STREAM) {
      receiveAll(owner, true);
      // 收尾阶段可能还残留最后几帧：再收几轮直到 END/NEED_MORE_INPUT
      for (int round = 0; round < 4; ++round) {
        openjoc_pcm_frame f{};
        f.struct_size = sizeof(f);
        openjoc_status r = openjoc_stream_decoder_receive_frame(dec, &f);
        if (r == OPENJOC_STATUS_FRAME_AVAILABLE) {
          appendFrame(f, owner);
          continue;
        }
        if (r == OPENJOC_STATUS_OUTPUT_PENDING) {
          openjoc_stream_decoder_drain(dec);
          continue;
        }
        break;
      }
    } else {
      appendLog(std::string("drain error: ") + statusName(ds) + " · " +
                (openjoc_stream_decoder_last_error(dec) ? openjoc_stream_decoder_last_error(dec) : ""));
    }
    if (totalAus == 0) {
      fatal = true;
      err = "ffmpeg 未输出 E-AC-3 访问单元（输入可能不是 E-AC-3/JOC 或解复用失败）";
    } else if (owner.emittedFrames_.load(std::memory_order_relaxed) == 0 && !owner.cancel_.load()) {
      fatal = true;
      if (err.empty()) err = "OpenJOC 流式解码未产生任何 PCM 帧";
    }
    appendLog("eof · aus=" + std::to_string(totalAus) + " frames=" +
              std::to_string(owner.emittedFrames_.load(std::memory_order_relaxed)) + " skipped=" +
              std::to_string(owner.skipped_.load(std::memory_order_relaxed)));
    eos = true;
    updateDiag(owner, true);
  }
#endif

  bool startProcess(int64_t startUs) {
    stopProcess();
    if (ffmpegExe.empty()) {
      err = "ffmpeg executable not found (set LP_FFMPEG)";
      return false;
    }
    const std::string mapArg = streamIndex >= 0 ? ("0:" + std::to_string(streamIndex)) : std::string("0:a:0");
    std::string cmd = "\"" + ffmpegExe + "\" -nostdin -hide_banner -loglevel error -y ";
    if (startUs > 0) {
      char b[64];
      std::snprintf(b, sizeof b, "%.6f", static_cast<double>(startUs) / 1e6);
      cmd += "-ss " + std::string(b) + " ";
    }
    cmd += "-i \"" + path + "\" -map " + mapArg + " -vn -sn -dn -c:a copy -f eac3 pipe:1";
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 1 << 20)) {
      err = "CreatePipe failed";
      return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::wstring wcmd = toWide(cmd);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hNul;
    si.hStdOutput = hWrite;
    si.hStdError = hNul;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE && hNul != nullptr) CloseHandle(hNul);
    if (!ok) {
      CloseHandle(hRead);
      err = "failed to launch ffmpeg";
      return false;
    }
    CloseHandle(pi.hThread);
    pipe = hRead;
    proc = pi.hProcess;
#else
    pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
      err = "failed to launch ffmpeg";
      return false;
    }
    const int fd = fileno(pipe);
    const int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
#endif
    streamStartTime = std::chrono::steady_clock::now();
    appendLog("ffmpeg eac3 demux started · startUs=" + std::to_string(startUs) + " · stream=" + mapArg);
    return true;
  }

  int readPipeBytes(uint8_t* buf, size_t maxBytes, OpenJocStreamDecoder& owner) {
    if (maxBytes == 0) return 0;
#ifdef _WIN32
    for (;;) {
      if (owner.cancel_.load(std::memory_order_acquire)) return -1;
      if (!pipe) return 0;
      DWORD avail = 0;
      if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) return 0; // 管道关闭 → EOF
      if (avail > 0) {
        const DWORD want = static_cast<DWORD>(std::min<size_t>(maxBytes, avail));
        DWORD got = 0;
        if (!ReadFile(pipe, buf, want, &got, nullptr)) return 0;
        if (got == 0) return 0;
        return static_cast<int>(got);
      }
      const bool procDone = proc && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0;
      if (procDone) {
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) return 0;
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
#else
    for (;;) {
      if (owner.cancel_.load(std::memory_order_acquire)) return -1;
      if (!pipe) return 0;
      const size_t got = std::fread(buf, 1, maxBytes, pipe);
      if (got > 0) return static_cast<int>(got);
      if (std::ferror(pipe)) {
        clearerr(pipe);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      if (std::feof(pipe)) return 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
#endif
  }

  bool applyPendingStart(int64_t reqUs, OpenJocStreamDecoder& owner) {
    stopProcess();
    clearStreamState();
#if LP_OJ_STREAM
    if (!dec) {
      std::string desc;
      if (!createDecoder(desc)) {
        fatal = true;
        return false;
      }
    } else {
      openjoc_status rs = openjoc_stream_decoder_reset(dec);
      if (rs != OPENJOC_STATUS_OK) {
        appendLog(std::string("seek reset=") + statusName(rs) + " → recreate decoder");
        openjoc_stream_decoder_destroy(dec);
        dec = nullptr;
        std::string desc;
        if (!createDecoder(desc)) {
          fatal = true;
          return false;
        }
      }
    }
#endif
    if (reqUs < 0) reqUs = 0;
    const int64_t startUs = reqUs > 0 ? std::max<int64_t>(0, reqUs - kSeekPrerollUs) : 0;
    const int64_t skipUs = reqUs - startUs;
    skipRemaining = static_cast<int64_t>(std::llround(static_cast<double>(skipUs) * owner.sampleRate_ / 1e6));
    if (!startProcess(startUs)) {
      fatal = true;
      return false;
    }
    appendLog("apply seek · targetUs=" + std::to_string(reqUs) + " ffmpegStartUs=" + std::to_string(startUs) +
              " skipSamples=" + std::to_string(skipRemaining));
    syncDiagLog(owner);
    return true;
  }

  // 返回：1=有进展（可能已有 PCM 或已读入数据并继续），0=正常到 EOF，-1=致命错误
  int pump(OpenJocStreamDecoder& owner) {
    if (owner.cancel_.load(std::memory_order_acquire)) {
      eos = true;
      return 0;
    }
    if (fatal) return -1;
    for (;;) {
      if (owner.cancel_.load(std::memory_order_acquire)) {
        eos = true;
        return 0;
      }
      if (!aus.empty()) {
        std::vector<uint8_t> au = std::move(aus.front());
        aus.pop_front();
#if LP_OJ_STREAM
        if (!feedAu(au, owner)) return -1;
#else
        fatal = true;
        return -1;
#endif
        if (fifoAvailable() > 0) return 1;
        continue;
      }
      uint8_t buf[16384];
      const int r = readPipeBytes(buf, sizeof(buf), owner);
      if (r > 0) {
        raw.insert(raw.end(), buf, buf + r);
        parseAus();
        continue;
      }
      if (r == 0) {
        pipeEof = true;
#if LP_OJ_STREAM
        finalize(owner);
#else
        eos = true;
        fatal = true;
#endif
        return fatal ? -1 : 0;
      }
      if (owner.cancel_.load(std::memory_order_acquire)) {
        eos = true;
        return 0;
      }
      err = "读取 ffmpeg 输出失败";
      fatal = true;
      return -1;
    }
  }
};

OpenJocStreamDecoder::OpenJocStreamDecoder(std::string ffmpegExe) : diag_(std::make_shared<OpenJocDiagnostics>()) {
  st_ = std::make_shared<State>();
  if (ffmpegExe.empty()) ffmpegExe = FfmpegCliDecoder::locateFfmpeg();
  st_->ffmpegExe = std::move(ffmpegExe);
}

OpenJocStreamDecoder::~OpenJocStreamDecoder() {
  cancel_.store(true, std::memory_order_release);
  if (!st_) return;
  st_->stopProcess();
#if LP_OJ_STREAM
  if (st_->dec) {
    openjoc_stream_decoder_destroy(st_->dec);
    st_->dec = nullptr;
  }
#endif
}

bool OpenJocStreamDecoder::supported() noexcept { return LP_OJ_STREAM != 0; }

bool OpenJocStreamDecoder::open(const ic::MediaInfo& info, const ic::TrackInfo& track,
                                const ic::LayoutTarget& target) {
  cancel_.store(false, std::memory_order_release);
  skipped_.store(0, std::memory_order_relaxed);
  emittedFrames_.store(0, std::memory_order_relaxed);
  err_.clear();
  layout_ = ic::LayoutTarget{};
  if (!st_) st_ = std::make_shared<State>();
  if (st_->ffmpegExe.empty()) st_->ffmpegExe = FfmpegCliDecoder::locateFfmpeg();
  st_->err.clear();
  st_->log.clear();
  st_->pendingSeek.store(kNoPendingSeek, std::memory_order_release);

  {
    std::lock_guard<std::mutex> lk(diag_->m);
    diag_->openjocExe = "OpenJOC C ABI 流式解码库（进程内动态库）";
    diag_->ffmpegExe = st_->ffmpegExe;
    diag_->renderMode = "compatibility";
    diag_->summary = "OpenJOC 流式实时解码（兼容/相位重建渲染）";
    diag_->log.clear();
    diag_->cachePath.clear();
    diag_->fromCache = false;
    diag_->sanitized = false;
    diag_->skippedAccessUnits = 0;
    diag_->realtime = true;
  }

#if !LP_OJ_STREAM
  err_ = "OpenJOC C ABI 流式解码库未编译进当前构建（LP_HAVE_OPENJOC_CAPI=0）";
  st_->err = err_;
  return false;
#else
  if (st_->ffmpegExe.empty()) {
    err_ = "ffmpeg executable not found (set LP_FFMPEG)";
    st_->err = err_;
    return false;
  }
  std::string preset = target.name;
  if (!isSupportedPreset(preset)) preset = inferPreset(target.channelCount());
  if (preset.empty()) {
    err_ = "当前目标布局不受 OpenJOC 流式解码支持（支持 2.0 / 5.1 / 7.1 / 5.1.4 / 7.1.4 / 9.1.6）";
    st_->err = err_;
    return false;
  }
  st_->preset = preset;
  st_->path = info.path;
  st_->streamIndex = static_cast<int>(track.streamIndex);
  st_->durationSec = track.durationSec > 0.0 ? track.durationSec : info.durationSec;

  if (st_->dec) {
    openjoc_stream_decoder_destroy(st_->dec);
    st_->dec = nullptr;
  }
  std::string desc;
  if (!st_->createDecoder(desc)) {
    err_ = "OpenJOC 流式解码器初始化失败：" + st_->err;
    return false;
  }
  openjoc_output_info oi{};
  oi.struct_size = sizeof(oi);
  openjoc_status os = openjoc_stream_decoder_get_output_info(st_->dec, &oi);
  if (os != OPENJOC_STATUS_OK || oi.channel_count == 0) {
    err_ = std::string("openjoc_stream_decoder_get_output_info: ") + statusName(os);
    st_->err = err_;
    return false;
  }
  st_->srcChannels = static_cast<int>(oi.channel_count);
  st_->srcRate = static_cast<int>(oi.sample_rate ? oi.sample_rate : 48000);
  sampleRate_ = st_->srcRate;
  durationSec_ = st_->durationSec;
  layout_ = ic::makeBuiltinLayout(preset);
  st_->outChannels = layout_.channelCount();
  st_->outFromSrc.assign(static_cast<size_t>(st_->outChannels), -1);
  st_->fifo.reserve(6250 * static_cast<size_t>(st_->outChannels));

  // 按通道语义标签映射：OpenJOC 的 BL/BR/SL/SR 与本工程 Lb/Rb/Ls/Rs 顺序不同，绝不按序号硬搬。
  std::vector<std::string> srcNames;
  std::ostringstream labels;
  for (int c = 0; c < st_->srcChannels; ++c) {
    const char* lb = openjoc_stream_decoder_get_channel_label(st_->dec, static_cast<size_t>(c));
    labels << (c ? " " : "") << (lb ? lb : "?");
    const char* mapped = icNameForOpenJocLabel(lb);
    srcNames.emplace_back(mapped ? mapped : (lb ? lb : ""));
  }
  for (int out = 0; out < st_->outChannels; ++out) {
    const std::string& want = layout_.speakers[static_cast<size_t>(out)].name;
    for (int src = 0; src < st_->srcChannels; ++src) {
      if (srcNames[static_cast<size_t>(src)] == want) {
        st_->outFromSrc[static_cast<size_t>(out)] = src;
        break;
      }
    }
    if (st_->outFromSrc[static_cast<size_t>(out)] < 0) {
      err_ = "OpenJOC 输出标签 [" + labels.str() + "] 无法映射到布局 " + preset + " 的声道 " + want;
      st_->err = err_;
      return false;
    }
  }
  st_->appendLog("OpenJOC C ABI " + std::to_string(OPENJOC_ABI_VERSION_MAJOR) + "." +
                 std::to_string(OPENJOC_ABI_VERSION_MINOR) + " · stream decoder created");
  st_->appendLog("layout=" + preset + " srcLabels=[" + labels.str() + "] srcRate=" + std::to_string(st_->srcRate) +
                 " latencySamples=" + std::to_string(static_cast<unsigned long long>(oi.latency_samples)) +
                 " descriptor=" + desc);
  st_->syncDiagLog(*this);
  st_->updateDiag(*this, false);
  st_->pendingSeek.store(0, std::memory_order_release); // 首次 readFrames 自动从 0 开始
  return true;
#endif
}

int OpenJocStreamDecoder::readFrames(float* const* planar, int maxFrames) {
  if (!st_ || !planar || maxFrames <= 0 || !supported()) return -1;
  // 取走控制线程设置的定位请求（Session 会在 join 解码线程后才调用 seek）
  const int64_t req = st_->pendingSeek.exchange(kNoPendingSeek, std::memory_order_acq_rel);
  if (req != kNoPendingSeek) {
    if (!st_->applyPendingStart(req, *this)) {
      err_ = st_->err;
      return -1;
    }
  }
  if (!st_->dec) {
    err_ = "decoder not open";
    return -1;
  }
  const int C = st_->outChannels;
  int produced = 0;
  for (;;) {
    if (st_->fifoAvailable() > 0) {
      const size_t avail = st_->fifoAvailable();
      const int take = static_cast<int>(std::min<size_t>(avail, static_cast<size_t>(maxFrames - produced)));
      for (int i = 0; i < take; ++i) {
        const size_t base = st_->fifoPos + static_cast<size_t>(i) * static_cast<size_t>(C);
        for (int c = 0; c < C; ++c)
          if (planar[c]) planar[c][produced + i] = st_->fifo[base + static_cast<size_t>(c)];
      }
      produced += take;
      st_->fifoPos += static_cast<size_t>(take) * static_cast<size_t>(C);
      if (st_->fifoPos >= st_->fifo.size()) {
        st_->fifo.clear();
        st_->fifoPos = 0;
      }
      if (produced >= maxFrames) return produced;
      continue;
    }
    if (st_->eos) return produced; // 0 = EOF
    if (st_->fatal) {
      err_ = st_->err;
      return produced > 0 ? produced : -1;
    }
    const int r = st_->pump(*this);
    if (r < 0) {
      err_ = st_->err.empty() ? "OpenJOC 流式解码失败" : st_->err;
      return produced > 0 ? produced : -1;
    }
    if (r == 0) {
      if (st_->fatal) {
        err_ = st_->err;
        return produced > 0 ? produced : -1;
      }
      return produced; // 0 = EOF（或已取消）
    }
  }
}

void OpenJocStreamDecoder::seek(int64_t ptsUs) {
  if (!st_) return;
  if (ptsUs < 0) ptsUs = 0;
  st_->pendingSeek.store(ptsUs, std::memory_order_release);
}

} // namespace lp