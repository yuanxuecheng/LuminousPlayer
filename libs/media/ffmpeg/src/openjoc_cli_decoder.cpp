#include "lp/openjoc_cli_decoder.h"

#include "lp/ffmpeg_cli_decoder.h"
#include "lp/json.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string trimTail(std::string s, size_t maxLen = 600) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
  if (s.size() > maxLen) s = s.substr(0, maxLen) + "...";
  return s;
}

std::string readTextFile(const fs::path& p, size_t maxBytes = 8u << 20) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return {};
  std::string s;
  s.resize(maxBytes);
  f.read(s.data(), static_cast<std::streamsize>(maxBytes));
  s.resize(static_cast<size_t>(f.gcount()));
  return s;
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

std::string supportedPresetFor(const ic::LayoutTarget& target) {
  static const std::set<std::string> kSupported = {"2.0", "5.1", "7.1", "5.1.4", "7.1.4"};
  if (kSupported.count(target.name)) return target.name;
  switch (target.channelCount()) {
    case 2: return "2.0";
    case 6: return "5.1";
    case 8: return "7.1";
    case 10: return "5.1.4";
    case 12: return "7.1.4";
    default: return "7.1.4";
  }
}

uint32_t waveBitForSpeaker(const std::string& n) {
  if (n == "L") return 0x1;       // FL
  if (n == "R") return 0x2;       // FR
  if (n == "C") return 0x4;       // FC
  if (n == "LFE") return 0x8;     // LFE
  if (n == "Lb") return 0x10;     // BL
  if (n == "Rb") return 0x20;     // BR
  if (n == "Lw") return 0x40;     // FLC
  if (n == "Rw") return 0x80;     // FRC
  if (n == "Cb") return 0x100;    // BC
  if (n == "Ls") return 0x200;    // SL
  if (n == "Rs") return 0x400;    // SR
  if (n == "Ctr") return 0x800;   // TC
  if (n == "Ltf") return 0x1000;  // TFL
  if (n == "Rtf") return 0x4000;  // TFR
  if (n == "Ltr") return 0x8000;  // TBL
  if (n == "Rtr") return 0x20000; // TBR
  if (n == "Ltm") return 0x40000; // TSL
  if (n == "Rtm") return 0x80000; // TSR
  return 0;
}

struct WavHeader {
  int channels = 0;
  int sampleRate = 0;
  int blockAlign = 0;
  uint32_t channelMask = 0;
  uint64_t dataOffset = 0;
  uint64_t dataBytes = 0;
};

std::FILE* openWavFile(const fs::path& p) {
#ifdef _WIN32
  return _wfopen(p.c_str(), L"rb");
#else
  return std::fopen(p.c_str(), "rb");
#endif
}

bool parseWavHeader(std::FILE* f, WavHeader& out, std::string* err = nullptr) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  if (!f) return fail("cannot open wav");
  uint8_t riff[12];
  if (std::fread(riff, 1, 12, f) != 12) return fail("wav too small");
  if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return fail("not RIFF/WAVE");
  std::vector<uint8_t> fmt;
  bool haveFmt = false;
  bool haveData = false;
  for (int guard = 0; guard < 64 && !(haveFmt && haveData); ++guard) {
    uint8_t ch[8];
    if (std::fread(ch, 1, 8, f) != 8) break;
    uint32_t sz = static_cast<uint32_t>(ch[4]) | (static_cast<uint32_t>(ch[5]) << 8) |
                  (static_cast<uint32_t>(ch[6]) << 16) | (static_cast<uint32_t>(ch[7]) << 24);
    if (std::memcmp(ch, "fmt ", 4) == 0 && sz >= 16 && sz <= 256) {
      fmt.resize(sz);
      if (std::fread(fmt.data(), 1, sz, f) != sz) return fail("truncated fmt chunk");
      if (sz & 1) std::fseek(f, 1, SEEK_CUR);
      haveFmt = true;
    } else if (std::memcmp(ch, "data", 4) == 0) {
      out.dataOffset = static_cast<uint64_t>(std::ftell(f));
      std::fseek(f, 0, SEEK_END);
      const uint64_t fileEnd = static_cast<uint64_t>(std::ftell(f));
      out.dataBytes = (sz == 0xFFFFFFFFu || out.dataOffset + sz > fileEnd) ? fileEnd - out.dataOffset : sz;
      std::fseek(f, static_cast<long>(out.dataOffset), SEEK_SET);
      haveData = true;
    } else {
      if (sz > (1u << 26)) return fail("bad wav chunk size");
      std::fseek(f, static_cast<long>(sz + (sz & 1)), SEEK_CUR);
    }
  }
  if (!haveFmt || !haveData) return fail("wav missing fmt/data");
  auto u16 = [&](size_t o) { return static_cast<uint16_t>(fmt[o]) | (static_cast<uint16_t>(fmt[o + 1]) << 8); };
  auto u32 = [&](size_t o) {
    return static_cast<uint32_t>(fmt[o]) | (static_cast<uint32_t>(fmt[o + 1]) << 8) |
           (static_cast<uint32_t>(fmt[o + 2]) << 16) | (static_cast<uint32_t>(fmt[o + 3]) << 24);
  };
  const uint16_t tag = u16(0);
  out.channels = u16(2);
  out.sampleRate = static_cast<int>(u32(4));
  out.blockAlign = u16(12);
  const uint16_t bits = u16(14);
  bool isFloat = (tag == 3);
  if (tag == 0xFFFE && fmt.size() >= 40) {
    out.channelMask = u32(20);
    const uint16_t sub = u16(24);
    isFloat = (sub == 3);
  } else if (tag == 3 && fmt.size() >= 40) {
    out.channelMask = u32(20);
  }
  if (!isFloat || bits != 32 || out.channels <= 0 || out.sampleRate <= 0)
    return fail("wav is not 32-bit float PCM");
  if (out.blockAlign != out.channels * 4) return fail("unexpected wav blockAlign");
  if (out.dataBytes < static_cast<uint64_t>(out.blockAlign)) return fail("wav data empty");
  return true;
}

std::vector<int> buildChannelMap(const WavHeader& wh, const ic::LayoutTarget& layout) {
  const int dstN = layout.channelCount();
  std::vector<int> map(static_cast<size_t>(dstN), -1);
  if (dstN <= 0 || wh.channels <= 0) return map;
  if (wh.channelMask == 0) {
    for (int i = 0; i < dstN && i < wh.channels; ++i) map[static_cast<size_t>(i)] = i;
    return map;
  }
  std::vector<uint32_t> bits;
  for (int b = 0; b < 32; ++b)
    if (wh.channelMask & (1u << b)) bits.push_back(1u << b);
  if (static_cast<int>(bits.size()) != wh.channels) {
    for (int i = 0; i < dstN && i < wh.channels; ++i) map[static_cast<size_t>(i)] = i;
    return map;
  }
  for (int i = 0; i < dstN; ++i) {
    const uint32_t want = waveBitForSpeaker(layout.speakers[static_cast<size_t>(i)].name);
    auto it = std::find(bits.begin(), bits.end(), want);
    if (it != bits.end()) map[static_cast<size_t>(i)] = static_cast<int>(it - bits.begin());
  }
  return map;
}

std::string formatDuration(double sec) {
  char buf[64];
  int s = static_cast<int>(sec + 0.5);
  std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
  return buf;
}

struct Ec3Frame {
  size_t offset = 0;
  size_t size = 0;
};

bool splitEc3Frames(const std::vector<uint8_t>& data, std::vector<Ec3Frame>& out, std::string* err) {
  size_t pos = 0;
  while (pos + 5 <= data.size()) {
    if (!(data[pos] == 0x0B && data[pos + 1] == 0x77)) {
      // 同步字间可能有填充：向后搜索
      size_t next = pos + 1;
      while (next + 5 <= data.size() && !(data[next] == 0x0B && data[next + 1] == 0x77)) ++next;
      if (next + 5 > data.size()) break;
      pos = next;
    }
    const uint16_t frmsiz = static_cast<uint16_t>(((data[pos + 2] & 0x07) << 8) | data[pos + 3]);
    const size_t sz = static_cast<size_t>(frmsiz + 1) * 2;
    if (sz < 16 || pos + sz > data.size()) {
      if (err) *err = "invalid EC-3 syncframe size";
      return false;
    }
    out.push_back({pos, sz});
    pos += sz;
  }
  return !out.empty();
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
#endif

} // namespace

struct OpenJocCliDecoder::State {
  enum class Phase { Idle, Extracting, Inspecting, Rendering, Ready, Failed, Cancelled };

  std::string openjocExe;
  std::string ffmpegExe;
  std::string inputPath;
  std::string streamIndex;
  std::string preset;
  ic::LayoutTarget layout;
  int channels = 12;
  int sampleRate = 48000;
  double durationSec = 0.0;
  double durationProbeSec = 0.0;

  mutable std::mutex m;
  std::condition_variable cv;
  Phase phase = Phase::Idle;
  std::string status;
  std::string error;
  std::FILE* wavFile = nullptr;
  WavHeader wav;
  std::vector<int> channelMap;
  bool sanitized = false;
  int skippedAUs = 0;
  uint64_t readFrame = 0;
  uint64_t totalFrames = 0;
  int pendingSeekFrame = -1;

  std::atomic<bool> cancelled{false};
  void* procHandle = nullptr;

  ~State() {
    if (wavFile) std::fclose(wavFile);
  }

  void setPhase(Phase p, std::string s) {
    std::lock_guard<std::mutex> g(m);
    phase = p;
    status = std::move(s);
    cv.notify_all();
  }
  bool isCancelled() const { return cancelled.load(std::memory_order_relaxed); }
};

namespace {

struct ProcResult {
  int exitCode = -1;
  std::string output;
  bool cancelled = false;
};

ProcResult runProcess(const std::vector<std::string>& argv, const fs::path& outFile, const fs::path& errFile,
                      OpenJocCliDecoder::State* st, bool keepFiles = false) {
  ProcResult res;
#ifdef _WIN32
  std::wstring cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd.push_back(L' ');
    cmd += quoteWinArg(toWide(argv[i]));
  }
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE hOut = CreateFileW(outFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE hErr = CreateFileW(errFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE || hNul == INVALID_HANDLE_VALUE) {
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
  const BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                 &si, &pi);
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
  if (st->isCancelled()) {
    TerminateProcess(pi.hProcess, 1);
  }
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
  if (!keepFiles) {
    std::error_code ec;
    fs::remove(outFile, ec);
    fs::remove(errFile, ec);
  }
  return res;
}

std::vector<std::string> baseArgs(const std::string& exe) { return {exe}; }

bool inspectMalformedOamdAus(const OpenJocCliDecoder::State& st, const std::string& exe, const fs::path& ec3Path,
                             const fs::path& outPath, const fs::path& errPath, std::vector<int>& aus,
                             std::string& detail) {
  auto argv = baseArgs(exe);
  argv.insert(argv.end(), {"inspect", pathToUtf8(ec3Path), "--json"});
  auto* mutableSt = const_cast<OpenJocCliDecoder::State*>(&st);
  ProcResult pr = runProcess(argv, outPath, errPath, mutableSt, true);
  if (pr.exitCode != 0) {
    detail = "openjoc inspect failed: " + trimTail(pr.output, 300);
    return false;
  }
  lp::Json root;
  std::string jerr;
  if (!lp::Json::parse(readTextFile(outPath), root, &jerr)) {
    detail = "openjoc inspect JSON parse failed: " + jerr;
    return false;
  }
  aus.clear();
  const lp::Json* diag = root.find("diagnostics");
  if (!diag) return false;
  auto addFromIssue = [&](const lp::Json& it) {
    const std::string code = it.getString("code");
    if (code.find("OAMD") == std::string::npos) return;
    const lp::Json* au = it.find("au");
    if (au && au->isNumber()) aus.push_back(static_cast<int>(au->asInt()));
  };
  if (const lp::Json* issues = diag->find("issues"); issues && issues->isArray()) {
    for (const auto& it : issues->items()) addFromIssue(it);
  }
  if (aus.empty()) {
    if (const lp::Json* ff = diag->find("first_failure"); ff && ff->isObject()) addFromIssue(*ff);
  }
  std::sort(aus.begin(), aus.end());
  aus.erase(std::unique(aus.begin(), aus.end()), aus.end());
  return !aus.empty();
}

void workerMain(std::shared_ptr<OpenJocCliDecoder::State> st) {
  using Phase = OpenJocCliDecoder::State::Phase;
  const fs::path cacheDir = [&] {
#ifdef _WIN32
    const char* la = std::getenv("LOCALAPPDATA");
    fs::path base = (la && *la) ? pathFromUtf8(la) : fs::temp_directory_path();
    return base / "LuminousPlayer" / "openjoc_cache";
#else
    const char* home = std::getenv("HOME");
    fs::path base = (home && *home) ? pathFromUtf8(home) : fs::temp_directory_path();
    return base / ".cache" / "luminous_player" / "openjoc_cache";
#endif
  }();
  const fs::path workDir = fs::temp_directory_path() / "luminous_player_openjoc";
  std::error_code ec;
  fs::create_directories(cacheDir, ec);
  fs::create_directories(workDir, ec);

  // 缓存键：输入路径 + 大小 + mtime + 布局 + OpenJOC 路径
  std::string key = st->inputPath + "|" + std::to_string(static_cast<long long>(fs::file_size(pathFromUtf8(st->inputPath), ec))) +
                    "|" + std::to_string(static_cast<long long>(fs::last_write_time(pathFromUtf8(st->inputPath), ec).time_since_epoch().count())) +
                    "|" + st->preset + "|" + st->openjocExe;
  const std::string tag = fnv1aHex(key);
  const fs::path cacheWav = cacheDir / ("oj_" + tag + "_" + st->preset + ".wav");
  const std::string runId = tag + "_" + std::to_string(static_cast<unsigned long long>(
#ifdef _WIN32
      GetCurrentProcessId()
#else
      0
#endif
  )) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const fs::path ec3Path = workDir / ("oj_" + runId + ".ec3");
  const fs::path sanPath = workDir / ("oj_" + runId + "_san.ec3");
  const fs::path outTxt = workDir / ("oj_" + runId + ".out.txt");
  const fs::path errTxt = workDir / ("oj_" + runId + ".err.txt");
  const fs::path tmpWav = cacheDir / ("tmp_" + runId + ".wav");

  auto cleanup = [&] {
    fs::remove(ec3Path, ec);
    fs::remove(sanPath, ec);
    fs::remove(outTxt, ec);
    fs::remove(errTxt, ec);
    fs::remove(tmpWav, ec);
  };
  auto finishFailed = [&](const std::string& msg) {
    cleanup();
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Failed;
    st->error = msg;
    st->status = "对象渲染失败";
    st->cv.notify_all();
  };
  auto openWavIntoState = [&](const fs::path& wavPath) -> bool {
    std::FILE* f = openWavFile(wavPath);
    std::string err;
    WavHeader wh;
    if (!parseWavHeader(f, wh, &err)) {
      if (f) std::fclose(f);
      st->error = "OpenJOC output WAV invalid: " + err;
      return false;
    }
    auto map = buildChannelMap(wh, st->layout);
    bool anyMapped = false;
    for (int v : map)
      if (v >= 0) anyMapped = true;
    if (!anyMapped) {
      std::fclose(f);
      st->error = "OpenJOC output channel mask cannot map to target layout";
      return false;
    }
    std::fseek(f, static_cast<long>(wh.dataOffset), SEEK_SET);
    st->wavFile = f;
    st->wav = wh;
    st->channelMap = std::move(map);
    st->sampleRate = wh.sampleRate;
    st->channels = st->layout.channelCount();
    st->totalFrames = wh.dataBytes / static_cast<uint64_t>(wh.blockAlign);
    st->durationSec = st->sampleRate > 0 ? static_cast<double>(st->totalFrames) / st->sampleRate : st->durationProbeSec;
    st->readFrame = 0;
    return true;
  };

  // 1) 命中缓存直接使用
  if (fileExists(cacheWav)) {
    std::lock_guard<std::mutex> g(st->m);
    if (openWavIntoState(cacheWav)) {
      st->phase = Phase::Ready;
      st->status = "OpenJOC 对象渲染就绪（缓存）";
      st->cv.notify_all();
      return;
    }
    st->wavFile = nullptr; // 缓存损坏则忽略错误，重新渲染
    st->error.clear();
  }
  if (st->isCancelled()) {
    cleanup();
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Cancelled;
    st->cv.notify_all();
    return;
  }

  // 2) ffmpeg 抽取 E-AC-3 裸流（避免 OpenJOC 依赖 ffprobe/仅支持 MP4 的限制，也便于统一修正首帧）
  {
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Extracting;
    st->status = "抽取 E-AC-3 码流…";
    st->cv.notify_all();
  }
  {
    std::vector<std::string> argv = {st->ffmpegExe, "-nostdin", "-hide_banner", "-v", "error", "-y",
                                     "-i", st->inputPath, "-map", st->streamIndex, "-vn", "-sn", "-dn",
                                     "-c:a", "copy", "-f", "eac3", pathToUtf8(ec3Path)};
    ProcResult pr = runProcess(argv, outTxt, errTxt, st.get());
    if (pr.cancelled || st->isCancelled()) {
      cleanup();
      std::lock_guard<std::mutex> g(st->m);
      st->phase = Phase::Cancelled;
      st->cv.notify_all();
      return;
    }
    if (pr.exitCode != 0 || !fileExists(ec3Path)) {
      finishFailed("ffmpeg 抽取 E-AC-3 失败: " + trimTail(pr.output, 300));
      return;
    }
  }

  // 3) OpenJOC 渲染（直接尝试；若因异常 OAMD 帧被拒，定位并跳过该 AU 后以 observed-vendor-compat 重试）
  auto renderWith = [&](const fs::path& inEc3, const fs::path& outWav, bool compat, std::string& log) {
    std::vector<std::string> argv = {st->openjocExe, "render-joc", pathToUtf8(inEc3), "--layout", st->preset,
                                     "--output", pathToUtf8(outWav), "--no-progress", "--overwrite"};
    if (compat) {
      argv.push_back("--validation-profile");
      argv.push_back("observed-vendor-compat");
    }
    ProcResult pr = runProcess(argv, outTxt, errTxt, st.get());
    log = pr.output;
    if (pr.cancelled || st->isCancelled()) return -2;
    return pr.exitCode;
  };

  {
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Rendering;
    st->status = "OpenJOC 正在渲染 " + st->preset + " 对象（首次约 30 秒，之后有缓存）…";
    st->cv.notify_all();
  }
  fs::remove(tmpWav, ec);
  std::string renderLog;
  int rc = renderWith(ec3Path, tmpWav, false, renderLog);
  if (rc == -2) {
    cleanup();
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Cancelled;
    st->cv.notify_all();
    return;
  }
  bool usedCompat = false;
  fs::path renderedWav = tmpWav;
  if (rc != 0) {
    std::string logLower = lower(renderLog);
    if (logLower.find("oamd") != std::string::npos || logLower.find("profile-rejection") != std::string::npos) {
      {
        std::lock_guard<std::mutex> g(st->m);
        st->phase = Phase::Inspecting;
        st->status = "OpenJOC 检查到保留 OAMD 帧，尝试跳过异常访问单元…";
        st->cv.notify_all();
      }
      std::vector<int> badAus;
      std::string detail;
      if (inspectMalformedOamdAus(*st, st->openjocExe, ec3Path, outTxt, errTxt, badAus, detail) &&
          !badAus.empty() && badAus.size() <= 8) {
        std::ifstream in(ec3Path, std::ios::binary);
        std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<Ec3Frame> frames;
        std::string ferr;
        if (splitEc3Frames(raw, frames, &ferr)) {
          std::vector<uint8_t> patched;
          patched.reserve(raw.size());
          for (size_t i = 0; i < frames.size(); ++i) {
            if (std::binary_search(badAus.begin(), badAus.end(), static_cast<int>(i))) continue;
            patched.insert(patched.end(), raw.begin() + static_cast<std::ptrdiff_t>(frames[i].offset),
                           raw.begin() + static_cast<std::ptrdiff_t>(frames[i].offset + frames[i].size));
          }
          {
            std::ofstream out(sanPath, std::ios::binary);
            out.write(reinterpret_cast<const char*>(patched.data()), static_cast<std::streamsize>(patched.size()));
          }
          fs::remove(tmpWav, ec);
          {
            std::lock_guard<std::mutex> g(st->m);
            st->phase = Phase::Rendering;
            st->status = "OpenJOC 重试对象渲染（跳过 " + std::to_string(badAus.size()) + " 个异常 OAMD 帧）…";
            st->cv.notify_all();
          }
          std::string log2;
          rc = renderWith(sanPath, tmpWav, true, log2);
          renderLog = log2;
          usedCompat = true;
          st->sanitized = true;
          st->skippedAUs = static_cast<int>(badAus.size());
        }
      }
    }
  }
  if (rc == -2) {
    cleanup();
    std::lock_guard<std::mutex> g(st->m);
    st->phase = Phase::Cancelled;
    st->cv.notify_all();
    return;
  }
  if (rc != 0 || !fileExists(tmpWav)) {
    std::string msg = "OpenJOC 对象渲染失败";
    const std::string tail = trimTail(renderLog, 400);
    if (!tail.empty()) msg += ": " + tail;
    if (usedCompat) msg += "（已尝试跳过异常 OAMD 帧与兼容模式）";
    finishFailed(msg);
    return;
  }

  // 4) 同目录原子替换进缓存
  fs::remove(cacheWav, ec);
  fs::rename(tmpWav, cacheWav, ec);
  if (ec) {
    ec.clear();
    fs::copy_file(tmpWav, cacheWav, fs::copy_options::overwrite_existing, ec);
  }
  cleanup();
  if (!fileExists(cacheWav)) {
    finishFailed("OpenJOC 渲染完成但缓存写入失败");
    return;
  }

  // 5) 打开 WAV 并切换 Ready
  {
    std::lock_guard<std::mutex> g(st->m);
    if (st->isCancelled()) {
      st->phase = Phase::Cancelled;
      st->cv.notify_all();
      return;
    }
    if (!openWavIntoState(cacheWav)) {
      st->phase = Phase::Failed;
      st->status = "对象渲染失败";
      st->cv.notify_all();
      return;
    }
    st->phase = Phase::Ready;
    st->status = st->sanitized
                     ? ("OpenJOC 对象渲染就绪（跳过 " + std::to_string(st->skippedAUs) + " 个异常 OAMD 帧）")
                     : "OpenJOC 对象渲染就绪";
    st->cv.notify_all();
  }
}

} // namespace

OpenJocCliDecoder::OpenJocCliDecoder(std::string openjocExe, std::string ffmpegExe) {
  st_ = std::make_shared<State>();
  st_->openjocExe = openjocExe.empty() ? locateOpenJoc() : std::move(openjocExe);
  st_->ffmpegExe = ffmpegExe.empty() ? FfmpegCliDecoder::locateFfmpeg() : std::move(ffmpegExe);
}

OpenJocCliDecoder::~OpenJocCliDecoder() { cancel(); }

std::string OpenJocCliDecoder::locateOpenJoc() {
  auto valid = [](const fs::path& p) { return fileExists(p); };
  if (const char* env = std::getenv("LP_OPENJOC"); env && *env) {
    fs::path p = pathFromUtf8(env);
    std::error_code ec;
    if (fs::is_directory(p, ec)) {
#ifdef _WIN32
      p /= "openjoc.exe";
#else
      p /= "openjoc";
#endif
    }
    if (valid(p)) return pathToUtf8(p);
  }
#ifdef _WIN32
  const char* exe = "openjoc.exe";
  const char sep = ';';
#else
  const char* exe = "openjoc";
  const char sep = ':';
#endif
  if (const char* pathEnv = std::getenv("PATH")) {
    std::string all(pathEnv);
    size_t start = 0;
    while (start <= all.size()) {
      const size_t end = all.find(sep, start);
      std::string dir = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
      if (!dir.empty()) {
        fs::path cand = pathFromUtf8(dir) / exe;
        if (valid(cand)) return pathToUtf8(cand);
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  return {};
}

bool OpenJocCliDecoder::available() const { return !st_->openjocExe.empty() && !st_->ffmpegExe.empty(); }

bool OpenJocCliDecoder::open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) {
  cancel();
  st_ = std::make_shared<State>();
  st_->openjocExe = locateOpenJoc();
  st_->ffmpegExe = FfmpegCliDecoder::locateFfmpeg();
  if (st_->openjocExe.empty()) {
    st_->error = "OpenJOC executable not found (set LP_OPENJOC)";
    st_->phase = State::Phase::Failed;
    return false;
  }
  if (st_->ffmpegExe.empty()) {
    st_->error = "ffmpeg executable not found (set LP_FFMPEG)";
    st_->phase = State::Phase::Failed;
    return false;
  }
  st_->inputPath = info.path;
  st_->streamIndex = track.streamIndex >= 0 ? ("0:" + std::to_string(track.streamIndex)) : "0:a:0";
  st_->preset = supportedPresetFor(target);
  st_->layout = ic::makeBuiltinLayout(st_->preset);
  if (st_->layout.empty()) {
    st_->preset = "7.1.4";
    st_->layout = ic::makeBuiltinLayout("7.1.4");
  }
  st_->channels = st_->layout.channelCount();
  st_->sampleRate = track.sampleRate > 0 ? track.sampleRate : 48000;
  st_->durationProbeSec = track.durationSec > 0.0 ? track.durationSec : info.durationSec;
  st_->durationSec = st_->durationProbeSec;
  st_->phase = State::Phase::Idle;
  st_->status = "OpenJOC 准备中…";

  auto shared = st_;
  std::thread([shared] { workerMain(shared); }).detach();
  return true;
}

const ic::LayoutTarget& OpenJocCliDecoder::outputLayout() const { return st_->layout; }

bool OpenJocCliDecoder::isPreparing() const {
  std::lock_guard<std::mutex> g(st_->m);
  switch (st_->phase) {
    case State::Phase::Idle:
    case State::Phase::Extracting:
    case State::Phase::Inspecting:
    case State::Phase::Rendering:
      return true;
    default:
      return false;
  }
}

std::string OpenJocCliDecoder::preparingStatus() const {
  std::lock_guard<std::mutex> g(st_->m);
  return st_->status;
}

std::string OpenJocCliDecoder::lastError() const {
  if (!st_) return {};
  std::lock_guard<std::mutex> g(st_->m);
  return st_->error;
}
bool OpenJocCliDecoder::wasSanitized() const { return st_->sanitized; }
int OpenJocCliDecoder::skippedAccessUnits() const { return st_->skippedAUs; }

void OpenJocCliDecoder::cancel() {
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

void OpenJocCliDecoder::seek(int64_t ptsUs) {
  if (!st_) return;
  std::lock_guard<std::mutex> g(st_->m);
  if (st_->phase != State::Phase::Ready || !st_->wavFile) {
    // 尚在准备：记录目标帧，就绪/读取时生效（readFrames 会按 readFrame 定位）
    if (ptsUs < 0) ptsUs = 0;
    st_->pendingSeekFrame = static_cast<int>(ptsUs * st_->sampleRate / 1000000);
    return;
  }
  if (ptsUs < 0) ptsUs = 0;
  uint64_t frame = static_cast<uint64_t>(ptsUs * st_->sampleRate / 1000000);
  if (frame > st_->totalFrames) frame = st_->totalFrames;
  const uint64_t off = st_->wav.dataOffset + frame * static_cast<uint64_t>(st_->wav.blockAlign);
  std::fseek(st_->wavFile, static_cast<long>(off), SEEK_SET);
  st_->readFrame = frame;
}

double OpenJocCliDecoder::durationSec() const {
  std::lock_guard<std::mutex> g(st_->m);
  return st_->durationSec > 0.0 ? st_->durationSec : st_->durationProbeSec;
}

int OpenJocCliDecoder::sampleRate() const {
  std::lock_guard<std::mutex> g(st_->m);
  return st_->sampleRate;
}

int OpenJocCliDecoder::readFrames(float* const* planar, int maxFrames) {
  if (!st_ || maxFrames <= 0 || !planar) return 0;
  std::unique_lock<std::mutex> lk(st_->m);
  st_->cv.wait(lk, [&] {
    return st_->phase == State::Phase::Ready || st_->phase == State::Phase::Failed ||
           st_->phase == State::Phase::Cancelled;
  });
  if (st_->phase != State::Phase::Ready || !st_->wavFile) return -1;
  if (st_->pendingSeekFrame >= 0) {
    uint64_t frame = static_cast<uint64_t>(std::max(0, st_->pendingSeekFrame));
    if (frame > st_->totalFrames) frame = st_->totalFrames;
    const uint64_t off = st_->wav.dataOffset + frame * static_cast<uint64_t>(st_->wav.blockAlign);
    std::fseek(st_->wavFile, static_cast<long>(off), SEEK_SET);
    st_->readFrame = frame;
    st_->pendingSeekFrame = -1;
  }
  const int srcCh = st_->wav.channels;
  const int dstCh = st_->channels;
  std::vector<float> inter(static_cast<size_t>(maxFrames) * static_cast<size_t>(srcCh));
  const size_t gotFloats = std::fread(inter.data(), sizeof(float), inter.size(), st_->wavFile);
  const int frames = static_cast<int>(gotFloats / static_cast<size_t>(srcCh));
  if (frames <= 0) return 0;
  for (int c = 0; c < dstCh; ++c) {
    if (!planar[c]) continue;
    const int src = c < static_cast<int>(st_->channelMap.size()) ? st_->channelMap[static_cast<size_t>(c)] : -1;
    if (src < 0) {
      std::memset(planar[c], 0, sizeof(float) * static_cast<size_t>(frames));
      continue;
    }
    for (int i = 0; i < frames; ++i)
      planar[c][i] = inter[static_cast<size_t>(i) * static_cast<size_t>(srcCh) + static_cast<size_t>(src)];
  }
  st_->readFrame += static_cast<uint64_t>(frames);
  return frames;
}

} // namespace lp