#include "lp/ffprobe_probe.h"

#include "lp/eac3_bitstream.h"
#include "lp/executable_path.h"
#include "lp/json.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace lp {
namespace {

#ifdef _WIN32
// Windows：直接 CreateProcessW + 管道（不经过 cmd.exe，避免引号/路径解析问题，且支持 Unicode 路径）
static std::wstring toWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
static std::wstring quoteW(const std::wstring& s) {
  std::wstring out = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : s) {
    if (c == L'\\') { ++backslashes; continue; }
    if (c == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
      out.push_back(L'"');
      backslashes = 0;
      continue;
    }
    out.append(backslashes, L'\\');
    backslashes = 0;
    out.push_back(c);
  }
  out.append(backslashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}
// 返回退出码；stdout+stderr 合并写入 outText
static int runProcessCapture(const std::string& exe, const std::vector<std::string>& args, std::string& outText) {
  outText.clear();
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE hRead = nullptr, hWrite = nullptr;
  if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return -1;
  SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
  std::wstring cmd = quoteW(toWide(exe));
  for (const auto& a : args) { cmd += L' '; cmd += quoteW(toWide(a)); }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = hWrite;
  si.hStdError = hWrite;
  si.hStdInput = nullptr;
  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(hWrite);
  if (!ok) { CloseHandle(hRead); return -1; }
  char buf[8192];
  DWORD got = 0;
  while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) outText.append(buf, got);
  CloseHandle(hRead);
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return static_cast<int>(code);
}

// 二进制安全版本：stderr 丢弃到 NUL，stdout 原样写入 outBytes（用于抽取 E-AC-3 裸流）
static int runProcessCaptureBinary(const std::string& exe, const std::vector<std::string>& args,
                                   std::string& outBytes) {
  outBytes.clear();
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE hRead = nullptr, hWrite = nullptr;
  if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return -1;
  SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
  HANDLE hNul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  std::wstring cmd = quoteW(toWide(exe));
  for (const auto& a : args) { cmd += L' '; cmd += quoteW(toWide(a)); }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = hWrite;
  si.hStdError = hNul ? hNul : hWrite;
  si.hStdInput = nullptr;
  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(hWrite);
  if (hNul) CloseHandle(hNul);
  if (!ok) { CloseHandle(hRead); return -1; }
  char buf[8192];
  DWORD got = 0;
  while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) outBytes.append(buf, got);
  CloseHandle(hRead);
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return static_cast<int>(code);
}
#endif

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
bool containsCI(const std::string& hay, const std::string& needle) {
  return lower(hay).find(lower(needle)) != std::string::npos;
}
bool fileExists(const std::string& p) {
  if (p.empty()) return false;
  // 内部路径均为 UTF-8；Windows 下必须走宽字符 API，否则含中文/非 ASCII 的路径 fopen 会失败。
#ifdef _WIN32
  std::FILE* f = _wfopen(toWide(p).c_str(), L"rb");
#else
  std::FILE* f = std::fopen(p.c_str(), "rb");
#endif
  if (!f) return false;
  std::fclose(f);
  return true;
}
std::string quoteArg(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else out.push_back(c);
  }
  out.push_back('"');
  return out;
}

#ifndef _WIN32
static int runProcessCaptureBinary(const std::string& exe, const std::vector<std::string>& args,
                                   std::string& outBytes) {
  outBytes.clear();
  std::string cmd = quoteArg(exe);
  for (const auto& a : args) { cmd += " "; cmd += quoteArg(a); }
  cmd += " 2>/dev/null";
  std::FILE* pipe = popen(cmd.c_str(), "r");
  if (!pipe) return -1;
  std::array<char, 8192> buf{};
  size_t got = 0;
  while ((got = std::fread(buf.data(), 1, buf.size(), pipe)) > 0) outBytes.append(buf.data(), got);
  return pclose(pipe);
}
#endif

// 查找 ffmpeg 可执行文件（与 locateFfprobe 相同的查找顺序：环境变量 → PATH）
std::string locateFfmpegExe() {
  if (const char* env = std::getenv("LP_FFMPEG"); env && fileExists(env)) return env;
#ifdef _WIN32
  const char* exe = "ffmpeg.exe";
  const char sep = ';';
#else
  const char* exe = "ffmpeg";
  const char sep = ':';
#endif
  if (const std::string bundled = lp::findAdjacentExecutable(exe); !bundled.empty()) return bundled;
  if (const char* pathEnv = std::getenv("PATH")) {
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, sep)) {
      if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
      if (dir.empty()) continue;
      const std::string cand = dir + "/" + exe;
      if (fileExists(cand)) return cand;
    }
  }
  return {};
}

// 用 ffmpeg CLI 从容器里抽取某条 E-AC-3 轨的前 1 s 裸流（-c copy，不解码）。
// 返回空串表示抽取不可用（ffmpeg 缺失 / 该轨不是独立可抽取的 E-AC-3 / 无数据）。
std::string extractEc3ElementaryStream(const std::string& ffmpeg, const std::string& path,
                                       int64_t streamIndex) {
  if (ffmpeg.empty() || streamIndex < 0) return {};
  const std::vector<std::string> args = {
      "-v", "error", "-nostdin", "-i", path, "-map", "0:" + std::to_string(streamIndex),
      "-c:a", "copy", "-t", "1", "-f", "eac3", "pipe:1"};
  std::string bytes;
  const int rc = runProcessCaptureBinary(ffmpeg, args, bytes);
  if (rc != 0 || bytes.size() < 6) return {};
  return bytes;
}

// M1 码流级 / 容器级 JOC 交叉验证（PRD §6.1.1）：
//   1) 容器级：MP4/MOV 解析 ec-3 sample entry 下的 dec3 盒；MKV 解析 A_EAC3 的 CodecPrivate；
//   2) 码流级：ffmpeg CLI 抽取 ≤1 s E-AC-3 裸流 → 逐 syncframe 解析头部至 addbsi，
//      查找 flag_ec3_extension_type_a + complexity_index_type_a（ETSI TS 103 420 §8.3）；
//   3) 交叉：码流级确认且与容器级一致 → 置信度 HIGH；冲突只信码流级并告警；码流级不可用则
//      保留标签/编码参数级结论并保留 WARN_JOC_UNVERIFIED。
void refineJocWithBitstream(const std::string& path, ic::MediaInfo& info, const std::string& ffmpeg) {
  std::vector<size_t> eac3Idx;
  for (size_t i = 0; i < info.tracks.size(); ++i)
    if (info.tracks[i].type == ic::TrackType::Audio && info.tracks[i].codec == ic::Codec::Eac3)
      eac3Idx.push_back(i);
  if (eac3Idx.empty()) return;

  // 保存 parse 阶段由标签/编码参数得到的 JOC 判断（暂态）
  std::vector<bool> tagJoc(eac3Idx.size(), false);
  for (size_t k = 0; k < eac3Idx.size(); ++k) tagJoc[k] = info.tracks[eac3Idx[k]].hasJOC;
  // 清掉 parse 阶段的未验证告警；下面按每轨实际情况重新给出
  info.warnings.erase(std::remove_if(info.warnings.begin(), info.warnings.end(),
                                     [](const ic::Warning& w) { return w.code == "WARN_JOC_UNVERIFIED"; }),
                      info.warnings.end());

  // ---- 1) 容器级 ----
  std::vector<Ec3Dec3Box> boxes;
  if (info.container == ic::Container::Mp4 || info.container == ic::Container::Mov) {
    findDec3BoxesInMp4(path, boxes);
  } else if (info.container == ic::Container::Mkv) {
    std::vector<std::vector<std::uint8_t>> privs;
    findEac3CodecPrivatesInMkv(path, privs);
    for (const auto& pv : privs) {
      Ec3Dec3Box b;
      if (parseEc3SpecificBox(pv.data(), pv.size(), b)) boxes.push_back(b);
    }
  }

  bool anyHigh = false;
  for (size_t k = 0; k < eac3Idx.size(); ++k) {
    auto& ti = info.tracks[eac3Idx[k]];
    ti.jocBitstreamChecked = false;
    ti.jocBitstreamJoc = false;
    ti.jocDec3Present = false;
    ti.jocDec3Joc = false;
    ti.jocCrossVerified = false;
    ti.jocComplexityIndex = -1;
    if (k < boxes.size()) {
      const auto& b = boxes[k];
      ti.jocDec3Present = true;
      ti.jocDec3Joc = b.joc;
      if (b.joc) ti.jocComplexityIndex = b.complexityIndex;
    }

    // ---- 2) 码流级 ----
    bool checked = false;
    if (!ffmpeg.empty()) {
      const std::string es = extractEc3ElementaryStream(ffmpeg, path, ti.streamIndex);
      if (!es.empty()) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(es.data());
        const Ec3StreamInfo si = scanEc3Stream(bytes, es.size());
        if (si.syncFramesParsed > 0) {
          checked = true;
          ti.jocBitstreamChecked = true;
          ti.jocBitstreamJoc = si.jocConfirmed;
          if (si.jocConfirmed) {
            ti.hasJOC = true;
            ti.jocComplexityIndex = si.complexityIndex;
            if (ti.jocDec3Present && ti.jocDec3Joc && boxes[k].complexityIndex == si.complexityIndex) {
              ti.jocCrossVerified = true; // 码流 + 容器一致
              anyHigh = true;
            } else if (ti.jocDec3Present) {
              info.warnings.push_back({"WARN_JOC_CONFLICT",
                                       "bitstream confirms JOC (complexity_index_type_a=" +
                                           std::to_string(si.complexityIndex) +
                                           ") but dec3 differs or does not signal JOC"});
            }
          } else {
            ti.hasJOC = false;
            if (si.jocIndexOutOfRange) {
              info.warnings.push_back({"WARN_JOC_MALFORMED",
                                       "addbsi flag_ec3_extension_type_a=1 but complexity_index_type_a=" +
                                           std::to_string(si.complexityIndex) + " is outside 1..16"});
            } else if (si.jocFlagWithoutIndex) {
              info.warnings.push_back(
                  {"WARN_JOC_MALFORMED",
                   "addbsi flag_ec3_extension_type_a=1 but addbsi has only 1 byte (no complexity_index_type_a); not counted as JOC"});
            }
            if (ti.jocDec3Joc) {
              info.warnings.push_back(
                  {"WARN_JOC_CONFLICT", "dec3 signals JOC but bitstream addbsi contains no JOC extension"});
            } else if (tagJoc[k]) {
              info.warnings.push_back(
                  {"WARN_JOC_TAG_ONLY",
                   "tags/profile mention Atmos/JOC but bitstream addbsi contains no JOC extension"});
            }
          }
        }
      }
    }

    // ---- 3) 码流级不可用：退回标签/编码参数级 ----
    if (!checked) {
      if (tagJoc[k]) {
        ti.hasJOC = true;
        info.warnings.push_back(
            {"WARN_JOC_UNVERIFIED",
             "JOC detected from codec parameters/tags only (bitstream extraction/parse unavailable)"});
      }
    }
  }
  if (anyHigh) info.conf = ic::ProbeConfidence::High;
}

// ffprobe channel_layout → 通道数（仅用于校验/兜底）
int channelsForLayoutName(const std::string& name) {
  static const std::pair<const char*, int> kTable[] = {
      {"mono", 1},  {"stereo", 2},     {"2.1", 3},        {"3.0", 3},       {"3.0(back)", 3},
      {"4.0", 4},   {"quad", 4},       {"quad(side)", 4}, {"3.1", 4},       {"5.0", 5},
      {"5.0(side)", 5}, {"4.1", 5},    {"5.1", 6},        {"5.1(side)", 6}, {"6.0", 6},
      {"6.0(front)", 6}, {"hexagonal", 6}, {"6.1", 7},    {"6.1(back)", 7}, {"6.1(front)", 7},
      {"7.0", 7},   {"7.0(front)", 7}, {"7.1", 8},        {"7.1(wide)", 8}, {"7.1(wide-side)", 8},
      {"5.1.2", 8}, {"5.1.4", 10},     {"7.1.2", 10},     {"7.1.4", 12},    {"9.1.6", 16},
  };
  for (const auto& kv : kTable)
    if (name == kv.first) return kv.second;
  return 0;
}

} // namespace

std::string locateFfmpeg() { return locateFfmpegExe(); }

uint64_t waveMaskFromLayout(const std::string& layoutName) {
  // PRD 附录 C：FL FR FC LFE BL BR FLC FRC BC SL SR TC TFL TFC TFR TBL TBC TBR
  constexpr uint64_t FL = 0x1, FR = 0x2, FC = 0x4, LFE = 0x8, BL = 0x10, BR = 0x20, BC = 0x100,
                     SL = 0x200, SR = 0x400, TFL = 0x1000, TFC = 0x2000, TFR = 0x4000, TBL = 0x8000,
                     TBC = 0x10000, TBR = 0x20000;
  const uint64_t k51 = FL | FR | FC | LFE | BL | BR;
  const uint64_t k51s = FL | FR | FC | LFE | SL | SR;
  const uint64_t k71 = k51 | SL | SR;               // 7.1：侧环绕 + 后环绕
  const uint64_t k71w = k51 | SL | SR | BC | 0x40 | 0x80; // 7.1(wide)
  if (layoutName == "mono") return FC;
  if (layoutName == "stereo") return FL | FR;
  if (layoutName == "2.1") return FL | FR | LFE;
  if (layoutName == "3.0") return FL | FR | FC;
  if (layoutName == "4.0" || layoutName == "quad") return FL | FR | BL | BR;
  if (layoutName == "5.0") return FL | FR | FC | BL | BR;
  if (layoutName == "5.0(side)") return FL | FR | FC | SL | SR;
  if (layoutName == "5.1") return k51;
  if (layoutName == "5.1(side)") return k51s;
  if (layoutName == "6.1") return k51 | BC;
  if (layoutName == "6.1(back)") return k51 | BC;
  if (layoutName == "7.0") return FL | FR | FC | BL | BR | SL | SR;
  if (layoutName == "7.1") return k71;
  if (layoutName == "7.1(wide)") return k71w;
  if (layoutName == "5.1.2") return k51 | TFL | TFR;
  if (layoutName == "5.1.4") return k51 | TFL | TFR | TBL | TBR;
  if (layoutName == "7.1.2") return k71 | TFL | TFR;
  if (layoutName == "7.1.4") return k71 | TFL | TFR | TBL | TBR;
  if (layoutName == "9.1.6") return k71 | SL | SR | TFL | TFR | TFC | TBL | TBR | TBC;
  return 0;
}

FfprobeCliProbe::FfprobeCliProbe(std::string ffprobePath) : ffprobe_(std::move(ffprobePath)) {
  if (ffprobe_.empty()) ffprobe_ = locateFfprobe();
}

std::string FfprobeCliProbe::locateFfprobe() {
  if (const char* env = std::getenv("LP_FFPROBE"); env && fileExists(env)) return env;
#ifdef _WIN32
  const char* exe = "ffprobe.exe";
  const char* sep = ";";
#else
  const char* exe = "ffprobe";
  const char* sep = ":";
#endif
  if (const std::string bundled = lp::findAdjacentExecutable(exe); !bundled.empty()) return bundled;
  if (const char* pathEnv = std::getenv("PATH")) {
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, sep[0])) {
      if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
      if (dir.empty()) continue;
      const std::string cand = dir + "/" + exe;
      if (fileExists(cand)) return cand;
    }
  }
  return {};
}

ic::MediaInfo FfprobeCliProbe::probe(const std::string& path) {
  ic::MediaInfo info;
  info.path = path;
  info.conf = ic::ProbeConfidence::Low;
  lastError_.clear();
  if (ffprobe_.empty()) ffprobe_ = locateFfprobe();
  if (ffprobe_.empty()) {
    lastError_ = "ffprobe not found (set LP_FFPROBE)";
    info.warnings.push_back({"E_PROBE_FAIL", lastError_});
    return info;
  }
  if (!fileExists(path)) {
    lastError_ = "file not accessible: " + path;
    info.warnings.push_back({"E_PROBE_FAIL", lastError_});
    return info;
  }
  std::string text;
  int rc = 0;
#ifdef _WIN32
  rc = runProcessCapture(ffprobe_, {"-v", "error", "-print_format", "json", "-show_format", "-show_streams", path}, text);
#else
  const std::string cmd = quoteArg(ffprobe_) +
                          " -v error -print_format json -show_format -show_streams " + quoteArg(path) +
                          " 2>&1";
  std::FILE* pipe = popen(cmd.c_str(), "r");
  if (!pipe) {
    lastError_ = "failed to launch ffprobe";
    info.warnings.push_back({"E_PROBE_FAIL", lastError_});
    return info;
  }
  std::array<char, 8192> buf{};
  size_t n = 0;
  while ((n = std::fread(buf.data(), 1, buf.size(), pipe)) > 0) text.append(buf.data(), n);
  rc = pclose(pipe);
#endif
  if (rc != 0 && text.empty()) {
    lastError_ = "ffprobe exited with code " + std::to_string(rc);
    info.warnings.push_back({"E_PROBE_FAIL", lastError_});
    return info;
  }
  std::string perr;
  if (!parseFfprobeJson(text, path, info, &perr)) {
    std::string head = text.substr(0, 120);
    for (char& c : head) if (c == '\n' || c == '\r') c = ' ';
    lastError_ = perr + (rc != 0 ? " (ffprobe rc=" + std::to_string(rc) + ")" : "") + " [" + head + "]";
    info.warnings.push_back({"E_PROBE_FAIL", perr});
  } else {
    // M1：对 E-AC-3 轨补做容器级 dec3 + 码流级 addbsi JOC 交叉验证（PRD §6.1.1）
    refineJocWithBitstream(path, info, locateFfmpegExe());
  }
  return info;
}

bool parseFfprobeJson(const std::string& jsonText, const std::string& mediaPath, ic::MediaInfo& out,
                      std::string* error) {
  out = ic::MediaInfo{};
  out.path = mediaPath;
  out.conf = ic::ProbeConfidence::Low;
  Json root;
  std::string perr;
  if (!Json::parse(jsonText, root, &perr) || !root.isObject()) {
    if (error) *error = "ffprobe json parse failed: " + perr;
    return false;
  }
  const Json* fmt = root.find("format");
  const Json* streams = root.find("streams");
  if (!fmt || !fmt->isObject()) {
    if (error) *error = "ffprobe json missing format";
    return false;
  }

  out.formatName = fmt->getString("format_name");
  out.formatLongName = fmt->getString("format_long_name");
  out.durationSec = fmt->getNumber("duration", 0.0);
  out.sizeBytes = fmt->getInt("size", 0);
  out.bitrate = fmt->getInt("bit_rate", 0);

  const Json* ftags = fmt->find("tags");
  std::string majorBrand = ftags ? ftags->getString("major_brand") : std::string();
  const std::string fn = lower(out.formatName);
  if (fn.find("matroska") != std::string::npos || fn.find("webm") != std::string::npos) {
    out.container = ic::Container::Mkv;
  } else if (fn.find("wav") != std::string::npos) {
    out.container = ic::Container::Wav;
  } else if (fn.find("mp4") != std::string::npos || fn.find("mov") != std::string::npos ||
             fn.find("m4a") != std::string::npos) {
    out.container = lower(majorBrand).rfind("qt", 0) == 0 ? ic::Container::Mov : ic::Container::Mp4;
  } else {
    out.container = ic::Container::Unknown;
  }

  bool anyJocEvidence = false;
  if (streams && streams->isArray()) {
    for (const auto& st : streams->items()) {
      if (!st.isObject()) continue;
      ic::TrackInfo ti;
      ti.index = static_cast<int>(out.tracks.size());
      ti.streamIndex = st.getInt("index", -1);
      const std::string ctype = st.getString("codec_type");
      if (ctype == "audio") ti.type = ic::TrackType::Audio;
      else if (ctype == "video") ti.type = ic::TrackType::Video;
      else if (ctype == "subtitle") ti.type = ic::TrackType::Subtitle;
      else ti.type = ic::TrackType::Unknown;
      // 跳过封面图（attached_pic）
      if (ti.type == ic::TrackType::Video) {
        const Json* disp = st.find("disposition");
        if (disp && disp->getInt("attached_pic", 0) == 1) continue;
      }
      ti.codecName = st.getString("codec_name");
      ti.codec = ic::codecFromName(ti.codecName);
      ti.profile = st.getString("profile");
      ti.codecTag = st.getString("codec_tag_string");
      ti.sampleRate = static_cast<int>(st.getInt("sample_rate", 0));
      ti.channels = static_cast<int>(st.getInt("channels", 0));
      ti.layoutName = st.getString("channel_layout");
      if (ti.layoutName.empty() && ti.channels > 0) ti.layoutName = std::to_string(ti.channels) + "ch";
      ti.channelMask = waveMaskFromLayout(ti.layoutName);
      if (ti.channelMask != 0) {
        const int expect = channelsForLayoutName(ti.layoutName);
        if (expect > 0 && ti.channels > 0 && expect != ti.channels) ti.channelMask = 0;
      }
      ti.bitrate = st.getInt("bit_rate", 0);
      ti.durationSec = st.getNumber("duration", out.durationSec);
      const Json* disp = st.find("disposition");
      ti.isDefault = disp && disp->getInt("default", 0) != 0;
      if (const Json* tags = st.find("tags")) {
        ti.language = tags->getString("language");
        ti.title = tags->getString("title");
        // 一些容器在 tag 里直接标注 JOC / Atmos
        for (const auto& kv : tags->members()) {
          if (containsCI(kv.first, "joc") || containsCI(kv.first, "atmos")) anyJocEvidence = true;
          if (kv.second.isString() && (containsCI(kv.second.asString(), "joc") ||
                                       containsCI(kv.second.asString(), "atmos")))
            anyJocEvidence = true;
        }
      }

      // ---- JOC 检测（过渡实现：编码参数/标签级；码流级与容器级解析在 M1+ 补齐）----
      const bool atmosProfile = containsCI(ti.profile, "atmos") || containsCI(ti.profile, "joc");
      if (ti.type == ic::TrackType::Audio) {
        if (ti.codec == ic::Codec::Eac3 && (atmosProfile || anyJocEvidence)) {
          ti.hasJOC = true;
          out.warnings.push_back({"WARN_JOC_UNVERIFIED",
                                  "JOC detected from codec parameters only (bitstream/dec3 verification pending)"});
        }
        // ---- MAT/Atmos（TrueHD）：只允许 Maybe，不允许 Yes（PRD §6.1.2）----
        if (ti.codec == ic::Codec::TrueHd) {
          ti.hasMAT = (atmosProfile || anyJocEvidence) ? ic::MatchLevel::Maybe : ic::MatchLevel::No;
          if (ti.hasMAT == ic::MatchLevel::Maybe)
            out.warnings.push_back({"WARN_MAT_MAYBE", "TrueHD with Atmos metadata suspected (maybe, not confirmed)"});
        }
      }
      out.tracks.push_back(std::move(ti));
    }
  }
  if (out.tracks.empty()) {
    out.conf = ic::ProbeConfidence::Low;
  } else if (anyJocEvidence) {
    out.conf = ic::ProbeConfidence::Medium; // 仅编码参数级证据 → 不超过 Medium
  } else {
    out.conf = ic::ProbeConfidence::Medium; // 容器+流信息完整（第三方 ffprobe 交叉验证）
  }
  return true;
}

} // namespace lp