#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>

// 应用侧播放引擎门面：probe → FfmpegCliDecoder → ic::Session → JuceAudioOutput（无设备时回退 Mock）
// 界面只读取 PlayerSnapshot，不直接触碰 Session 线程与回调。
struct PlayerSnapshot {
  bool hasSession = false;
  bool playing = false;
  bool ended = false;
  bool demo = false;
  std::string trackName;
  std::string containerText; // "MKV" / "WAV"
  std::string codecText;     // "EAC3 · 5.1(side) · 48 kHz"
  double durationSec = 0.0;
  double posSec = 0.0;
  float lufs = -200.0f;
  float diffuseness = 0.0f;
  std::array<float, 12> rmsDb{};      // 槽位顺序 L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr
  std::array<float, 12> peakDb{};
  std::string renderLayout; // "7.1.4" / "ffmpeg:7.1" ...
  int renderChannels = 0;
  std::string deviceLayout;
  int deviceChannels = 0;
  int deviceSampleRate = 0;
  int latencyFrames = 0;
  std::string engine;     // "A" / "B" / "-"
  std::string deviceName; // 输出设备名
  std::string stateText;  // READY / PLAYING / PAUSED / ENDED / ERROR
  std::string error;      // 错误信息（空 = 无）
  std::string hint;       // 告警/提示（如设备声道不足导致部分通道未输出）
  uint64_t underrunFrames = 0;
  bool allRouted = true;
};

class PlayerEngine {
public:
  PlayerEngine();
  ~PlayerEngine();
  PlayerEngine(const PlayerEngine&) = delete;
  PlayerEngine& operator=(const PlayerEngine&) = delete;

  // 打开真实文件（探针 + 解码器 + 会话），不自动播放
  bool openFile(const std::string& utf8Path, std::string* error = nullptr);
  // Mock 演示：MockSignalDecoder(7.1.4) → Session → 真实输出设备
  bool openDemo(std::string* error = nullptr);

  bool play();
  bool pause();
  bool togglePlay();
  void seekFraction(double f);
  void close();

  bool hasSession() const;
  PlayerSnapshot snapshot() const;

  // 供 --selftest-audio 自检读出
  int deviceChannels() const;
  int deviceSampleRate() const;
  std::string deviceName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};