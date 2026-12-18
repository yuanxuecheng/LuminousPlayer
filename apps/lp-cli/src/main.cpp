// lp-cli：Luminous Player headless 命令行（M1：probe）
#include "lp/ffprobe_probe.h"
#include "lp/json.h"

#include "ic/types.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "0.1.0";

void printUsage() {
  std::printf(
      "lp-cli %s — Luminous Player headless CLI\n"
      "\n"
      "Usage:\n"
      "  lp-cli probe <media-file> [--json]   探测媒体：容器/轨道/通道布局/JOC/MAT\n"
      "  lp-cli version                       版本信息\n"
      "\n"
      "Environment:\n"
      "  LP_FFPROBE  指定 ffprobe 可执行文件路径（默认从 PATH 查找）\n",
      kVersion);
}

lp::Json toJson(const ic::MediaInfo& m) {
  lp::Json root = lp::Json::makeObject();
  root["path"] = lp::Json::makeString(m.path);
  root["container"] = lp::Json::makeString(ic::toString(m.container));
  root["formatName"] = lp::Json::makeString(m.formatName);
  root["formatLongName"] = lp::Json::makeString(m.formatLongName);
  root["durationSec"] = lp::Json::makeNumber(m.durationSec);
  root["sizeBytes"] = lp::Json::makeNumber(static_cast<double>(m.sizeBytes));
  root["bitrate"] = lp::Json::makeNumber(static_cast<double>(m.bitrate));
  root["confidence"] = lp::Json::makeString(ic::toString(m.conf));
  lp::Json tracks = lp::Json::makeArray();
  for (const auto& t : m.tracks) {
    lp::Json j = lp::Json::makeObject();
    j["index"] = lp::Json::makeNumber(t.index);
    j["streamIndex"] = lp::Json::makeNumber(static_cast<double>(t.streamIndex));
    j["type"] = lp::Json::makeString(ic::toString(t.type));
    j["codec"] = lp::Json::makeString(ic::toString(t.codec));
    j["codecName"] = lp::Json::makeString(t.codecName);
    j["profile"] = lp::Json::makeString(t.profile);
    j["codecTag"] = lp::Json::makeString(t.codecTag);
    j["sampleRate"] = lp::Json::makeNumber(t.sampleRate);
    j["channels"] = lp::Json::makeNumber(t.channels);
    j["layout"] = lp::Json::makeString(t.layoutName);
    {
      char buf[32];
      std::snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(t.channelMask));
      j["channelMask"] = lp::Json::makeString(buf);
    }
    j["hasJOC"] = lp::Json::makeBool(t.hasJOC);
    j["hasMAT"] = lp::Json::makeString(ic::toString(t.hasMAT));
    j["language"] = lp::Json::makeString(t.language);
    j["title"] = lp::Json::makeString(t.title);
    j["bitrate"] = lp::Json::makeNumber(static_cast<double>(t.bitrate));
    j["durationSec"] = lp::Json::makeNumber(t.durationSec);
    j["default"] = lp::Json::makeBool(t.isDefault);
    tracks.push(std::move(j));
  }
  root["tracks"] = std::move(tracks);
  lp::Json warnings = lp::Json::makeArray();
  for (const auto& w : m.warnings) {
    lp::Json j = lp::Json::makeObject();
    j["code"] = lp::Json::makeString(w.code);
    j["message"] = lp::Json::makeString(w.message);
    warnings.push(std::move(j));
  }
  root["warnings"] = std::move(warnings);
  return root;
}

int cmdProbe(const std::vector<std::string>& args) {
  bool jsonOut = false;
  std::string path;
  for (const auto& a : args) {
    if (a == "--json") jsonOut = true;
    else if (a == "-h" || a == "--help") { printUsage(); return 0; }
    else if (path.empty()) path = a;
  }
  if (path.empty()) {
    std::fprintf(stderr, "lp-cli probe: missing <media-file>\n");
    return 64;
  }
  lp::FfprobeCliProbe probe;
  ic::MediaInfo info = probe.probe(path);
  if (jsonOut) {
    std::printf("%s\n", toJson(info).dump(2).c_str());
  } else if (info.container == ic::Container::Unknown && info.tracks.empty()) {
    std::fprintf(stderr, "probe failed: %s\n", probe.lastError().c_str());
  } else {
    std::printf("文件      : %s\n", info.path.c_str());
    std::printf("容器      : %s (%s)\n", ic::toString(info.container), info.formatName.c_str());
    std::printf("时长      : %.3f s\n", info.durationSec);
    std::printf("大小/码率 : %lld bytes / %lld bps\n", static_cast<long long>(info.sizeBytes),
                static_cast<long long>(info.bitrate));
    std::printf("置信度    : %s\n", ic::toString(info.conf));
    std::printf("轨道 (%zu):\n", info.tracks.size());
    for (const auto& t : info.tracks) {
      std::printf("  #%d [stream %lld] %-8s %-5s %-14s %s | %d Hz | %d ch | %s | mask=0x%llx | JOC=%s MAT=%s\n",
                  t.index, static_cast<long long>(t.streamIndex), ic::toString(t.type),
                  ic::toString(t.codec), t.codecName.c_str(), t.profile.c_str(), t.sampleRate, t.channels,
                  t.layoutName.c_str(), static_cast<unsigned long long>(t.channelMask),
                  t.hasJOC ? "yes" : "no", ic::toString(t.hasMAT));
    }
    for (const auto& w : info.warnings) std::printf("  ! %s: %s\n", w.code.c_str(), w.message.c_str());
  }
  if (info.container == ic::Container::Unknown && info.tracks.empty()) return 2;
  if (!info.firstAudio()) return 3;
  return 0;
}

} // namespace

int runCli(const std::vector<std::string>& args);

#ifdef _WIN32
// 用宽字符命令行 + UTF-8 输出，保证中文路径/文件名可用
int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? static_cast<size_t>(n - 1) : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
    args.push_back(std::move(s));
  }
  return runCli(args);
}
#else
int main(int argc, char** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
  return runCli(args);
}
#endif

int runCli(const std::vector<std::string>& args) {
  if (args.empty() || args[0] == "-h" || args[0] == "--help" || args[0] == "help") {
    printUsage();
    return args.empty() ? 64 : 0;
  }
  const std::string cmd = args[0];
  std::vector<std::string> rest(args.begin() + 1, args.end());
  if (cmd == "version" || cmd == "--version") {
    std::printf("lp-cli %s (ImmersiveCore 1.0.0)\n", kVersion);
    return 0;
  }
  if (cmd == "probe") return cmdProbe(rest);
  std::fprintf(stderr, "lp-cli: unknown command '%s'\n", cmd.c_str());
  printUsage();
  return 64;
}