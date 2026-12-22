#pragma once
#include "LoopbackCalibrator.h"

#include <luminous/AudioVisualData.h>
#include <luminous/SpeakerLayout.h>

#include <ic/backend.h>
#include <ic/meter_frame.h>
#include <ic/types.h>
#include <lp/joc_source_meter.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// 播放端 Downmix To ST 的单条渲染声道路由：target 0=关闭 1=L 2=R 3=L+R；
// attenuationDb 为衰减量（dB，0=不衰减，越大混入 ST 越小）。
struct StereoDownmixRowSnapshot {
  std::string channel;
  int target = 0;
  float attenuationDb = 0.0f;
};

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
  std::array<float, 3> energy{};    // 声场能量重心向量 E（x=右, y=前, z=上），用于 M8 文字摘要/VoiceOver
  std::array<float, 12> rmsDb{};      // 槽位顺序 L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr
  std::array<float, 12> peakDb{};
  std::string renderLayout; // "7.1.4" / "ffmpeg:7.1" ...
  int renderChannels = 0;
  std::string targetLayout; // A05 目标房间布局预设 "7.1.4" / "5.1.4" ...
  int targetChannels = 0;
  std::string deviceLayout;
  int deviceChannels = 0;
  int deviceSampleRate = 0;
  int latencyFrames = 0;
  std::string engine;     // "A" / "B" / "-"
  std::string engineReason; // 最近一次决策的中文理由（PRD §4.2）
  ic::EnginePreference enginePref = ic::EnginePreference::Auto;
  std::string deviceName; // 输出设备名
  std::string deviceUid;  // 输出设备标识（M9 工程文件 device.uid）
  std::string stateText;  // READY / PLAYING / PAUSED / ENDED / ERROR
  std::string error;      // 错误信息（空 = 无）
  std::string hint;       // 告警/提示（如设备声道不足导致部分通道未输出）
  uint64_t underrunFrames = 0;
  bool allRouted = true;
  // Downmix To ST（输出矩阵页签）：开启后所有渲染声道按目标与衰减量混入设备 ST L/R。
  bool downmixEnabled = false;
  bool downmixAvailable = true;
  std::vector<StereoDownmixRowSnapshot> downmixRoutes;
  // M3 JOC：""（普通）/ "openjoc"（OpenJOC 渲染）/ "bed-fallback"（仅 bed 声道床降级）
  std::string jocMode;
  std::string jocMessage;
  bool jocPreparing = false;
  std::string jocPreparingStatus;
  std::string jocError;
  // OpenJOC 实际声像模式：objects / compatibility / unknown；缓存、日志与解析信息供如实标注及隐藏诊断导出
  std::string jocRenderMode;
  std::string jocRenderSummary;
  std::string jocRenderLog;
  std::string jocCachePath;
  std::string jocOpenjocExe;
  std::string jocFfmpegExe;
  bool jocFromCache = false;
  bool jocSanitized = false;
  bool jocRealtime = false; // M19：OpenJOC C ABI 流式实时解码（打开即播，无整段预渲染）
  int jocSkippedAccessUnits = 0;
  // 隐藏诊断报告用：原始探针信息与 JOC 证据
  std::string mediaPath;
  std::string formatName;
  std::string formatLongName;
  std::string audioCodecName;
  std::string audioProfile;
  std::string audioCodecTag;
  std::string sourceLayout;
  int audioStreamIndex = -1;
  int sourceSampleRate = 0;
  int sourceChannels = 0;
  bool hasJOC = false;
  int jocComplexityIndex = -1;
  // 视频轨（M6 左栏动态封面预览；仅真实非封面图视频流）
  bool hasVideo = false;
  std::string videoCodecName;
  bool jocBitstreamChecked = false;
  bool jocBitstreamJoc = false;
  bool jocDec3Present = false;
  bool jocDec3Joc = false;
  bool jocCrossVerified = false;
  // A08 通道映射：真实 ChannelMap（渲染布局 → 内部分析布局 → 设备布局）
  std::vector<std::string> renderChNames, isaChNames, deviceChNames;
  std::vector<int> renderToIsa, isaToDevice; // -1 = 未映射/静音
  std::string isaLayout;
  // M16 A05 声学回环延迟校准状态（由 PlayerEngine 后台线程更新）
  bool loopbackRunning = false;
  bool loopbackDone = false;
  bool loopbackFailed = false;
  double loopbackDelayMs = 0.0;
  double loopbackCorrelation = 0.0;
  double loopbackInputSampleRate = 0.0;
  std::string loopbackInputName;
  std::string loopbackMessage; // 失败原因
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

  // A04 播放方式：切换引擎偏好（Auto / Immersive=A / System=B），位置与播放状态保持不变（逻辑切换）
  bool setEnginePreference(ic::EnginePreference pref);
  ic::EnginePreference enginePreference() const;

  // A02 主音量（0..1 线性输出增益，1.0=单位增益；仅作用于输出端，不改变 ISA/响度分析）
  void setVolume(float volume);
  float volume() const;
  void setMuted(bool muted);
  bool isMuted() const;

  // A05 设备与房间：目标布局（应用时保留当前位置并暂停；JOC 会按新预设重新渲染）
  std::string targetLayoutPreset() const;
  bool setTargetLayout(const std::string& preset, std::string* message = nullptr);
  // A05 逐只试音：slot 为 12 槽位 L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr；
  // 按设备实际通道名直接映射到物理输出通道（与当前文件源布局无关）
  // M8 首次引导：未打开文件时也探测一次当前输出设备的通道布局，供逐只试音使用
  void probeOutputDeviceForSetup();
  // M16 A05 声学回环延迟校准：枚举真实输入设备、后台测一次输出→输入回环延迟（不改变主音量/播放链路）
  std::vector<lp::InputDeviceInfo> inputDevices();
  bool startLoopbackCalibration(const std::string& inputDeviceName, std::string* error = nullptr);
  void cancelLoopbackCalibration();
  void resetLoopbackCalibration();
  // M13 输出设备选择：枚举/切换真实输出设备；切换时安全重开当前会话并保持位置（与应用布局一致：保持暂停）
  std::vector<ic::AudioDeviceInfo> outputDevices(bool rescan = false);
  bool setOutputDevice(const std::string& uid, std::string* message = nullptr);
  // Downmix To ST：开关、单个渲染声道的目标（0=关闭 1=L 2=R 3=L+R）与衰减量（dB，0..60）。
  // 设置立即作用于当前会话输出（无会话时记住，下次打开文件生效），并随应用设置持久化。
  bool setStereoDownmixEnabled(bool enabled, std::string* message = nullptr);
  bool setStereoDownmixTarget(const std::string& channelName, int target);
  bool setStereoDownmixAttenuationDb(const std::string& channelName, float attenuationDb);
  bool canTestSpeakerSlot(int slot, std::string* reason = nullptr) const;
  bool startSpeakerTone(int slot, double durationSec = 1.1, std::string* reason = nullptr);
  void stopSpeakerTone();

  bool hasSession() const;
  bool isPlaying() const;
  // M19：当前会话是否走 OpenJOC C ABI 流式实时解码（供可视化为解码线程让出余量）
  bool isJocRealtime() const noexcept;
  PlayerSnapshot snapshot() const;

  // 供 --selftest-audio 自检读出
  int deviceChannels() const;
  int deviceSampleRate() const;
  std::string deviceName() const;

  // ---- 可视化数据（原有 Luminous 体积渲染内核，libs/luminous-viz）----
  // Session 的分析线程经 PCM 抽头把渲染布局音频喂给 luminous::AudioAnalyzer，
  // GL 线程每帧调用 vizLatest() 取最近一帧（三缓冲安全快照）；无会话时返回全零帧。
  luminous::AudioVisualData vizLatest() const;
  // 当前渲染布局对应的 Luminous 布局（角度换算：Luminous 方位角逆时针为正）
  luminous::SpeakerLayout vizLayout() const;

  // A07 工程模式用：最近一帧 ISA MeterFrame，已按 12 槽位（L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr）
  // 重排：rmsDb/peakDb/corr(12×12 上三角) 与 snapshot().rmsDb 槽位一致；未映射槽位保持静音/0。
  ic::MeterFrame latestSlotMeter() const;

  // DD+JOC 源侧电平：LP-JOC 内核逐 AU 计算出的 OAMD 声床/对象电平与位置（非 7.1.4 输出槽位混音）。
  // 非 LP-JOC 文件或尚未就绪时 valid=false。
  lp::JocSourceMeterFrame jocSourceMeters() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};