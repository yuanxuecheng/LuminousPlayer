// lp-cli：Luminous Player headless 命令行（M1：probe；M2：decode）
#include "lp/ffmpeg_cli_decoder.h"
#include "lp/ffprobe_probe.h"
#include "lp/json.h"
#include "lp/mock_audio_output.h"
#include "lp/project_file.h"
#include "lp/wav_writer.h"

#include "ic/event.h"
#include "ic/layout.h"
#include "ic/meter_frame.h"
#include "ic/session.h"
#include "ic/types.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "0.2.1";

void printUsage() {
  std::printf(
      "lp-cli %s — Luminous Player headless CLI\n"
      "\n"
      "Usage:\n"
      "  lp-cli probe <media-file> [--json]   探测媒体：容器/轨道/通道布局/JOC/MAT\n"
      "  lp-cli decode <media-file> [options] 解码 bed 声道 → 通道映射 → Mock 多通道输出 / WAV\n"
      "        --out <file.wav>   渲染结果写成 32-bit float 多通道 WAV（设备布局顺序）\n"
      "        --target <name>    目标布局：2.0|5.1|7.1|5.1.4|7.1.4|9.1.6（默认 7.1.4）\n"
      "        --device-ch <N>    Mock 设备通道数（默认 12）\n"
      "        --seconds <N>      最多播放 N 秒（默认播到文件结尾）\n"
      "        --json             以 JSON 输出摘要\n"
      "  lp-cli project-hash <media-file>    计算媒体 XXH64（工程文件 media.hash 用）\n"
      "  lp-cli project-check <file.lumenproj> [--json]  校验工程文件与媒体 hash 是否一致\n"
      "  lp-cli version                       版本信息\n"
      "\n"
      "Environment:\n"
      "  LP_FFPROBE  指定 ffprobe 可执行文件路径（默认从 PATH 查找）\n"
      "  LP_FFMPEG   指定 ffmpeg 可执行文件路径（默认从 PATH 查找）\n",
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
    j["jocComplexityIndex"] = lp::Json::makeNumber(t.jocComplexityIndex);
    j["jocBitstreamChecked"] = lp::Json::makeBool(t.jocBitstreamChecked);
    j["jocBitstreamJoc"] = lp::Json::makeBool(t.jocBitstreamJoc);
    j["jocDec3Present"] = lp::Json::makeBool(t.jocDec3Present);
    j["jocDec3Joc"] = lp::Json::makeBool(t.jocDec3Joc);
    j["jocCrossVerified"] = lp::Json::makeBool(t.jocCrossVerified);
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
      if (t.codec == ic::Codec::Eac3 || t.jocDec3Present || t.jocBitstreamChecked) {
        std::printf("       JOC 证据: 码流级=%s%s | 容器级 dec3=%s%s | 交叉一致=%s | complexity_index=%d\n",
                    t.jocBitstreamChecked ? "已解析" : "不可用",
                    t.jocBitstreamChecked ? (t.jocBitstreamJoc ? "(确认 JOC)" : "(无 JOC 扩展)") : "",
                    t.jocDec3Present ? "已解析" : "缺失",
                    t.jocDec3Present ? (t.jocDec3Joc ? "(声明 JOC)" : "(无 JOC 扩展)") : "",
                    t.jocCrossVerified ? "是" : "否", t.jocComplexityIndex);
      }
    }
    for (const auto& w : info.warnings) std::printf("  ! %s: %s\n", w.code.c_str(), w.message.c_str());
  }
  if (info.container == ic::Container::Unknown && info.tracks.empty()) return 2;
  if (!info.firstAudio()) return 3;
  return 0;
}

struct CachedProbe final : ic::IMediaProbe {
  ic::MediaInfo info;
  ic::MediaInfo probe(const std::string&) override { return info; }
};

float finiteOr(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

int cmdDecode(const std::vector<std::string>& args) {
  std::string path, outPath, targetName = "7.1.4";
  int deviceCh = 12;
  double maxSeconds = 0.0;
  bool jsonOut = false;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto need = [&](const char* name) -> std::string {
      if (i + 1 >= args.size()) {
        std::fprintf(stderr, "lp-cli decode: %s needs a value\n", name);
        std::exit(64);
      }
      return args[++i];
    };
    if (a == "--json") jsonOut = true;
    else if (a == "-h" || a == "--help") { printUsage(); return 0; }
    else if (a == "--out") outPath = need("--out");
    else if (a == "--target") targetName = need("--target");
    else if (a == "--device-ch") deviceCh = std::atoi(need("--device-ch").c_str());
    else if (a == "--seconds") maxSeconds = std::atof(need("--seconds").c_str());
    else if (path.empty()) path = a;
  }
  if (path.empty()) {
    std::fprintf(stderr, "lp-cli decode: missing <media-file>\n");
    return 64;
  }
  const ic::LayoutTarget target = ic::makeBuiltinLayout(targetName);
  if (target.empty()) {
    std::fprintf(stderr, "lp-cli decode: unknown --target '%s'\n", targetName.c_str());
    return 64;
  }
  if (deviceCh <= 0 || deviceCh > 32) {
    std::fprintf(stderr, "lp-cli decode: invalid --device-ch\n");
    return 64;
  }

  // 1) 探针（M01）
  auto probePtr = std::make_shared<CachedProbe>();
  {
    lp::FfprobeCliProbe p;
    probePtr->info = p.probe(path);
    if (probePtr->info.container == ic::Container::Unknown && probePtr->info.tracks.empty()) {
      std::fprintf(stderr, "decode failed: probe failed: %s\n", p.lastError().c_str());
      return 2;
    }
  }
  if (!probePtr->info.firstAudio()) {
    std::fprintf(stderr, "decode failed: no audio track\n");
    return 3;
  }

  // 2) Mock 设备（M10 的 Windows 调试后端）
  lp::MockAudioOutput::Options mo;
  if (deviceCh != 12) {
    ic::AudioDeviceInfo d;
    d.uid = "mock-dev-" + std::to_string(deviceCh);
    d.name = "Mock " + std::to_string(deviceCh) + "ch";
    d.maxOutputChannels = deviceCh;
    d.nominalSampleRate = 48000.0;
    d.isDefault = true;
    mo.devices.push_back(d);
  }
  mo.realtime = true;
  lp::MockAudioOutput output(mo);
  lp::NullCapture capture;

  // 3) 会话：探针 + 解码器（M03）+ 通道映射（M07，Session 内部按名字建三层映射）
  ic::OpenOptions opts;
  opts.path = path;
  opts.target = target;
  const ic::TrackInfo* at = probePtr->info.firstAudio();
  opts.preferredSampleRate = at && at->sampleRate > 0 ? at->sampleRate : 48000;

  auto decoder = std::make_unique<lp::FfmpegCliDecoder>();
  std::string decoderErr;
  auto session = ic::Session::create(opts, &output, &capture);
  session->setProbe(probePtr);
  session->setDecoder(std::move(decoder));

  lp::WavWriter writer;
  std::atomic<bool> ended{false}, failed{false};
  std::atomic<int> warnings{0};
  std::string errCode;
  std::mutex errMutex;
  std::mutex frameMutex;
  ic::MeterFrame lastFrame;
  std::atomic<uint32_t> frameCount{0};

  session->setEventCallback([&](const ic::Event& e) {
    if (e.type == ic::EventType::Ended) ended.store(true);
    else if (e.type == ic::EventType::ErrorRaised) {
      std::lock_guard<std::mutex> g(errMutex);
      errCode = e.code;
      failed.store(true);
    } else if (e.type == ic::EventType::WarningRaised) {
      warnings.fetch_add(1);
    }
  });
  session->setMeterCallback([&](const ic::MeterFrame& f) {
    {
      std::lock_guard<std::mutex> g(frameMutex);
      lastFrame = f;
    }
    frameCount.fetch_add(1);
  });

  if (!session->open()) {
    std::fprintf(stderr, "decode failed: session open failed\n");
    return 4;
  }
  const ic::ChannelMap& chmap = session->channelMap();
  const ic::LayoutTarget renderLayout = chmap.renderLayout;
  const ic::LayoutTarget devLayout = chmap.deviceLayout;

  if (!outPath.empty()) {
    const uint64_t mask = lp::waveMaskFromLayout(devLayout.name);
    if (!writer.open(outPath, opts.preferredSampleRate, devLayout.channelCount(), mask)) {
      std::fprintf(stderr, "decode failed: cannot write %s: %s\n", outPath.c_str(), writer.lastError().c_str());
      return 5;
    }
    output.setSink([&](const float* const* planar, int ch, int frames) {
      writer.writePlanar(planar, ch, frames);
    });
  }

  if (!session->play()) {
    std::fprintf(stderr, "decode failed: session play failed\n");
    if (!outPath.empty()) writer.close();
    return 4;
  }

  // 4) 等待播放到结尾（或 --seconds 限制 / 错误）
  const auto t0 = std::chrono::steady_clock::now();
  while (!ended.load() && !failed.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (maxSeconds > 0.0) {
      const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      if (el >= maxSeconds) break;
    }
  }
  output.stop();
  if (!outPath.empty()) writer.close();
  const ic::SessionStats stats = session->stats();
  ic::MeterFrame lf;
  {
    std::lock_guard<std::mutex> g(frameMutex);
    lf = lastFrame;
  }
  const char* engineName = ic::toString(session->activeEngine());
  const std::string engineStr = engineName;
  const int sr = opts.preferredSampleRate > 0 ? opts.preferredSampleRate : 48000;
  const double renderedSec = static_cast<double>(stats.framesRendered) / static_cast<double>(sr);
  const double az = (lf.energy[0] != 0.0f || lf.energy[1] != 0.0f)
                        ? std::atan2(static_cast<double>(lf.energy[0]), static_cast<double>(lf.energy[1])) * 180.0 / 3.14159265358979323846
                        : 0.0;
  double el = 0.0;
  {
    const double ex = lf.energy[0], ey = lf.energy[1], ez = lf.energy[2];
    const double em = std::sqrt(ex * ex + ey * ey + ez * ez);
    if (em > 1e-20) el = std::asin(ez / em) * 180.0 / 3.14159265358979323846;
  }

  if (jsonOut) {
    lp::Json root = lp::Json::makeObject();
    root["file"] = lp::Json::makeString(path);
    root["container"] = lp::Json::makeString(ic::toString(probePtr->info.container));
    root["codec"] = lp::Json::makeString(at ? ic::toString(at->codec) : "UNKNOWN");
    root["engine"] = lp::Json::makeString(engineStr);
    root["renderLayout"] = lp::Json::makeString(renderLayout.name);
    root["renderChannels"] = lp::Json::makeNumber(renderLayout.channelCount());
    root["deviceLayout"] = lp::Json::makeString(devLayout.name);
    root["deviceChannels"] = lp::Json::makeNumber(devLayout.channelCount());
    root["sampleRate"] = lp::Json::makeNumber(sr);
    root["state"] = lp::Json::makeString(ic::toString(session->state()));
    root["ended"] = lp::Json::makeBool(ended.load());
    root["failed"] = lp::Json::makeBool(failed.load());
    root["framesRendered"] = lp::Json::makeNumber(static_cast<double>(stats.framesRendered));
    root["framesUnderrun"] = lp::Json::makeNumber(static_cast<double>(stats.framesUnderrun));
    root["meterFrames"] = lp::Json::makeNumber(frameCount.load());
    root["renderedSec"] = lp::Json::makeNumber(renderedSec);
    root["lufsI"] = lp::Json::makeNumber(finiteOr(lf.lufsI, -200.0f));
    root["lufsM"] = lp::Json::makeNumber(finiteOr(lf.lufsM, -200.0f));
    root["lufsS"] = lp::Json::makeNumber(finiteOr(lf.lufsS, -200.0f));
    root["diffuseness"] = lp::Json::makeNumber(lf.diffuseness);
    root["azimuthDeg"] = lp::Json::makeNumber(az);
    root["elevationDeg"] = lp::Json::makeNumber(el);
    lp::Json chObj = lp::Json::makeObject();
    for (size_t c = 0; c < lf.rmsDb.size() && c < renderLayout.speakers.size(); ++c) {
      lp::Json j = lp::Json::makeObject();
      j["rmsDb"] = lp::Json::makeNumber(finiteOr(lf.rmsDb[c], -200.0f));
      j["peakDb"] = lp::Json::makeNumber(c < lf.peakDb.size() ? finiteOr(lf.peakDb[c], -200.0f) : -200.0f);
      chObj[renderLayout.speakers[c].name] = std::move(j);
    }
    root["channels"] = std::move(chObj);
    root["out"] = lp::Json::makeString(outPath);
    if (!outPath.empty()) root["wavFrames"] = lp::Json::makeNumber(static_cast<double>(writer.framesWritten()));
    root["exitOk"] = lp::Json::makeBool(!failed.load());
    std::printf("%s\n", root.dump(2).c_str());
  } else {
    if (failed.load()) {
      std::lock_guard<std::mutex> g(errMutex);
      std::fprintf(stderr, "decode failed: error event %s\n", errCode.c_str());
      return 6;
    }
    std::printf("文件      : %s\n", path.c_str());
    std::printf("容器/编码 : %s / %s\n", ic::toString(probePtr->info.container),
                at ? ic::toString(at->codec) : "UNKNOWN");
    std::printf("引擎      : %s\n", engineStr.c_str());
    std::printf("渲染布局  : %s (%d ch)  →  设备布局：%s (%d ch @ %d Hz)\n", renderLayout.name.c_str(),
                renderLayout.channelCount(), devLayout.name.c_str(), devLayout.channelCount(), sr);
    std::printf("已渲染    : %.3f s（%llu 帧，欠载 %llu 帧；指标帧 %u）\n", renderedSec,
                static_cast<unsigned long long>(stats.framesRendered),
                static_cast<unsigned long long>(stats.framesUnderrun), frameCount.load());
    std::printf("状态      : %s%s\n", ic::toString(session->state()), ended.load() ? "（已到结尾）" : "（已停止）");
    std::printf("响度      : LUFS-I %.2f / LUFS-M %.2f / LUFS-S %.2f  扩散度 %.3f  方位 %+.1f° 仰角 %+.1f°\n",
                static_cast<double>(finiteOr(lf.lufsI, -200.0f)), static_cast<double>(finiteOr(lf.lufsM, -200.0f)),
                static_cast<double>(finiteOr(lf.lufsS, -200.0f)), static_cast<double>(lf.diffuseness), az, el);
    std::printf("通道电平（渲染布局，%zu 通道）:\n", lf.rmsDb.size());
    for (size_t c = 0; c < lf.rmsDb.size() && c < renderLayout.speakers.size(); ++c) {
      std::printf("  %-4s RMS %7.2f dBFS   Peak %7.2f dBFS\n", renderLayout.speakers[c].name.c_str(),
                  static_cast<double>(finiteOr(lf.rmsDb[c], -200.0f)),
                  static_cast<double>(c < lf.peakDb.size() ? finiteOr(lf.peakDb[c], -200.0f) : -200.0f));
    }
    if (!outPath.empty()) {
      std::printf("输出 WAV  : %s（%lld 帧，%d ch，mask=0x%llx，%s）\n", outPath.c_str(),
                  static_cast<long long>(writer.framesWritten()), devLayout.channelCount(),
                  static_cast<unsigned long long>(lp::waveMaskFromLayout(devLayout.name)),
                  writer.lastError().empty() ? "OK" : writer.lastError().c_str());
    }
    std::printf("告警事件  : %d\n", warnings.load());
  }
  return failed.load() ? 6 : 0;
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

int cmdProjectHash(const std::vector<std::string>& args) {
  std::string path;
  for (const auto& a : args) {
    if (!a.empty() && a[0] != '-') { path = a; break; }
  }
  if (path.empty()) {
    std::fprintf(stderr, "lp-cli project-hash: 需要媒体文件路径\n");
    return 64;
  }
  uint64_t h = 0;
  std::string err;
  if (!lp::xxh64File(path, h, &err)) {
    std::fprintf(stderr, "lp-cli project-hash: %s\n", err.c_str());
    return 2;
  }
  const std::string hex = lp::formatXxh64(h);
  std::printf("%s  %s\n", hex.c_str(), path.c_str());
  return 0;
}

int cmdProjectCheck(const std::vector<std::string>& args) {
  bool jsonOut = false;
  std::string path;
  for (const auto& a : args) {
    if (a == "--json") jsonOut = true;
    else if (!a.empty() && a[0] != '-') path = a;
  }
  if (path.empty()) {
    std::fprintf(stderr, "lp-cli project-check: 需要 .lumenproj 路径\n");
    return 64;
  }
  lp::Project p;
  std::string err;
  if (!lp::loadProjectFile(path, p, &err)) {
    std::fprintf(stderr, "lp-cli project-check: %s\n", err.c_str());
    return 2;
  }
  std::string actual;
  const lp::ProjectMediaState st = lp::checkProjectMedia(p, &actual);
  const char* stateText = st == lp::ProjectMediaState::Match     ? "match"
                          : st == lp::ProjectMediaState::Changed ? "changed"
                          : st == lp::ProjectMediaState::Missing ? "missing"
                                                                 : "no-hash";
  if (jsonOut) {
    lp::Json root = lp::Json::makeObject();
    root["schema"] = lp::Json::makeString(p.schema);
    root["name"] = lp::Json::makeString(p.name);
    root["mediaPath"] = lp::Json::makeString(p.mediaPath);
    root["mediaHash"] = lp::Json::makeString(p.mediaHash);
    root["actualHash"] = lp::Json::makeString(actual);
    root["mediaState"] = lp::Json::makeString(stateText);
    root["markers"] = lp::Json::makeNumber(static_cast<double>(p.markers.size()));
    std::printf("%s\n", root.dump(2).c_str());
  } else {
    std::printf("schema=%s\nname=%s\nmedia=%s\nhash=%s\nactual=%s\nstate=%s\nmarkers=%zu\n", p.schema.c_str(),
                p.name.c_str(), p.mediaPath.c_str(), p.mediaHash.c_str(), actual.c_str(), stateText,
                p.markers.size());
    if (st == lp::ProjectMediaState::Changed) {
      std::printf("警告：文件已变更，映射可能失效\n");
    }
  }
  return 0;
}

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
  if (cmd == "decode") return cmdDecode(rest);
  if (cmd == "project-hash") return cmdProjectHash(rest);
  if (cmd == "project-check") return cmdProjectCheck(rest);
  std::fprintf(stderr, "lp-cli: unknown command '%s'\n", cmd.c_str());
  printUsage();
  return 64;
}