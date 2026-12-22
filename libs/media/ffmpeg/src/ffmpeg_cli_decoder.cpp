#include "lp/ffmpeg_cli_decoder.h"

#include "ic/layout.h"
#include "ic/types.h"
#include "lp/executable_path.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace lp {
namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool fileExists(const std::string& p) {
  if (p.empty()) return false;
  std::FILE* f = nullptr;
#ifdef _WIN32
  if (fopen_s(&f, p.c_str(), "rb") != 0) f = nullptr;
#else
  f = std::fopen(p.c_str(), "rb");
#endif
  if (!f) return false;
  std::fclose(f);
  return true;
}

ic::Speaker mkSpk(const std::string& name) {
  ic::Speaker s;
  s.name = name;
  auto set = [&](float az, float el, bool lfe = false) {
    s.azimuthDeg = az;
    s.elevationDeg = el;
    s.isLfe = lfe;
  };
  if (name == "L") set(-30, 0);
  else if (name == "R") set(30, 0);
  else if (name == "C") set(0, 0);
  else if (name == "LFE") set(0, -30, true);
  else if (name == "Ls") set(-90, 0);
  else if (name == "Rs") set(90, 0);
  else if (name == "Lb") set(-135, 0);
  else if (name == "Rb") set(135, 0);
  else if (name == "Lw") set(-60, 0);
  else if (name == "Rw") set(60, 0);
  else if (name == "Cb") set(180, 0);
  else if (name == "Ltf") set(-45, 45);
  else if (name == "Rtf") set(45, 45);
  else if (name == "Ltr") set(-135, 45);
  else if (name == "Rtr") set(135, 45);
  else if (name == "Ctr") set(0, 45);
  else set(0, 0);
  return s;
}

#ifdef _WIN32
std::wstring toWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
std::wstring quoteW(const std::wstring& s) {
  std::wstring out = L"\"";
  size_t bs = 0;
  for (wchar_t c : s) {
    if (c == L'\\') { ++bs; continue; }
    if (c == L'"') { out.append(bs * 2 + 1, L'\\'); out.push_back(L'"'); bs = 0; continue; }
    out.append(bs, L'\\'); bs = 0; out.push_back(c);
  }
  out.append(bs * 2, L'\\'); out.push_back(L'"');
  return out;
}
#endif

} // namespace

std::string FfmpegCliDecoder::locateFfmpeg() {
  if (const char* env = std::getenv("LP_FFMPEG"); env && fileExists(env)) return env;
#ifdef _WIN32
  const char* exe = "ffmpeg.exe";
  const char sep = ';';
#else
  const char* exe = "ffmpeg";
  const char sep = ':';
#endif
  // macOS .app / 打包布局：优先使用与可执行文件同目录的内置工具（Finder 启动时 PATH 很有限）。
  if (const std::string bundled = lp::findAdjacentExecutable(exe); !bundled.empty()) return bundled;
  if (const char* pathEnv = std::getenv("PATH")) {
    std::string all(pathEnv);
    size_t start = 0;
    while (start <= all.size()) {
      const size_t end = all.find(sep, start);
      std::string dir = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
      if (!dir.empty()) {
        const std::string cand = dir + "/" + exe;
        if (fileExists(cand)) return cand;
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  return {};
}

ic::LayoutTarget FfmpegCliDecoder::layoutFromFfmpegLayout(const std::string& layoutName, int channels,
                                                           const ic::LayoutTarget& fallbackTarget) {
  // ffmpeg 原生通道顺序（按 AVChannel 枚举升序）
  static const std::pair<const char*, std::vector<const char*>> kTable[] = {
      {"mono", {"C"}},
      {"stereo", {"L", "R"}},
      {"2.1", {"L", "R", "LFE"}},
      {"3.0", {"L", "R", "C"}},
      {"3.0(back)", {"L", "R", "Cb"}},
      {"4.0", {"L", "R", "Lb", "Rb"}},
      {"quad", {"L", "R", "Lb", "Rb"}},
      {"quad(side)", {"L", "R", "Ls", "Rs"}},
      {"3.1", {"L", "R", "C", "LFE"}},
      {"5.0", {"L", "R", "C", "Lb", "Rb"}},
      {"5.0(side)", {"L", "R", "C", "Ls", "Rs"}},
      {"4.1", {"L", "R", "LFE", "Cb"}},
      {"5.1", {"L", "R", "C", "LFE", "Lb", "Rb"}},
      {"5.1(side)", {"L", "R", "C", "LFE", "Ls", "Rs"}},
      {"6.0", {"L", "R", "C", "Cb", "Ls", "Rs"}},
      {"6.0(front)", {"L", "R", "Lw", "Rw", "Ls", "Rs"}},
      {"hexagonal", {"L", "R", "C", "Cb", "Ls", "Rs"}},
      {"6.1", {"L", "R", "C", "LFE", "Cb", "Ls", "Rs"}},
      {"6.1(back)", {"L", "R", "C", "LFE", "Lb", "Rb", "Cb"}},
      {"6.1(front)", {"L", "R", "LFE", "Lw", "Rw", "Cb", "Ls", "Rs"}},
      {"7.0", {"L", "R", "C", "Lb", "Rb", "Ls", "Rs"}},
      {"7.0(front)", {"L", "R", "C", "Lw", "Rw", "Ls", "Rs"}},
      {"7.1", {"L", "R", "C", "LFE", "Lb", "Rb", "Ls", "Rs"}},
      {"7.1(wide)", {"L", "R", "C", "LFE", "Lb", "Rb", "Lw", "Rw"}},
      {"7.1(wide-side)", {"L", "R", "C", "LFE", "Ls", "Rs", "Lw", "Rw"}},
      {"5.1.2", {"L", "R", "C", "LFE", "Lb", "Rb", "Ltf", "Rtf"}},
      {"5.1.4", {"L", "R", "C", "LFE", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"}},
      {"7.1.2", {"L", "R", "C", "LFE", "Lb", "Rb", "Ls", "Rs", "Ltf", "Rtf"}},
      {"7.1.4", {"L", "R", "C", "LFE", "Lb", "Rb", "Ls", "Rs", "Ltf", "Rtf", "Ltr", "Rtr"}},
  };
  const std::string key = lower(layoutName);
  for (const auto& kv : kTable) {
    if (key == kv.first && static_cast<int>(kv.second.size()) == channels) {
      ic::LayoutTarget t;
      t.name = "ffmpeg:" + std::string(kv.first);
      for (const char* n : kv.second) t.speakers.push_back(mkSpk(n));
      return t;
    }
  }
  // 未知布局名：通道数一致时按目标布局顺序兜底；否则按通道数猜内置布局
  if (!fallbackTarget.empty() && fallbackTarget.channelCount() == channels) return fallbackTarget;
  switch (channels) {
    case 2: return ic::makeBuiltinLayout("2.0");
    case 6: return ic::makeBuiltinLayout("5.1");
    case 8: return ic::makeBuiltinLayout("7.1");
    case 10: return ic::makeBuiltinLayout("5.1.4");
    case 12: return ic::makeBuiltinLayout("7.1.4");
    case 16: return ic::makeBuiltinLayout("9.1.6");
    default: break;
  }
  ic::LayoutTarget t;
  t.name = "generic-" + std::to_string(channels);
  for (int i = 0; i < channels; ++i) t.speakers.push_back(mkSpk("CH" + std::to_string(i + 1)));
  return t;
}

FfmpegCliDecoder::FfmpegCliDecoder(std::string ffmpegExe) : exe_(std::move(ffmpegExe)) {
  if (exe_.empty()) exe_ = locateFfmpeg();
}

FfmpegCliDecoder::~FfmpegCliDecoder() { stopProcess(); }

bool FfmpegCliDecoder::open(const ic::MediaInfo& info, const ic::TrackInfo& track, const ic::LayoutTarget& target) {
  stopProcess();
  err_.clear();
  failed_ = false;
  if (exe_.empty()) exe_ = locateFfmpeg();
  if (exe_.empty()) {
    err_ = "ffmpeg executable not found (set LP_FFMPEG)";
    failed_ = true;
    return false;
  }
  path_ = info.path;
  streamIndex_ = static_cast<int>(track.streamIndex);
  sampleRate_ = track.sampleRate > 0 ? track.sampleRate : 48000;
  durationSec_ = track.durationSec > 0.0 ? track.durationSec : info.durationSec;
  int channels = track.channels > 0 ? track.channels : target.channelCount();
  if (channels <= 0) channels = 2;
  layout_ = layoutFromFfmpegLayout(track.layoutName, channels, target);
  channels_ = layout_.channelCount();
  return startProcess(0);
}

bool FfmpegCliDecoder::startProcess(int64_t startUs) {
  stopProcess();
  fbuf_.clear();
  fpos_ = 0;
  carry_.clear();
  if (channels_ <= 0) {
    err_ = "invalid channel count";
    failed_ = true;
    return false;
  }
  const std::string mapArg =
      streamIndex_ >= 0 ? ("0:" + std::to_string(streamIndex_)) : std::string("0:a:0");
  std::string cmd = "\"" + exe_ + "\" -nostdin -hide_banner -v error -y ";
  if (startUs > 0) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6f", static_cast<double>(startUs) / 1e6);
    cmd += "-ss " + std::string(buf) + " ";
  }
  cmd += "-i \"" + path_ + "\" -map " + mapArg +
         " -vn -sn -dn -f f32le -acodec pcm_f32le -ac " + std::to_string(channels_) + " -ar " +
         std::to_string(sampleRate_) + " pipe:1";
#ifdef _WIN32
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE hRead = nullptr, hWrite = nullptr;
  if (!CreatePipe(&hRead, &hWrite, &sa, 1 << 20)) {
    err_ = "CreatePipe failed";
    failed_ = true;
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
    err_ = "failed to launch ffmpeg";
    failed_ = true;
    return false;
  }
  CloseHandle(pi.hThread);
  pipe_ = hRead;
  proc_ = pi.hProcess;
#else
  (void)startUs;
  // POSIX 兜底：popen（与 Windows 实现行为一致，仅用于非 Windows 调试）
  std::FILE* f = popen(cmd.c_str(), "r");
  if (!f) {
    err_ = "failed to launch ffmpeg";
    failed_ = true;
    return false;
  }
  pipe_ = f;
  proc_ = nullptr;
#endif
  return true;
}

void FfmpegCliDecoder::stopProcess() {
#ifdef _WIN32
  if (pipe_) {
    CloseHandle(static_cast<HANDLE>(pipe_));
    pipe_ = nullptr;
  }
  if (proc_) {
    HANDLE h = static_cast<HANDLE>(proc_);
    if (WaitForSingleObject(h, 500) == WAIT_TIMEOUT) {
      TerminateProcess(h, 1);
      WaitForSingleObject(h, 1000);
    }
    CloseHandle(h);
    proc_ = nullptr;
  }
#else
  if (pipe_) {
    pclose(static_cast<std::FILE*>(pipe_));
    pipe_ = nullptr;
  }
#endif
  fbuf_.clear();
  fpos_ = 0;
  carry_.clear();
}

int FfmpegCliDecoder::readFrames(float* const* planar, int maxFrames) {
  if (failed_ || !pipe_ || channels_ <= 0 || maxFrames <= 0 || !planar) return failed_ ? -1 : 0;
  const int want = maxFrames;
  int produced = 0;
  const size_t ch = static_cast<size_t>(channels_);
  while (produced < want) {
    const size_t avail = (fbuf_.size() - fpos_) / ch;
    if (avail > 0) {
      const int n = static_cast<int>(std::min<size_t>(avail, static_cast<size_t>(want - produced)));
      for (int i = 0; i < n; ++i) {
        const size_t base = fpos_ + static_cast<size_t>(i) * ch;
        for (int c = 0; c < channels_; ++c)
          if (planar[c]) planar[c][produced + i] = fbuf_[base + static_cast<size_t>(c)];
      }
      produced += n;
      fpos_ += static_cast<size_t>(n) * ch;
      if (fpos_ >= fbuf_.size()) {
        fbuf_.clear();
        fpos_ = 0;
      }
      continue;
    }
    // 需要更多数据
    uint8_t chunk[32768];
    unsigned long got = 0;
    bool ok = false;
#ifdef _WIN32
    DWORD g = 0;
    ok = ReadFile(static_cast<HANDLE>(pipe_), chunk, sizeof(chunk), &g, nullptr) != 0;
    got = g;
#else
    const size_t g = std::fread(chunk, 1, sizeof(chunk), static_cast<std::FILE*>(pipe_));
    ok = g > 0 || std::feof(static_cast<std::FILE*>(pipe_));
    got = g;
#endif
    if (!ok || got == 0) break; // EOF 或读错误
    // 拼接残留字节 → float
    size_t offset = 0;
    if (!carry_.empty()) {
      while (carry_.size() < 4 && offset < got) carry_.push_back(chunk[offset++]);
      if (carry_.size() == 4) {
        float v;
        std::memcpy(&v, carry_.data(), 4);
        fbuf_.push_back(v);
        carry_.clear();
      }
    }
    const size_t floats = (got - offset) / 4;
    const size_t oldSize = fbuf_.size();
    fbuf_.resize(oldSize + floats);
    if (floats > 0) std::memcpy(fbuf_.data() + oldSize, chunk + offset, floats * 4);
    offset += floats * 4;
    while (offset < got) carry_.push_back(chunk[offset++]);
  }
  return produced;
}

void FfmpegCliDecoder::seek(int64_t ptsUs) {
  if (ptsUs < 0) ptsUs = 0;
  if (failed_ && exe_.empty()) return;
  startProcess(ptsUs);
}

} // namespace lp