// lp-audio-selftest：命令行音频输出自检（M2/M10 过渡后端）
// 用途：在无界面环境下验证「系统默认输出设备（JUCE）→ ic::Session → ISA 指标」真实链路可用。
// 用法：lp-audio-selftest [--demo 秒数] [<媒体文件>]
#include "PlayerEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

int runDemo(float seconds) {
  PlayerEngine eng;
  const std::string dev = eng.deviceName();
  const int devCh = eng.deviceChannels();
  const int devSr = eng.deviceSampleRate();
  std::printf("device: %s | channels=%d | sampleRate=%d\n", dev.empty() ? "(none)" : dev.c_str(), devCh, devSr);
  std::string err;
  if (!eng.openDemo(&err)) {
    std::printf("openDemo failed: %s\n", err.c_str());
    return 2;
  }
  if (!eng.play()) {
    std::printf("play failed\n");
    return 3;
  }
  const auto t0 = std::chrono::steady_clock::now();
  PlayerSnapshot s;
  int playingSamples = 0;
  int framesSeen = 0;
  float maxRms = -200.0f;
  while (true) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    s = eng.snapshot();
    framesSeen++;
    if (s.playing) ++playingSamples;
    for (float v : s.rmsDb)
      if (std::isfinite(v) && v > maxRms) maxRms = v;
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (el >= seconds) break;
  }
  eng.close();
  std::printf("state=%s playingSamples=%d/%d pos=%.3f/%.1f s lufs=%.2f maxRms=%.2f dBFS underrun=%llu\n",
              s.stateText.c_str(), playingSamples, framesSeen, s.posSec, s.durationSec, static_cast<double>(s.lufs),
              static_cast<double>(maxRms), static_cast<unsigned long long>(s.underrunFrames));
  std::printf("render=%s(%dch) deviceLayout=%s(%dch) engine=%s allRouted=%s hint=%s\n", s.renderLayout.c_str(),
              s.renderChannels, s.deviceLayout.c_str(), s.deviceChannels, s.engine.c_str(),
              s.allRouted ? "yes" : "no", s.hint.c_str());
  const bool audible = maxRms > -40.0f;
  const bool advanced = s.posSec >= std::min(seconds * 0.4, 0.25);
  if (!audible || !advanced) {
    std::printf("RESULT: FAIL (audible=%d advanced=%d)\n", audible ? 1 : 0, advanced ? 1 : 0);
    return 1;
  }
  std::printf("RESULT: PASS\n");
  return 0;
}

int runFile(const std::string& path, float seconds) {
  PlayerEngine eng;
  std::string err;
  if (!eng.openFile(path, &err)) {
    std::printf("openFile failed: %s\n", err.c_str());
    return 2;
  }
  if (!eng.play()) {
    std::printf("play failed\n");
    return 3;
  }
  const auto t0 = std::chrono::steady_clock::now();
  PlayerSnapshot s;
  float maxRms = -200.0f;
  bool ended = false;
  while (true) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    s = eng.snapshot();
    for (float v : s.rmsDb)
      if (std::isfinite(v) && v > maxRms) maxRms = v;
    const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (s.ended || s.stateText == "ENDED") { ended = true; break; }
    if (s.error.size() && s.stateText == "ERROR") break;
    if (el >= seconds) break;
  }
  eng.close();
  std::printf("file=%s\n", path.c_str());
  std::printf("codec=%s engine=%s render=%s(%dch) device=%s(%dch @ %dHz) layout=%s state=%s ended=%d pos=%.2f/%.2f lufs=%.2f maxRms=%.2f underrun=%llu err=%s hint=%s\n",
              s.codecText.c_str(), s.engine.c_str(), s.renderLayout.c_str(), s.renderChannels, s.deviceName.c_str(),
              s.deviceChannels, s.deviceSampleRate, s.deviceLayout.c_str(), s.stateText.c_str(), ended ? 1 : 0,
              s.posSec, s.durationSec, static_cast<double>(s.lufs), static_cast<double>(maxRms),
              static_cast<unsigned long long>(s.underrunFrames), s.error.c_str(), s.hint.c_str());
  const bool ok = s.error.empty() && maxRms > -60.0f;
  std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
  return ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
  juce::ScopedJuceInitialiser_GUI juceInit;
  float seconds = 1.2f;
  std::string file;
  bool demo = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--demo") demo = true;
    else if (a == "--seconds" && i + 1 < argc) seconds = static_cast<float>(std::atof(argv[++i]));
    else if (a == "--file" && i + 1 < argc) file = argv[++i];
  }
  if (demo || file.empty()) return runDemo(seconds);
  return runFile(file, seconds);
}