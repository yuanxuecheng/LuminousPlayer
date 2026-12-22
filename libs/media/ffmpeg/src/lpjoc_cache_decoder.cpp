#include "lp/lpjoc_cache_decoder.h"

#include "lp/ffmpeg_cli_decoder.h"
#include "lpjoc/lp_joc_decoder.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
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
#include <share.h>
#else
#include <sys/wait.h>
#endif

namespace lp {
namespace {

namespace fs = std::filesystem;

fs::path pathFromUtf8(const std::string& s) {
  return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}
std::string pathToUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}
bool fileExists(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}
uint64_t fileSizeOf(const fs::path& p) {
  std::error_code ec;
  const auto sz = fs::file_size(p, ec);
  return ec ? 0 : static_cast<uint64_t>(sz);
}
std::string fnv1aHex(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  char buf[32];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
  return buf;
}
std::string trimTail(std::string s, size_t maxLen = 400) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
  if (s.size() > maxLen) s = s.substr(0, maxLen) + "...";
  return s;
}
std::string readTextFile(const fs::path& p, size_t maxBytes = 64u << 10) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return {};
  std::string s;
  s.resize(maxBytes);
  f.read(s.data(), static_cast<std::streamsize>(maxBytes));
  s.resize(static_cast<size_t>(f.gcount()));
  return s;
}
fs::path makeWorkDir(const std::string& tag) {
  std::error_code ec;
  const fs::path base = fs::temp_directory_path(ec);
  const fs::path dir = base / ("lpjoc_" + tag + "_" +
                               std::to_string(static_cast<unsigned long long>(
                                   std::chrono::steady_clock::now().time_since_epoch().count())));
  fs::create_directories(dir, ec);
  return dir;
}

#ifdef _WIN32
std::wstring toWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(std::max(0, n)), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
std::wstring quoteWinArg(const std::wstring& a) {
  if (a.empty()) return L"\"\"";
  if (a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring r = L"\"";
  for (size_t i = 0; i < a.size(); ++i) {
    size_t bs = 0;
    while (i < a.size() && a[i] == L'\\') { ++bs; ++i; }
    if (i == a.size()) { r.append(bs * 2, L'\\'); break; }
    if (a[i] == L'"') { r.append(bs * 2 + 1, L'\\'); r.push_back(L'"'); }
    else { r.append(bs, L'\\'); r.push_back(a[i]); }
  }
  r.push_back(L'"');
  return r;
}
FILE* openSharedRead(const fs::path& p) {
  return _wfsopen(p.c_str(), L"rb", _SH_DENYNO);
}
FILE* openSharedWrite(const fs::path& p) {
  return _wfsopen(p.c_str(), L"w+b", _SH_DENYNO);
}
int64_t seek64(FILE* f, int64_t off, int origin) { return _fseeki64(f, off, origin); }
#else
FILE* openSharedRead(const fs::path& p) { return std::fopen(p.c_str(), "rb"); }
FILE* openSharedWrite(const fs::path& p) { return std::fopen(p.c_str(), "w+b"); }
int64_t seek64(FILE* f, int64_t off, int origin) { return fseeko(f, off, origin); }
#endif

void writeWavHeader(uint8_t* h, uint32_t dataBytes) {
  auto u32 = [&](size_t o, uint32_t v) {
    h[o] = uint8_t(v & 0xff); h[o + 1] = uint8_t((v >> 8) & 0xff);
    h[o + 2] = uint8_t((v >> 16) & 0xff); h[o + 3] = uint8_t((v >> 24) & 0xff);
  };
  auto u16 = [&](size_t o, uint16_t v) {
    h[o] = uint8_t(v & 0xff); h[o + 1] = uint8_t((v >> 8) & 0xff);
  };
  std::memcpy(h, "RIFF", 4);
  u32(4, 36u + dataBytes);
  std::memcpy(h + 8, "WAVE", 4);
  std::memcpy(h + 12, "fmt ", 4);
  u32(16, 16);
  u16(20, 3);       // IEEE float
  u16(22, 12);      // channels
  u32(24, 48000);   // sample rate
  u32(28, 48000u * 12u * 4u);
  u16(32, 12 * 4);  // blockAlign
  u16(34, 32);      // bits
  std::memcpy(h + 36, "data", 4);
  u32(40, dataBytes);
}

// 校验缓存 WAV 的 44 字节头（本后端自写格式：float32 / 12ch / 48000 / data@44）。
bool validateHeader(const uint8_t* h, size_t n) {
  if (n < 44) return false;
  if (std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0 ||
      std::memcmp(h + 12, "fmt ", 4) != 0 || std::memcmp(h + 36, "data", 4) != 0)
    return false;
  auto u16 = [&](size_t o) { return uint16_t(h[o]) | (uint16_t(h[o + 1]) << 8); };
  auto u32 = [&](size_t o) {
    return uint32_t(h[o]) | (uint32_t(h[o + 1]) << 8) | (uint32_t(h[o + 2]) << 16) |
           (uint32_t(h[o + 3]) << 24);
  };
  return u16(20) == 3 && u16(22) == 12 && u32(24) == 48000u && u16(32) == 48 && u16(34) == 32;
}

// lpjoc 输出通道顺序 → ic::LayoutTarget(7.1.4) 规范槽位：
//   lpjoc: FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR
//   ic:    L  R  C  LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr
const int kLpjocToIc714[12] = {0, 1, 2, 3, 6, 7, 4, 5, 8, 9, 10, 11};

// 诊断日志：仅当 LP_JOC_DEBUG 或 LP_VIDEO_DEBUG 设置时追加到 %TEMP%\lpjoc_debug.log。
bool jdbgEnabled() {
  static const bool en = (std::getenv("LP_JOC_DEBUG") != nullptr) || (std::getenv("LP_VIDEO_DEBUG") != nullptr);
  return en;
}
double jNowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void jdbg(const char* fmt, ...) {
  if (!jdbgEnabled()) return;
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
#ifdef _WIN32
  const char* tmp = std::getenv("TEMP");
  const std::string path = (tmp && *tmp ? std::string(tmp) : std::string(".")) + "\\lpjoc_debug.log";
#else
  const std::string path = "/tmp/lpjoc_debug.log";
#endif
  std::FILE* f = std::fopen(path.c_str(), "ab");
  if (!f) return;
  std::fprintf(f, "%.1f %s\n", jNowMs(), msg);
  std::fclose(f);
}

} // namespace

struct LpJocCacheDecoder::State {
  enum class Phase { Idle, Preparing, Ready, Failed, Cancelled };

  std::mutex m;
  std::condition_variable cv;
  Phase phase = Phase::Idle;
  std::string status;
  std::string error;
  std::string inputPath;
  std::string streamIndex;
  std::string ffmpegExe;
  std::string preset;
  std::string cachePath;
  double durationProbeSec = 0.0;

  ic::LayoutTarget layout;
  std::vector<int> channelMap;
  int channels = 0;
  int sampleRate = 48000;

  std::FILE* wavFile = nullptr;
  uint64_t dataOffset = 44;
  uint64_t blockAlign = 48;
  uint64_t availableFrames = 0;
  uint64_t totalFrames = 0;
  uint64_t readFrame = 0;
  uint64_t fileReadFrame = ~0ull; // 读句柄当前顺序位置对应的帧号（~0 表示未知，需 seek）
  std::vector<float> readScratch; // 复用读缓冲，避免音频回调高频分配/释放
  int64_t pendingSeekFrame = -1;
  bool renderFinished = false;

  // DD+JOC 声床/对象电平快照（每 AU 一帧）；缓存边车 .mtr 在 worker 线程载入/追加，
  // readFrames 在 st->m 内查找最近一帧并节流回调。
  std::vector<JocSourceMeterFrame> meterFrames;
  bool hasMeterSidecar = false;
  uint64_t lastMeterStart = ~0ull;
  LpJocCacheDecoder::JocMeterCallback meterCb;

  std::atomic<bool> cancelled{false};
  void* procHandle = nullptr; // HANDLE (Win32)
  std::shared_ptr<OpenJocDiagnostics> diag;

  ~State() {
    if (wavFile) std::fclose(wavFile);
  }
  bool isCancelled() const { return cancelled.load(std::memory_order_relaxed); }
};

namespace {

struct ProcResult {
  int exitCode = -1;
  std::string output;
  bool cancelled = false;
};

ProcResult runProcess(const std::vector<std::string>& argv, const fs::path& outFile,
                      const fs::path& errFile, LpJocCacheDecoder::State* st) {
  ProcResult res;
#ifdef _WIN32
  std::wstring cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd.push_back(L' ');
    cmd += quoteWinArg(toWide(argv[i]));
  }
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE hOut = CreateFileW(outFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE hErr = CreateFileW(errFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE ||
      hNul == INVALID_HANDLE_VALUE) {
    if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
    if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
    res.output = "failed to create process I/O files";
    return res;
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdInput = hNul;
  si.hStdOutput = hOut;
  si.hStdError = hErr;
  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
  mutableCmd.push_back(L'\0');
  const BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(hOut);
  CloseHandle(hErr);
  CloseHandle(hNul);
  if (!ok) {
    res.output = "failed to launch process";
    return res;
  }
  CloseHandle(pi.hThread);
  {
    std::lock_guard<std::mutex> g(st->m);
    st->procHandle = pi.hProcess;
  }
  if (st->isCancelled()) TerminateProcess(pi.hProcess, 1);
  for (;;) {
    const DWORD w = WaitForSingleObject(pi.hProcess, 100);
    if (w == WAIT_OBJECT_0) break;
    if (st->isCancelled()) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 2000);
      res.cancelled = true;
      break;
    }
  }
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  res.exitCode = static_cast<int>(code);
  {
    std::lock_guard<std::mutex> g(st->m);
    st->procHandle = nullptr;
  }
  CloseHandle(pi.hProcess);
#else
  auto shQuote = [](const std::string& a) {
    std::string r = "'";
    for (char c : a) {
      if (c == '\'') r += "'\\''";
      else r.push_back(c);
    }
    r.push_back('\'');
    return r;
  };
  std::string cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd.push_back(' ');
    cmd += shQuote(argv[i]);
  }
  cmd += " > " + shQuote(pathToUtf8(outFile)) + " 2> " + shQuote(pathToUtf8(errFile));
  const int rc = std::system(cmd.c_str());
  res.exitCode = WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
#endif
  res.output = readTextFile(outFile) + readTextFile(errFile);
  return res;
}

void setStatus(const std::shared_ptr<LpJocCacheDecoder::State>& st,
               LpJocCacheDecoder::State::Phase phase, const std::string& status) {
  std::lock_guard<std::mutex> g(st->m);
  st->phase = phase;
  st->status = status;
  st->cv.notify_all();
}

// ---- DD+JOC 声床/对象电平边车（.mtr）----
// 小端定长记录，头部 24B，帧头 16B，每行 42B。
constexpr uint8_t kMeterMagic[8] = {'L', 'P', 'J', 'M', 'T', 'R', '0', '1'};
void putU8(std::FILE* f, uint8_t v) { std::fwrite(&v, 1, 1, f); }
void putU16(std::FILE* f, uint16_t v) {
  uint8_t b[2] = {uint8_t(v & 0xff), uint8_t((v >> 8) & 0xff)};
  std::fwrite(b, 1, 2, f);
}
void putU32(std::FILE* f, uint32_t v) {
  uint8_t b[4] = {uint8_t(v & 0xff), uint8_t((v >> 8) & 0xff), uint8_t((v >> 16) & 0xff),
                  uint8_t((v >> 24) & 0xff)};
  std::fwrite(b, 1, 4, f);
}
void putU64(std::FILE* f, uint64_t v) {
  putU32(f, static_cast<uint32_t>(v & 0xffffffffull));
  putU32(f, static_cast<uint32_t>(v >> 32));
}
void putF32(std::FILE* f, float v) {
  uint32_t u = 0;
  std::memcpy(&u, &v, sizeof u);
  putU32(f, u);
}
bool getU8(std::FILE* f, uint8_t& v) { return std::fread(&v, 1, 1, f) == 1; }
bool getU16(std::FILE* f, uint16_t& v) {
  uint8_t b[2];
  if (std::fread(b, 1, 2, f) != 2) return false;
  v = uint16_t(b[0]) | (uint16_t(b[1]) << 8);
  return true;
}
bool getU32(std::FILE* f, uint32_t& v) {
  uint8_t b[4];
  if (std::fread(b, 1, 4, f) != 4) return false;
  v = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
  return true;
}
bool getU64(std::FILE* f, uint64_t& v) {
  uint32_t lo = 0, hi = 0;
  if (!getU32(f, lo) || !getU32(f, hi)) return false;
  v = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
  return true;
}
bool getF32(std::FILE* f, float& v) {
  uint32_t u = 0;
  if (!getU32(f, u)) return false;
  std::memcpy(&v, &u, sizeof v);
  return true;
}
bool writeMeterHeader(std::FILE* f, int sampleRate) {
  if (std::fwrite(kMeterMagic, 1, 8, f) != 8) return false;
  putU32(f, 1);
  putU32(f, static_cast<uint32_t>(sampleRate));
  putU32(f, 1536);
  putU32(f, 0);
  return !std::ferror(f);
}
bool writeMeterFrame(std::FILE* f, const JocSourceMeterFrame& fr) {
  putU64(f, fr.startSample);
  putU32(f, fr.sampleCount);
  putU32(f, static_cast<uint32_t>(fr.rows.size()));
  for (const auto& r : fr.rows) {
    uint8_t flags = (r.hasPosition ? 1u : 0u) | (r.positionIsCartesian ? 2u : 0u) | (r.hasGain ? 4u : 0u);
    putU8(f, static_cast<uint8_t>(r.kind));
    putU8(f, flags);
    putU16(f, r.speakerLabel < 0 ? 0xffffu : static_cast<uint16_t>(r.speakerLabel));
    putU16(f, r.objectIndex < 0 ? 0xffffu : static_cast<uint16_t>(r.objectIndex));
    putF32(f, r.rmsDb);
    putF32(f, r.peakDb);
    putF32(f, r.azimuthDeg);
    putF32(f, r.elevationDeg);
    putF32(f, r.x);
    putF32(f, r.y);
    putF32(f, r.z);
    putF32(f, r.gainDb);
  }
  return !std::ferror(f);
}
bool loadMeterSidecar(const fs::path& path, std::vector<JocSourceMeterFrame>& out) {
  out.clear();
  FILE* f = openSharedRead(path);
  if (!f) return false;
  uint8_t magic[8];
  uint32_t version = 0, sr = 0, chunk = 0, rsv = 0;
  const bool hdrOk = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, kMeterMagic, 8) == 0 &&
                     getU32(f, version) && getU32(f, sr) && getU32(f, chunk) && getU32(f, rsv) &&
                     version == 1 && chunk == 1536;
  if (!hdrOk) {
    std::fclose(f);
    return false;
  }
  for (;;) {
    uint64_t start = 0;
    uint32_t count = 0, nrows = 0;
    // 先探一个字节区分干净 EOF（否则帧尾截断应判损坏）
    const int c = std::fgetc(f);
    if (c == EOF) break;
    std::ungetc(c, f);
    if (!getU64(f, start) || !getU32(f, count) || !getU32(f, nrows) || nrows > 64) {
      out.clear();
      std::fclose(f);
      return false;
    }
    JocSourceMeterFrame fr;
    fr.valid = true;
    fr.startSample = start;
    fr.sampleCount = count;
    fr.rows.reserve(nrows);
    for (uint32_t i = 0; i < nrows; ++i) {
      uint8_t kind = 0, flags = 0;
      uint16_t label = 0, objIdx = 0;
      JocSourceMeterRow r;
      if (!getU8(f, kind) || !getU8(f, flags) || !getU16(f, label) || !getU16(f, objIdx) ||
          !getF32(f, r.rmsDb) || !getF32(f, r.peakDb) || !getF32(f, r.azimuthDeg) ||
          !getF32(f, r.elevationDeg) || !getF32(f, r.x) || !getF32(f, r.y) || !getF32(f, r.z) ||
          !getF32(f, r.gainDb)) {
        out.clear();
        std::fclose(f);
        return false;
      }
      r.kind = kind == 1 ? JocMeterRowKind::Bed
                         : (kind == 2 ? JocMeterRowKind::Isf : JocMeterRowKind::Dynamic);
      r.speakerLabel = label == 0xffffu ? -1 : static_cast<int>(label);
      r.objectIndex = objIdx == 0xffffu ? -1 : static_cast<int>(objIdx);
      r.hasPosition = (flags & 1u) != 0;
      r.positionIsCartesian = (flags & 2u) != 0;
      r.hasGain = (flags & 4u) != 0;
      fr.rows.push_back(r);
    }
    out.push_back(std::move(fr));
  }
  std::fclose(f);
  return !out.empty();
}
float meterRmsDb(const float* pcm, int n, float* peakOut) {
  double sum = 0.0;
  float pk = 0.0f;
  if (pcm && n > 0) {
    for (int i = 0; i < n; ++i) {
      const double v = pcm[i];
      sum += v * v;
      pk = std::max(pk, static_cast<float>(std::fabs(v)));
    }
  }
  const double rms = n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
  auto toDb = [](double v) {
    return v > 1e-7 ? static_cast<float>(std::clamp(20.0 * std::log10(v), -120.0, 12.0)) : -120.0f;
  };
  if (peakOut) *peakOut = toDb(pk);
  return toDb(rms);
}

void workerMain(std::shared_ptr<LpJocCacheDecoder::State> st) {
  using Phase = LpJocCacheDecoder::State::Phase;
#ifdef _WIN32
  // 后台整片渲染让出优先级：播放期优先保障音频输出线程、GL 可视化和 UI 调度的平滑。
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
  const double wt0 = jNowMs();
  auto wms = [&] { return jNowMs() - wt0; };
  jdbg("[lpjoc] worker start input=%s", st->inputPath.c_str());
  const fs::path cacheDir = [] {
    std::error_code ec;
#ifdef _WIN32
    const char* la = std::getenv("LOCALAPPDATA");
    fs::path base = (la && *la) ? pathFromUtf8(la) : fs::temp_directory_path(ec);
    return base / "LuminousPlayer" / "lpjoc_cache";
#else
    const char* home = std::getenv("HOME");
    fs::path base = (home && *home) ? pathFromUtf8(home) : fs::temp_directory_path(ec);
    return base / ".cache" / "luminous_player" / "lpjoc_cache";
#endif
  }();
  std::error_code ec;
  fs::create_directories(cacheDir, ec);

  // 缓存键：渲染版本 + 输入路径 + 大小 + 目标预设（v3 起 .mtr 声床含完整 5.1 床六声道电平）。
  const std::string key = std::string("lpjoc-v3|") + st->inputPath + "|" +
                          std::to_string(static_cast<long long>(fileSizeOf(pathFromUtf8(st->inputPath)))) +
                          "|" + st->preset;
  const std::string tag = fnv1aHex(key);
  const fs::path cacheWav = cacheDir / ("lpjoc_" + tag + "_" + st->preset + ".wav");
  const fs::path cacheMtr = cacheDir / ("lpjoc_" + tag + "_" + st->preset + ".mtr");
  fs::path donePath = cacheWav;
  donePath += ".done";

  auto finishFailed = [&](const std::string& msg) {
    if (st->diag) {
      std::lock_guard<std::mutex> dg(st->diag->m);
      st->diag->log = msg;
      st->diag->renderMode = "lpjoc-failed";
      st->diag->summary = "lpjoc render failed";
    }
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Failed;
    st->status = "LP-JOC 渲染失败：" + msg;
    st->error = msg;
    st->cv.notify_all();
  };

  auto openCachedComplete = [&]() -> bool {
    std::FILE* wf = nullptr;
    {
      std::lock_guard<std::mutex> g(st->m);
      wf = st->wavFile;
    }
    (void)wf;
    std::vector<JocSourceMeterFrame> meters;
    if (!fileExists(cacheMtr) || !loadMeterSidecar(cacheMtr, meters)) return false;
    FILE* rf = openSharedRead(cacheWav);
    if (!rf) return false;
    uint8_t hdr[44];
    const size_t got = std::fread(hdr, 1, 44, rf);
    if (got != 44 || !validateHeader(hdr, got)) {
      std::fclose(rf);
      return false;
    }
    const uint64_t bytes = fileSizeOf(cacheWav);
    if (bytes < 44) { std::fclose(rf); return false; }
    const uint64_t frames = (bytes - 44) / 48;
    if (frames == 0) { std::fclose(rf); return false; }
    std::lock_guard<std::mutex> g(st->m);
    st->wavFile = rf;
    st->dataOffset = 44;
    st->blockAlign = 48;
    st->availableFrames = frames;
    st->totalFrames = frames;
    st->renderFinished = true;
    st->meterFrames = std::move(meters);
    st->hasMeterSidecar = !st->meterFrames.empty();
    st->lastMeterStart = ~0ull;
    st->durationProbeSec = static_cast<double>(frames) / st->sampleRate;
    st->phase = Phase::Ready;
    st->status = "LP-JOC 缓存就绪（声道独立）";
    if (st->diag) {
      std::lock_guard<std::mutex> dg(st->diag->m);
      st->diag->fromCache = true;
      st->diag->cachePath = pathToUtf8(cacheWav);
      st->diag->renderMode = "lpjoc";
      st->diag->summary = "LP-JOC 自研渲染（逐声道独立，缓存命中）";
      st->diag->log = "cache hit: " + pathToUtf8(cacheWav);
    }
    jdbg("[lpjoc] cache hit frames=%llu totalMountMs=%.0f", (unsigned long long)frames, wms());
    st->cv.notify_all();
    return true;
  };

  // 1) 命中完整缓存（WAV + 声床/对象电平边车 .mtr 必须同时有效）
  if (fileExists(donePath) && fileExists(cacheWav) && fileExists(cacheMtr)) {
    if (openCachedComplete()) return;
    jdbg("[lpjoc] cache header/meter invalid, rebuilding");
    fs::remove(donePath, ec);
    fs::remove(cacheWav, ec);
    fs::remove(cacheMtr, ec);
  }
  if (st->isCancelled()) {
    setStatus(st, Phase::Cancelled, "已取消");
    return;
  }

  // 2) 清理不完整旧缓存
  fs::remove(donePath, ec);
  fs::remove(cacheWav, ec);
  fs::remove(cacheMtr, ec);

  const fs::path workDir = makeWorkDir(tag);
  const fs::path esPath = workDir / "stream.es";
  const fs::path bedPath = workDir / "bed.f32";
  const fs::path outTxt = workDir / "out.txt";
  const fs::path errTxt = workDir / "err.txt";
  auto cleanupTemp = [&] {
    std::error_code e2;
    fs::remove_all(workDir, e2);
  };
  auto cleanupCache = [&] {
    std::error_code e2;
    if (st->wavFile) {
      std::fclose(st->wavFile);
      st->wavFile = nullptr;
    }
    fs::remove(cacheWav, e2);
    fs::remove(cacheMtr, e2);
    fs::remove(donePath, e2);
    cleanupTemp();
  };

  if (st->ffmpegExe.empty()) {
    cleanupTemp();
    finishFailed("ffmpeg executable not found (set LP_FFMPEG)");
    return;
  }

  // 3) 单次 ffmpeg 同时抽取 E-AC-3 裸流 + 解码 5.1 床 PCM（只读一遍输入文件）
  setStatus(st, Phase::Preparing, "提取 E-AC-3 并解码 5.1 床 PCM…");
  jdbg("[lpjoc] ffmpeg combo start");
  {
    std::vector<std::string> argv = {
        st->ffmpegExe, "-nostdin", "-hide_banner", "-v", "error", "-y", "-i", st->inputPath,
        "-map", st->streamIndex, "-vn", "-sn", "-dn", "-c:a", "copy", "-f", "eac3", pathToUtf8(esPath),
        "-map", st->streamIndex, "-vn", "-sn", "-dn", "-ac", "6", "-ar", "48000", "-c:a", "pcm_f32le", "-f",
        "f32le", pathToUtf8(bedPath)};
    ProcResult pr = runProcess(argv, outTxt, errTxt, st.get());
    if (pr.cancelled || st->isCancelled()) {
      cleanupCache();
      setStatus(st, Phase::Cancelled, "已取消");
      return;
    }
    if (pr.exitCode != 0 || !fileExists(esPath) || !fileExists(bedPath) ||
        fileSizeOf(bedPath) < 48 || fileSizeOf(esPath) < 16) {
      cleanupTemp();
      finishFailed("ffmpeg 提取/解码失败: " + trimTail(pr.output));
      return;
    }
    jdbg("[lpjoc] ffmpeg combo done dt=%.0fms es=%llu bed=%llu", wms(),
         (unsigned long long)fileSizeOf(esPath), (unsigned long long)fileSizeOf(bedPath));
  }

  // 4) 读取 ES / bed 到内存（与 lpjoc-render CLI 相同布局）
  setStatus(st, Phase::Preparing, "载入 5.1 床与 JOC 码流…");
  std::vector<uint8_t> es;
  {
    std::ifstream f(esPath, std::ios::binary);
    if (!f) { cleanupTemp(); finishFailed("无法读取 E-AC-3 裸流"); return; }
    es.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  std::vector<std::vector<float>> bedPlanarBuf(6);
  int bedFrames = 0;
  {
    const uint64_t bytes = fileSizeOf(bedPath);
    bedFrames = static_cast<int>(bytes / (4LL * 6));
    if (bedFrames <= 0) { cleanupTemp(); finishFailed("5.1 床 PCM 为空"); return; }
    for (int c = 0; c < 6; ++c) bedPlanarBuf[c].assign(static_cast<size_t>(bedFrames), 0.f);
    std::ifstream bf(bedPath, std::ios::binary);
    if (!bf) { cleanupTemp(); finishFailed("无法读取床 PCM"); return; }
    const int kChunk = 1 << 16;
    std::vector<float> tmp(static_cast<size_t>(kChunk) * 6);
    int pos = 0;
    while (pos < bedFrames && bf) {
      const int cnt = std::min(kChunk, bedFrames - pos);
      bf.read(reinterpret_cast<char*>(tmp.data()), static_cast<std::streamsize>(cnt) * 6 * 4LL);
      const int got = static_cast<int>(bf.gcount() / (4LL * 6));
      for (int n = 0; n < got; ++n)
        for (int c = 0; c < 6; ++c)
          bedPlanarBuf[c][static_cast<size_t>(pos + n)] = tmp[static_cast<size_t>(n) * 6 + c];
      pos += got;
      if (got < cnt) break;
    }
    bedFrames = pos;
  }
  {
    std::error_code e2;
    fs::remove(esPath, e2);
    fs::remove(bedPath, e2);
  }
  if (st->isCancelled()) {
    cleanupTemp();
    setStatus(st, Phase::Cancelled, "已取消");
    return;
  }
  jdbg("[lpjoc] buffers loaded es=%zu bedFrames=%d dt=%.0fms", es.size(), bedFrames, wms());
  setStatus(st, Phase::Preparing, "打开 LP-JOC 内核…");

  std::vector<const float*> bedPtr(6);
  for (int c = 0; c < 6; ++c) bedPtr[c] = bedPlanarBuf[c].data();

  lpjoc::LpJocDecoder decoder;
  std::string openErr;
  const double openT0 = jNowMs();
  if (!decoder.open(es.data(), es.size(), bedPtr, 6, bedFrames, 48000, &openErr)) {
    cleanupTemp();
    finishFailed("LP-JOC 内核打开失败: " + openErr);
    return;
  }
  jdbg("[lpjoc] decoder.open ok dt=%.0fms total=%.0fms", jNowMs() - openT0, wms());
  // 注意：LpJocDecoder::open 只保存 ES / 床 PCM 的裸指针（与 lpjoc-render CLI 一致），
  // 这两个大缓冲必须存活到渲染结束，不能在 open 后释放。
  // 5) 顺序渲染并流式写缓存 WAV
  if (st->isCancelled()) {
    cleanupTemp();
    setStatus(st, Phase::Cancelled, "已取消");
    return;
  }
  FILE* wf = openSharedWrite(cacheWav);
  if (!wf) {
    cleanupTemp();
    finishFailed("无法创建缓存 WAV");
    return;
  }
  // 1 MiB stdio 缓冲：减少 23k 次 73 KB 写入/刷新，降低后台渲染对播放线程与磁盘的干扰。
  std::setvbuf(wf, nullptr, _IOFBF, 1u << 20);
  uint8_t hdr[44];
  writeWavHeader(hdr, 0xFFFFFFFFu);
  if (std::fwrite(hdr, 1, 44, wf) != 44) {
    std::fclose(wf);
    cleanupCache();
    finishFailed("写入缓存 WAV 头失败");
    return;
  }
  std::fflush(wf);
  FILE* mf = openSharedWrite(cacheMtr);
  if (!mf) {
    std::fclose(wf);
    cleanupCache();
    finishFailed("无法创建声床/对象电平缓存");
    return;
  }
  std::setvbuf(mf, nullptr, _IOFBF, 1u << 16);
  if (!writeMeterHeader(mf, 48000)) {
    std::fclose(mf);
    std::fclose(wf);
    cleanupCache();
    finishFailed("写入声床/对象电平缓存头失败");
    return;
  }
  std::fflush(mf);
  {
    std::lock_guard<std::mutex> g(st->m);
    st->cachePath = pathToUtf8(cacheWav);
    st->meterFrames.clear();
    st->hasMeterSidecar = true;
    st->lastMeterStart = ~0ull;
  }
  setStatus(st, Phase::Preparing, "LP-JOC 渲染 7.1.4 声道…");
  jdbg("[lpjoc] begin render totalExpect=%.2fs", st->durationProbeSec);

  constexpr int kOutCh = 12;
  constexpr int kChunkFrames = 1536;
  constexpr uint64_t kHeadFrames = 48000ull * 2ull; // 开头 2 秒即开播
  std::vector<std::vector<float>> buf(kOutCh, std::vector<float>(kChunkFrames, 0.f));
  std::vector<float*> bp(kOutCh);
  for (int c = 0; c < kOutCh; ++c) bp[c] = buf[c].data();
  std::vector<float> inter(static_cast<size_t>(kChunkFrames) * kOutCh);
  uint64_t total = 0;
  uint64_t flushedTotal = 0;
  bool readerOpened = false;
  bool renderOk = true;
  bool firstChunkLogged = false;
  double renderCpuMs = 0.0, writeCpuMs = 0.0;
  constexpr uint64_t kFlushBatchFrames = 8ull * kChunkFrames; // 约 0.256 s 一批刷新
  const uint64_t expectFrames = st->durationProbeSec > 0.0
                                    ? static_cast<uint64_t>(st->durationProbeSec * st->sampleRate)
                                    : static_cast<uint64_t>(bedFrames);
  uint64_t nextProgressLog = std::max<uint64_t>(1, expectFrames / 10);
  // 直接从 LP-JOC 内核拿到每个 OAMD 对象的 essence，并在每个 AU 结束前换算成 RMS/峰值 dBFS。
  // 回调发生在 decoder.render 内，此时 total 正好是本 AU 在输出 WAV 中的起始采样点。
  std::vector<JocSourceMeterRow> pendingMeterRows;
  decoder.setObjectExporter([&](const std::vector<lpjoc::ObjectExportRow>& rows, int) {
    pendingMeterRows.clear();
    pendingMeterRows.reserve(rows.size() + 6);
    bool oamdBedSeen[32] = {};
    for (const auto& er : rows) {
      JocSourceMeterRow r;
      r.kind = er.kind == lpjoc::OamdObjectKind::Bed ? JocMeterRowKind::Bed
               : (er.kind == lpjoc::OamdObjectKind::Isf ? JocMeterRowKind::Isf : JocMeterRowKind::Dynamic);
      r.speakerLabel = er.speakerLabel;
      if (r.kind == JocMeterRowKind::Bed && er.speakerLabel >= 0 && er.speakerLabel < 32)
        oamdBedSeen[er.speakerLabel] = true;
      r.objectIndex = er.oamdObjectIndex;
      r.rmsDb = meterRmsDb(er.pcm.data(), static_cast<int>(er.pcm.size()), &r.peakDb);
      r.hasPosition = true; // ObjectExportRow 始终带 az/el（床/ISF 为名义方位）或笛卡尔坐标
      r.positionIsCartesian = er.positionIsCartesian;
      r.azimuthDeg = static_cast<float>(er.azimuthDeg);
      r.elevationDeg = static_cast<float>(er.elevationDeg);
      r.x = static_cast<float>(er.x);
      r.y = static_cast<float>(er.y);
      r.z = static_cast<float>(er.z);
      r.hasGain = er.hasGain;
      r.gainDb = static_cast<float>(er.gainDb);
      pendingMeterRows.push_back(r);
    }
    // DD+JOC 的 5.1 声床（FL/FR/FC/LFE/SL/SR）由 5.1 床 PCM 提供；OAMD 未把床通道列为 Bed 行时
    // （E-AC-3 JOC 动态对象节目即如此），逐声道从床 PCM 计算 RMS/峰值补入声床列表。
    if (bedFrames > 0) {
      const int bedStart = static_cast<int>(std::min<uint64_t>(total, static_cast<uint64_t>(bedFrames)));
      const int bedCount = std::max(0, std::min(kChunkFrames, bedFrames - bedStart));
      for (int c = 0; c < 6; ++c) {
        if (c < 32 && oamdBedSeen[c]) continue;
        JocSourceMeterRow bed;
        bed.kind = JocMeterRowKind::Bed;
        bed.speakerLabel = c; // 0=L,1=R,2=C,3=LFE,4=Lss,5=Rss（对应 ffmpeg 5.1 顺序 FL FR FC LFE SL SR）
        bed.rmsDb = meterRmsDb(bedPlanarBuf[c].data() + bedStart, bedCount, &bed.peakDb);
        pendingMeterRows.push_back(bed);
      }
    }
  });
  for (;;) {
    if (st->isCancelled()) { renderOk = false; break; }
    const double tR0 = jNowMs();
    const int got = decoder.render(bp.data(), kChunkFrames);
    renderCpuMs += jNowMs() - tR0;
    if (got < 0) { renderOk = false; break; }
    if (got == 0) break;
    if (!firstChunkLogged) {
      firstChunkLogged = true;
      jdbg("[lpjoc] first chunk frames=%d dt=%.0fms", got, wms());
    }
    for (int n = 0; n < got; ++n)
      for (int c = 0; c < kOutCh; ++c)
        inter[static_cast<size_t>(n) * kOutCh + c] = buf[c][static_cast<size_t>(n)];
    const double tW0 = jNowMs();
    if (std::fwrite(inter.data(), sizeof(float), static_cast<size_t>(got) * kOutCh, wf) !=
        static_cast<size_t>(got) * kOutCh) {
      renderOk = false;
      break;
    }
    JocSourceMeterFrame meterFrame;
    meterFrame.valid = true;
    meterFrame.startSample = total;
    meterFrame.sampleCount = static_cast<uint32_t>(got);
    meterFrame.rows.swap(pendingMeterRows);
    if (!writeMeterFrame(mf, meterFrame)) {
      renderOk = false;
      break;
    }
    total += static_cast<uint64_t>(got);
    const bool needFlush = !readerOpened || (total - flushedTotal >= kFlushBatchFrames);
    if (needFlush) {
      std::fflush(wf);
      std::fflush(mf);
      flushedTotal = total;
    }
    writeCpuMs += jNowMs() - tW0;
    if (total >= nextProgressLog && total < expectFrames) {
      while (nextProgressLog <= total) nextProgressLog += std::max<uint64_t>(1, expectFrames / 10);
      const int pct = static_cast<int>(
          100.0 * static_cast<double>(total) / static_cast<double>(std::max<uint64_t>(1, expectFrames)));
      jdbg("[lpjoc] render progress %.1f%% total=%.1fs dt=%.0fms renderCpu=%.0f writeCpu=%.0f",
           100.0 * static_cast<double>(total) / static_cast<double>(std::max<uint64_t>(1, expectFrames)),
           static_cast<double>(total) / 48000.0, wms(), renderCpuMs, writeCpuMs);
      if (st->diag) {
        std::lock_guard<std::mutex> dg(st->diag->m);
        st->diag->summary = "后台渲染中 " + std::to_string(pct) +
                            "% · 先播已渲染部分，完成后拖动即时、再开秒播";
      }
    }
    bool openedNow = false;
    {
      std::lock_guard<std::mutex> g(st->m);
      st->meterFrames.push_back(std::move(meterFrame));
      st->availableFrames = flushedTotal;
      if (!readerOpened && flushedTotal >= kHeadFrames) {
        FILE* rf = openSharedRead(cacheWav);
        if (rf) {
          st->wavFile = rf;
          st->renderFinished = false;
          st->phase = Phase::Ready;
          st->status = "LP-JOC 渲染中（可播放，后台补齐）";
          if (st->diag) {
            std::lock_guard<std::mutex> dg(st->diag->m);
            st->diag->cachePath = pathToUtf8(cacheWav);
            st->diag->renderMode = "lpjoc";
            st->diag->summary = "后台渲染中 0% · 先播已渲染部分，完成后拖动即时、再开秒播";
            st->diag->fromCache = false;
          }
          readerOpened = true;
          openedNow = true;
          jdbg("[lpjoc] HEAD READY total=%.2fs dt=%.0fms", static_cast<double>(flushedTotal) / 48000.0, wms());
        }
      }
      st->cv.notify_all();
    }
    (void)openedNow;
  }

  if (!renderOk) {
    if (mf) std::fclose(mf);
    std::fclose(wf);
    {
      std::lock_guard<std::mutex> g(st->m);
      if (st->wavFile) {
        std::fclose(st->wavFile);
        st->wavFile = nullptr;
      }
      st->meterFrames.clear();
      st->hasMeterSidecar = false;
    }
    cleanupTemp();
    if (st->isCancelled()) {
      std::error_code e2;
      fs::remove(cacheWav, e2);
      fs::remove(cacheMtr, e2);
      setStatus(st, Phase::Cancelled, "已取消");
    } else {
      cleanupCache();
      finishFailed("LP-JOC 渲染中断");
    }
    return;
  }

  // 7) 回填真实长度并结束缓存
  std::fflush(wf); // 推出最后一批未满 0.256 s 的帧
  std::fflush(mf);
  std::fclose(mf);
  flushedTotal = total;
  writeWavHeader(hdr, static_cast<uint32_t>(std::min<uint64_t>(total * 48ull, 0xFFFFFFFFu)));
  seek64(wf, 0, SEEK_SET);
  std::fwrite(hdr, 1, 44, wf);
  std::fflush(wf);
  std::fclose(wf);
  cleanupTemp();

  const auto d = decoder.diagnostics();
  jdbg("[lpjoc] render done total=%.2fs dt=%.0fms renderCpu=%.0f writeCpu=%.0f ausDecoded=%d ausSkipped=%d",
       static_cast<double>(total) / 48000.0, wms(), renderCpuMs, writeCpuMs, d.ausDecoded, d.ausSkipped);
  std::string log = "LP-JOC rendered frames=" + std::to_string(total) + " dur=" +
                    std::to_string(static_cast<double>(total) / 48000.0) +
                    "s ausDecoded=" + std::to_string(d.ausDecoded) +
                    " ausSkipped=" + std::to_string(d.ausSkipped) +
                    " dynOnly=" + std::to_string(d.dynObjectOnlyProgram) +
                    " profile=" + std::to_string(d.profileIndex);
  if (!d.lastError.empty()) log += " lastError=" + d.lastError;
  {
    std::ofstream df(donePath, std::ios::binary | std::ios::trunc);
    if (df) df << "frames=" << total << "\n" << log << "\n";
  }

  const uint64_t probeFrames = st->durationProbeSec > 0.0
                                   ? static_cast<uint64_t>(st->durationProbeSec * st->sampleRate)
                                   : total;
  {
    std::lock_guard<std::mutex> g(st->m);
    if (!readerOpened) {
      FILE* rf = openSharedRead(cacheWav);
      if (!rf) {
        st->phase = Phase::Failed;
        st->error = "无法打开 LP-JOC 缓存 WAV";
        st->status = "LP-JOC 渲染失败";
        st->cv.notify_all();
        return;
      }
      st->wavFile = rf;
      readerOpened = true;
    }
    st->availableFrames = total;
    st->totalFrames = total > 0 ? total : probeFrames;
    st->renderFinished = true;
    st->phase = Phase::Ready;
    st->status = "LP-JOC 缓存完成（声道独立）";
    if (st->diag) {
      std::lock_guard<std::mutex> dg(st->diag->m);
      st->diag->cachePath = pathToUtf8(cacheWav);
      st->diag->renderMode = "lpjoc";
      st->diag->summary = "LP-JOC 逐声道独立 · 整片已缓存（拖动即时、再开秒播）";
      st->diag->log = log;
      st->diag->fromCache = false;
      st->diag->realtime = false;
    }
    st->cv.notify_all();
  }
}

} // namespace

LpJocCacheDecoder::LpJocCacheDecoder(std::string ffmpegExe) {
  diag_ = std::make_shared<OpenJocDiagnostics>();
  st_ = std::make_shared<State>();
  st_->diag = diag_;
  st_->ffmpegExe = ffmpegExe.empty() ? FfmpegCliDecoder::locateFfmpeg() : std::move(ffmpegExe);
  std::lock_guard<std::mutex> dg(diag_->m);
  diag_->ffmpegExe = st_->ffmpegExe;
  diag_->openjocExe = "LP-JOC (built-in)";
  diag_->renderMode = "lpjoc";
  diag_->realtime = false;
}

LpJocCacheDecoder::~LpJocCacheDecoder() { cancel(); }

bool LpJocCacheDecoder::available() const { return st_ && !st_->ffmpegExe.empty(); }

bool LpJocCacheDecoder::open(const ic::MediaInfo& info, const ic::TrackInfo& track,
                             const ic::LayoutTarget& target) {
  const std::string configuredFfmpeg = st_ ? st_->ffmpegExe : std::string();
  JocMeterCallback keptMeterCb;
  if (st_) {
    std::lock_guard<std::mutex> g(st_->m);
    keptMeterCb = st_->meterCb;
  }
  cancel();
  if (!diag_) diag_ = std::make_shared<OpenJocDiagnostics>();
  st_ = std::make_shared<State>();
  st_->meterCb = std::move(keptMeterCb); // setJocMeterCallback 可在 open 前挂接
  st_->diag = diag_;
  st_->ffmpegExe = !configuredFfmpeg.empty() ? configuredFfmpeg : FfmpegCliDecoder::locateFfmpeg();
  st_->inputPath = info.path;
  st_->streamIndex = "0:" + std::to_string(track.index);
  st_->preset = target.name.empty() ? std::string("7.1.4") : target.name;
  st_->layout = target;
  st_->channels = target.channelCount();
  st_->sampleRate = track.sampleRate > 0 ? track.sampleRate : 48000;
  st_->durationProbeSec = info.durationSec > 0.0 ? info.durationSec : track.durationSec;
  st_->channelMap.assign(kLpjocToIc714, kLpjocToIc714 + 12);
  {
    std::lock_guard<std::mutex> dg(diag_->m);
    diag_->ffmpegExe = st_->ffmpegExe;
    diag_->openjocExe = "LP-JOC (built-in)";
    diag_->renderMode = "lpjoc";
    diag_->realtime = false;
    diag_->fromCache = false;
    diag_->sanitized = false;
    diag_->skippedAccessUnits = 0;
    diag_->summary.clear();
    diag_->log.clear();
    diag_->cachePath.clear();
  }
  if (st_->preset != "7.1.4" || st_->channels != 12) {
    st_->phase = State::Phase::Failed;
    st_->error = "LP-JOC 仅支持 7.1.4 目标（当前 " + st_->preset + "）";
    return false;
  }
  {
    std::shared_ptr<State> shared = st_;
    std::thread([shared] { workerMain(shared); }).detach();
    std::lock_guard<std::mutex> g(st_->m);
    if (st_->phase == State::Phase::Idle) {
      st_->phase = State::Phase::Preparing;
      st_->status = "准备 LP-JOC 渲染…";
    }
  }
  return true;
}

void LpJocCacheDecoder::setJocMeterCallback(JocMeterCallback cb) {
  if (!st_) return;
  std::lock_guard<std::mutex> g(st_->m);
  st_->meterCb = std::move(cb);
}

int LpJocCacheDecoder::readFrames(float* const* planar, int maxFrames) {
  if (!st_ || !planar || maxFrames <= 0) return 0;
  std::unique_lock<std::mutex> lk(st_->m);
  st_->cv.wait(lk, [&] {
    return st_->phase == State::Phase::Ready || st_->phase == State::Phase::Failed ||
           st_->phase == State::Phase::Cancelled;
  });
  if (st_->phase != State::Phase::Ready || !st_->wavFile) return -1;
  if (st_->pendingSeekFrame >= 0) {
    st_->readFrame = static_cast<uint64_t>(std::max<int64_t>(0, st_->pendingSeekFrame));
    st_->fileReadFrame = ~0ull;
    st_->pendingSeekFrame = -1;
    st_->lastMeterStart = ~0ull;
  }
  const int dstCh = st_->channels;
  const int srcCh = 12;
  for (;;) {
    if (st_->phase != State::Phase::Ready || !st_->wavFile) return -1;
    if (st_->cancelled.load(std::memory_order_relaxed)) return 0;
    if (st_->readFrame >= st_->availableFrames) {
      if (st_->renderFinished) return 0;
      st_->cv.wait_for(lk, std::chrono::milliseconds(200), [&] {
        return st_->readFrame < st_->availableFrames || st_->renderFinished ||
               st_->cancelled.load(std::memory_order_relaxed) ||
               st_->phase != State::Phase::Ready;
      });
      continue;
    }
    const int want = static_cast<int>(
        std::min<uint64_t>(static_cast<uint64_t>(maxFrames), st_->availableFrames - st_->readFrame));
    const size_t needFloats = static_cast<size_t>(want) * srcCh;
    if (st_->readScratch.size() < needFloats) st_->readScratch.resize(needFloats);
    float* inter = st_->readScratch.data();
    if (st_->fileReadFrame != st_->readFrame) {
      const uint64_t off = st_->dataOffset + st_->readFrame * st_->blockAlign;
      if (seek64(st_->wavFile, static_cast<int64_t>(off), SEEK_SET) != 0) {
        st_->fileReadFrame = ~0ull;
        return 0;
      }
      st_->fileReadFrame = st_->readFrame;
    }
    // 文件在后台持续增长：复用读句柄时可清除上次读到头产生的 EOF 标志，避免错过新刷出的数据。
    std::clearerr(st_->wavFile);
    const size_t gotFloats = std::fread(inter, sizeof(float), needFloats, st_->wavFile);
    const int frames = static_cast<int>(gotFloats / srcCh);
    if (frames <= 0) {
      st_->fileReadFrame = ~0ull;
      if (st_->renderFinished) return 0;
      st_->cv.wait_for(lk, std::chrono::milliseconds(50), [&] {
        return st_->readFrame < st_->availableFrames || st_->renderFinished ||
               st_->cancelled.load(std::memory_order_relaxed) ||
               st_->phase != State::Phase::Ready;
      });
      continue;
    }
    for (int c = 0; c < dstCh; ++c) {
      if (!planar[c]) continue;
      const int src = c < static_cast<int>(st_->channelMap.size()) ? st_->channelMap[c] : -1;
      if (src < 0) {
        std::memset(planar[c], 0, sizeof(float) * static_cast<size_t>(frames));
        continue;
      }
      const float* pin = inter + src;
      float* pout = planar[c];
      for (int i = 0; i < frames; ++i) pout[i] = pin[static_cast<size_t>(i) * srcCh];
    }
    st_->readFrame += static_cast<uint64_t>(frames);
    st_->fileReadFrame = st_->readFrame;
    // 取当前输出位置（本次返回的最后一帧）对应的 DD+JOC 源侧电平帧；每 AU（1536 样本）最多回调一次。
    JocSourceMeterFrame meterOut;
    JocMeterCallback meterCb;
    if (st_->hasMeterSidecar && !st_->meterFrames.empty()) {
      const uint64_t probe = st_->readFrame > 0 ? st_->readFrame - 1 : 0;
      const auto& vec = st_->meterFrames;
      auto it = std::upper_bound(vec.begin(), vec.end(), probe,
                                 [](uint64_t s, const JocSourceMeterFrame& f) { return s < f.startSample; });
      if (it != vec.begin()) {
        --it;
        if (probe >= it->startSample &&
            probe < it->startSample + static_cast<uint64_t>(std::max<uint32_t>(1, it->sampleCount)) &&
            st_->lastMeterStart != it->startSample) {
          meterOut = *it;
          st_->lastMeterStart = it->startSample;
          meterCb = st_->meterCb;
        }
      }
    }
    lk.unlock();
    if (meterOut.valid && meterCb) meterCb(meterOut);
    return frames;
  }
}

const ic::LayoutTarget& LpJocCacheDecoder::outputLayout() const { return st_->layout; }

void LpJocCacheDecoder::seek(int64_t ptsUs) {
  if (!st_) return;
  std::lock_guard<std::mutex> g(st_->m);
  const int64_t frame = ptsUs > 0 ? (ptsUs * st_->sampleRate) / 1000000 : 0;
  if (st_->phase != State::Phase::Ready) {
    st_->pendingSeekFrame = frame;
    st_->lastMeterStart = ~0ull;
    return;
  }
  st_->readFrame = static_cast<uint64_t>(std::max<int64_t>(0, frame));
  st_->fileReadFrame = ~0ull;
  st_->pendingSeekFrame = -1;
  st_->lastMeterStart = ~0ull;
  st_->cv.notify_all();
}

double LpJocCacheDecoder::durationSec() const {
  if (!st_) return 0.0;
  std::lock_guard<std::mutex> g(st_->m);
  if (st_->renderFinished && st_->totalFrames > 0)
    return static_cast<double>(st_->totalFrames) / st_->sampleRate;
  return st_->durationProbeSec;
}

int LpJocCacheDecoder::sampleRate() const {
  if (!st_) return 48000;
  std::lock_guard<std::mutex> g(st_->m);
  return st_->sampleRate;
}

bool LpJocCacheDecoder::isPreparing() const {
  if (!st_) return false;
  std::lock_guard<std::mutex> g(st_->m);
  return st_->phase == State::Phase::Idle || st_->phase == State::Phase::Preparing;
}

std::string LpJocCacheDecoder::preparingStatus() const {
  if (!st_) return {};
  std::lock_guard<std::mutex> g(st_->m);
  return st_->status;
}

void LpJocCacheDecoder::cancel() {
  if (!st_) return;
  st_->cancelled.store(true, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> g(st_->m);
#ifdef _WIN32
    if (st_->procHandle) TerminateProcess(static_cast<HANDLE>(st_->procHandle), 1);
#endif
  }
  st_->cv.notify_all();
}

std::string LpJocCacheDecoder::lastError() const {
  if (!st_) return {};
  std::lock_guard<std::mutex> g(st_->m);
  return st_->error;
}

} // namespace lp