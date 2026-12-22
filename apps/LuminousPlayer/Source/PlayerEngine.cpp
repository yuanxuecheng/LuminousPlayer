#include "PlayerEngine.h"

#include "JuceAudioOutput.h"
#include "VolumeModel.h"

#include "ic/layout.h"
#include "ic/session.h"
#include "lp/ffmpeg_cli_decoder.h"
#include "lp/ffprobe_probe.h"
#include "lp/lpjoc_cache_decoder.h"
#include "lp/mock_audio_output.h"
#include "lp/mock_signal_decoder.h"
#include "lp/openjoc_cli_decoder.h"
#include "lp/openjoc_stream_decoder.h"

#include <luminous/AudioAnalyzer.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

namespace {

constexpr int kSlots = 12;
const char* kSlotNames[kSlots] = {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"};

int slotOf(const std::string& name) {
  for (int i = 0; i < kSlots; ++i)
    if (name == kSlotNames[i]) return i;
  return -1;
}

// ic 的声道名 → Luminous / BS.2127 规范名（角落布局、左右 / 前后声道对查找依赖这些名字）
std::string vizChannelName(const std::string& n) {
  if (n == "L") return "M+030";
  if (n == "R") return "M-030";
  if (n == "C") return "M+000";
  if (n == "LFE") return "LFE1";
  if (n == "Ls") return "M+090";
  if (n == "Rs") return "M-090";
  if (n == "Lb") return "M+150";
  if (n == "Rb") return "M-150";
  if (n == "Lw") return "M+060";
  if (n == "Rw") return "M-060";
  if (n == "Ltf") return "U+045";
  if (n == "Rtf") return "U-045";
  if (n == "Ltm") return "U+090";
  if (n == "Rtm") return "U-090";
  if (n == "Ltr") return "U+135";
  if (n == "Rtr") return "U-135";
  return n;
}

// ic::LayoutTarget → luminous::SpeakerLayout：角度口径相反（ic 正 = 右；Luminous 逆时针为正 = 左）
luminous::SpeakerLayout makeVizLayout(const ic::LayoutTarget& t) {
  std::vector<luminous::SpeakerChannel> chs;
  chs.reserve(t.speakers.size());
  for (const auto& sp : t.speakers) {
    luminous::SpeakerChannel ch;
    ch.name = vizChannelName(sp.name);
    ch.azimuthDeg = -static_cast<double>(sp.azimuthDeg);
    ch.elevationDeg = static_cast<double>(sp.elevationDeg);
    ch.radius = 1.0;
    ch.isLfe = sp.isLfe;
    chs.push_back(std::move(ch));
  }
  return luminous::SpeakerLayout(t.name.empty() ? std::string("custom") : t.name, std::move(chs));
}

struct DownmixCfg {
  int target = 0; // 0=关闭 1=L 2=R 3=L+R
  float attenuationDb = 0.0f;
};

std::vector<std::string> defaultDownmixChannelNames() {
  return {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"};
}

DownmixCfg defaultDownmixCfgFor(const std::string& name) {
  if (name == "L") return {1, 0.0f};
  if (name == "R") return {2, 0.0f};
  if (name == "C") return {3, 3.0f};
  if (name == "LFE" || name == "LFE1" || name == "LFE2") return {3, 10.0f};
  if (name == "Ls" || name == "SL" || name == "Lb" || name == "BL" || name == "Ltf" || name == "TFL" ||
      name == "Ltr" || name == "TBL" || name == "Lw" || name == "Ltm")
    return {1, 3.0f};
  if (name == "Rs" || name == "SR" || name == "Rb" || name == "BR" || name == "Rtf" || name == "TFR" ||
      name == "Rtr" || name == "TBR" || name == "Rw" || name == "Rtm")
    return {2, 3.0f};
  if (!name.empty()) {
    const char c = name[0];
    if (c == 'L' || c == 'l') return {1, 3.0f};
    if (c == 'R' || c == 'r') return {2, 3.0f};
  }
  return {3, 3.0f};
}

// 探针结果缓存：open 时用 FfprobeCliProbe 跑一次，Session 内直接返回同一份 MediaInfo
struct CachedProbe final : ic::IMediaProbe {
  ic::MediaInfo info;
  ic::MediaInfo probe(const std::string&) override { return info; }
};

std::string baseName(const std::string& path) {
  const size_t a = path.find_last_of("/\\");
  const size_t b = path.find_last_of('.');
  const size_t s = a == std::string::npos ? 0 : a + 1;
  const size_t e = (b == std::string::npos || b < s) ? path.size() : b;
  return path.substr(s, e - s);
}

} // namespace

struct PlayerEngine::Impl {
  std::unique_ptr<lp::JuceAudioOutput> juce;
  std::unique_ptr<lp::LoopbackCalibrator> calibrator; // 依赖 juce 输出扫频；必须在 juce 之后构造、之前析构
  std::unique_ptr<lp::MockAudioOutput> mock; // 无系统音频设备时的兜底
  ic::IAudioOutput* out = nullptr;
  lp::NullCapture capture;
  std::unique_ptr<ic::Session> session;
  std::vector<std::string> renderNames;

  // ---- Luminous 可视化分析（libs/luminous-viz）----
  std::shared_ptr<luminous::AudioAnalyzer> vizAnalyzer;
  std::shared_ptr<const luminous::SpeakerLayout> vizLayoutPtr;
  // 以下状态只在分析线程（tap）里读写；prepare 在 tap 首次进入 / 采样率变化时执行
  bool vizPrepared = false;
  int vizRate = 0;
  std::string vizName;

  mutable std::mutex m;
  std::array<float, kSlots> rms{};
  std::array<float, kSlots> peak{};
  float lufs = -std::numeric_limits<float>::infinity();
  float diff = 0.0f;
  std::array<float, 3> energy{};
  ic::MeterFrame slotMeter; // 12 槽位重排后的最近一帧（A07 工程模式）
  lp::JocSourceMeterFrame jocSource; // DD+JOC 声床/对象电平最近一帧（LP-JOC 进程内解码线程回调写入）
  bool ended = false;
  std::string err;
  std::string hint;
  std::string trackName, containerText, codecText, engineText, engineReason, deviceName, deviceUid, renderLayout, deviceLayout, isaLayout;
  std::string jocMode, jocMessage;
  std::shared_ptr<lp::OpenJocDiagnostics> jocDiag;
  std::atomic<bool> jocRealtimeFlag{false}; // M19：无锁供 GL 线程查（避免每帧 snapshot 锁）
  std::string mediaPath, formatName, formatLongName, audioCodecName, audioProfile, audioCodecTag, sourceLayout;
  int audioStreamIndex = -1, sourceSampleRate = 0, sourceChannels = 0;
  bool hasJOC = false;
  int jocComplexityIndex = -1;
  bool hasVideo = false;
  std::string videoCodecName;
  bool jocBitstreamChecked = false, jocBitstreamJoc = false, jocDec3Present = false, jocDec3Joc = false,
       jocCrossVerified = false;
  ic::EnginePreference enginePref = ic::EnginePreference::Auto;
  float volume = 1.0f; // A02 主音量（输出端数字增益）
  bool muted = false;
  std::string targetPreset = "7.1.4"; // A05 目标房间布局（2.0/5.1/7.1/5.1.4/7.1.4）
  double pendingSeekSec = -1.0;       // JOC 异步准备期间的待执行跳转（准备完成后由 snapshot 落地）
  double durationSec = 0.0;
  int renderChannels = 0, deviceChannels = 0, deviceSampleRate = 0;
  bool demo = false;
  bool allRouted = true;
  std::string routeHint;
  bool downmixEnabled = false;
  std::vector<std::pair<std::string, DownmixCfg>> downmixCfgs;
  std::vector<std::string> renderChNames, isaChNames, deviceChNames;
  std::vector<int> renderToIsa, isaToDevice;

  Impl() {
    juce = std::make_unique<lp::JuceAudioOutput>();
    calibrator = std::make_unique<lp::LoopbackCalibrator>(*juce);
    if (juce->hasOutputDevice()) {
      out = juce.get();
    } else {
      lp::MockAudioOutput::Options mo;
      mo.realtime = true;
      mock = std::make_unique<lp::MockAudioOutput>(mo);
      out = mock.get();
    }
    for (int i = 0; i < kSlots; ++i) {
      rms[static_cast<size_t>(i)] = -200.0f;
      peak[static_cast<size_t>(i)] = -200.0f;
    }
  }

  void resetMeterState() {
    for (int i = 0; i < kSlots; ++i) {
      rms[static_cast<size_t>(i)] = -200.0f;
      peak[static_cast<size_t>(i)] = -200.0f;
    }
    lufs = -std::numeric_limits<float>::infinity();
    diff = 0.0f;
    energy = {0.0f, 0.0f, 0.0f};
    slotMeter = ic::MeterFrame{};
    slotMeter.resizeChannels(kSlots);
    jocSource = lp::JocSourceMeterFrame{};
    ended = false;
    err.clear();
    hint.clear();
    renderNames.clear();
    renderChNames.clear();
    isaChNames.clear();
    deviceChNames.clear();
    renderToIsa.clear();
    isaToDevice.clear();
  }

  void resetViz() {
    std::lock_guard<std::mutex> g(m);
    vizAnalyzer = std::make_shared<luminous::AudioAnalyzer>();
    vizLayoutPtr.reset();
    vizPrepared = false;
    vizRate = 0;
    vizName.clear();
  }

  DownmixCfg downmixCfgLocked(const std::string& name) const {
    for (const auto& kv : downmixCfgs)
      if (kv.first == name) return kv.second;
    return defaultDownmixCfgFor(name);
  }

  void setDownmixCfgLocked(const std::string& name, DownmixCfg cfg) {
    for (auto& kv : downmixCfgs)
      if (kv.first == name) { kv.second = cfg; return; }
    downmixCfgs.emplace_back(name, cfg);
  }

  // 根据当前渲染声道与 Downmix 配置计算 ST 增益并推送给 Session（调用方持锁；setStereoDownmix 仅写原子量）
  void applyDownmixLocked() {
    if (!session) return;
    std::vector<float> gl(renderNames.size(), 0.0f), gr(renderNames.size(), 0.0f);
    if (downmixEnabled) {
      for (size_t i = 0; i < renderNames.size(); ++i) {
        const DownmixCfg cfg = downmixCfgLocked(renderNames[i]);
        if (cfg.target == 0) continue;
        const float gain = cfg.attenuationDb <= 0.0f ? 1.0f : std::pow(10.0f, -cfg.attenuationDb / 20.0f);
        if (cfg.target == 1 || cfg.target == 3) gl[i] = gain;
        if (cfg.target == 2 || cfg.target == 3) gr[i] = gain;
      }
    }
    session->setStereoDownmix(downmixEnabled, gl, gr);
  }

  void updateRoutingStateLocked() {
    routeHint.clear();
    if (downmixEnabled) {
      int off = 0, total = 0;
      for (const auto& nm : renderNames) {
        ++total;
        if (downmixCfgLocked(nm).target == 0) ++off;
      }
      allRouted = off == 0 || total == 0;
      if (off > 0) {
        routeHint = "Downmix To ST 已开启：" + std::to_string(off) + " 个渲染声道已关闭，不会混入 ST";
      }
      return;
    }
    if (renderToIsa.empty()) {
      allRouted = true;
      return;
    }
    int unmapped = 0;
    for (size_t i = 0; i < renderToIsa.size(); ++i) {
      const int isa = renderToIsa[i];
      const int dev = (isa >= 0 && isa < static_cast<int>(isaToDevice.size())) ? isaToDevice[static_cast<size_t>(isa)] : -1;
      if (dev < 0) ++unmapped;
    }
    allRouted = unmapped == 0;
    if (!allRouted) {
      char buf[220];
      std::snprintf(buf, sizeof buf, "设备 %s（%d ch）仅覆盖部分声道：渲染布局 %s（%d ch）有通道未输出",
                    deviceLayout.c_str(), deviceChannels, renderLayout.c_str(), renderChannels);
      routeHint = buf;
    }
  }

  // Session 分析线程回调：渲染布局 planar PCM → luminous::AudioAnalyzer
  void onVizTap(const float* const* chans, int ch, int frames, int sr, double ts) {
    std::shared_ptr<luminous::AudioAnalyzer> an;
    std::shared_ptr<const luminous::SpeakerLayout> lay;
    {
      std::lock_guard<std::mutex> g(m);
      an = vizAnalyzer;
      lay = vizLayoutPtr;
    }
    if (!an || !lay || ch <= 0 || lay->numChannels() != ch) return;
    if (!vizPrepared || vizRate != sr || vizName != lay->name()) {
      luminous::AnalyzerConfig cfg;
      cfg.sampleRate = static_cast<double>(sr);
      // M22 性能：可视化渲染约 13 fps，没必要按默认 512 跳（≈10 ms、94 Hz）做 16 声道 FFT
      // 与 31 子带互谱。改为 20 ms 跳（48 kHz → 960）：50 Hz 更新对视觉仍绰绰有余，
      // AudioAnalyzer 内部平滑系数按 hopSeconds 计算，真实时间常数不变；CPU 约减半。
      cfg.hopSize = std::max(256, static_cast<int>(static_cast<double>(sr) * 0.020 + 0.5));
      cfg.layout = *lay;
      an->prepare(cfg);
      vizPrepared = an->isPrepared();
      vizRate = sr;
      vizName = lay->name();
      if (!vizPrepared) return;
    }
    an->processPlanar(chans, ch, frames, ts);
  }

  void attachCallbacks(ic::Session* s) {
    s->setPcmTapCallback([this](const float* const* chans, int ch, int frames, int sr, double ts) {
      onVizTap(chans, ch, frames, sr, ts);
    });
    s->setEventCallback([this](const ic::Event& e) {
      std::lock_guard<std::mutex> g(m);
      switch (e.type) {
        case ic::EventType::Ended: ended = true; break;
        case ic::EventType::ErrorRaised:
          err = e.code;
          if (!e.msg.empty()) err += ": " + e.msg;
          break;
        case ic::EventType::WarningRaised:
          if (hint.empty() && !e.code.empty()) hint = e.code + (e.msg.empty() ? "" : " · " + e.msg);
          break;
        default: break;
      }
    });
    s->setMeterCallback([this](const ic::MeterFrame& mf) {
      std::lock_guard<std::mutex> g(m);
      for (int i = 0; i < kSlots; ++i) {
        rms[static_cast<size_t>(i)] = -200.0f;
        peak[static_cast<size_t>(i)] = -200.0f;
      }
      const size_t n = std::min(renderNames.size(), mf.rmsDb.size());
      for (size_t c = 0; c < n; ++c) {
        const int slot = slotOf(renderNames[c]);
        if (slot < 0) continue;
        rms[static_cast<size_t>(slot)] = mf.rmsDb[c];
        if (c < mf.peakDb.size()) peak[static_cast<size_t>(slot)] = mf.peakDb[c];
      }
      if (std::isfinite(mf.lufsM)) lufs = mf.lufsM;
      else if (std::isfinite(mf.lufsI)) lufs = mf.lufsI;
      diff = mf.diffuseness;
      for (int a = 0; a < 3; ++a)
        energy[static_cast<size_t>(a)] = std::isfinite(mf.energy[a]) ? mf.energy[a] : 0.0f;

      // A07：把渲染通道顺序的 MeterFrame 重排为 12 槽位（含 12×12 相关矩阵上三角）
      slotMeter = ic::MeterFrame{};
      slotMeter.resizeChannels(kSlots);
      slotMeter.ptsUs = mf.ptsUs;
      slotMeter.hostTime = mf.hostTime;
      slotMeter.lufsM = mf.lufsM;
      slotMeter.lufsS = mf.lufsS;
      slotMeter.lufsI = mf.lufsI;
      slotMeter.lra = mf.lra;
      slotMeter.diffuseness = mf.diffuseness;
      for (int m = 0; m < 9; ++m) slotMeter.hoa[m] = mf.hoa[m];
      for (int a = 0; a < 3; ++a) slotMeter.energy[a] = mf.energy[a];
      for (int sl = 0; sl < kSlots; ++sl) {
        slotMeter.rmsDb[static_cast<size_t>(sl)] = rms[static_cast<size_t>(sl)];
        slotMeter.peakDb[static_cast<size_t>(sl)] = peak[static_cast<size_t>(sl)];
      }
      const int renderCh = static_cast<int>(std::min(renderNames.size(), static_cast<size_t>(mf.channels)));
      for (int c = 0; c < renderCh; ++c) {
        const int slot = slotOf(renderNames[static_cast<size_t>(c)]);
        if (slot >= 0 && c < static_cast<int>(mf.truePeakDb.size()))
          slotMeter.truePeakDb[static_cast<size_t>(slot)] = mf.truePeakDb[static_cast<size_t>(c)];
      }
      for (int a = 0; a < renderCh; ++a) {
        const int sa = slotOf(renderNames[static_cast<size_t>(a)]);
        if (sa < 0) continue;
        for (int b = a + 1; b < renderCh; ++b) {
          const int sb = slotOf(renderNames[static_cast<size_t>(b)]);
          if (sb < 0 || sa == sb) continue;
          const int idx = ic::MeterFrame::corrIndex(sa, sb, kSlots);
          if (idx >= 0) slotMeter.corr[static_cast<size_t>(idx)] = mf.correlation(a, b);
        }
      }
    });
  }

  // open 成功后抽取会话元数据到 UI 字段（调用方不持锁）
  void fillMeta(ic::Session* s, const ic::MediaInfo& info, const ic::TrackInfo* at) {
    const ic::ChannelMap& cm = s->channelMap();
    std::vector<std::string> names;
    for (const auto& sp : cm.renderLayout.speakers) names.push_back(sp.name);
    const ic::LayoutTarget devLayout = cm.deviceLayout;
    std::lock_guard<std::mutex> g(m);
    renderNames = std::move(names);
    renderChNames.clear();
    isaChNames.clear();
    deviceChNames.clear();
    for (const auto& sp : cm.renderLayout.speakers) renderChNames.push_back(sp.name);
    for (const auto& sp : cm.isaLayout.speakers) isaChNames.push_back(sp.name);
    for (const auto& sp : cm.deviceLayout.speakers) deviceChNames.push_back(sp.name);
    renderToIsa = cm.renderToIsa;
    isaToDevice = cm.isaToDevice;
    renderLayout = cm.renderLayout.name;
    isaLayout = cm.isaLayout.name;
    renderChannels = cm.renderLayout.channelCount();
    vizLayoutPtr = std::make_shared<luminous::SpeakerLayout>(makeVizLayout(cm.renderLayout));
    deviceLayout = devLayout.name;
    deviceChannels = devLayout.channelCount();
    deviceSampleRate = 0;
    if (out) {
      const ic::OutputConfig oc = out->config();
      if (oc.sampleRate > 0) deviceSampleRate = oc.sampleRate;
      ic::AudioDeviceInfo cur;
      if (out == juce.get()) {
        cur = juce->currentDeviceInfo();
      } else {
        const auto devs = out->devices();
        if (!devs.empty()) cur = devs.front();
      }
      if (!cur.name.empty()) {
        deviceName = cur.name;
        deviceUid = cur.uid;
        if (deviceSampleRate <= 0) deviceSampleRate = static_cast<int>(cur.nominalSampleRate + 0.5);
      }
    }
    if (deviceSampleRate <= 0) deviceSampleRate = 48000;
    durationSec = info.durationSec;
    containerText = ic::toString(info.container);
    codecText = at ? std::string(ic::toString(at->codec)) + (at->hasJOC ? " JOC" : "") + " · " + at->layoutName + " · " +
                        std::to_string(at->sampleRate / 1000) + " kHz"
                   : std::string("-");
    engineText = ic::toString(s->activeEngine());
    engineReason = ic::reasonTextZh(s->decision().reasonKey);
    updateRoutingStateLocked();
    applyDownmixLocked();
  }
};

PlayerEngine::PlayerEngine() : impl_(std::make_unique<Impl>()) {}
PlayerEngine::~PlayerEngine() { close(); }

bool PlayerEngine::openFile(const std::string& utf8Path, std::string* error) {
  close();
  impl_->resetViz();
  lp::FfprobeCliProbe prober;
  ic::MediaInfo info = prober.probe(utf8Path);
  if (info.container == ic::Container::Unknown && info.tracks.empty()) {
    const std::string e = "探针失败: " + prober.lastError();
    if (error) *error = e;
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->err = e;
    return false;
  }
  const ic::TrackInfo* at = info.firstAudio();
  if (!at) {
    const std::string e = "文件没有音频轨";
    if (error) *error = e;
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->err = e;
    return false;
  }

  auto probePtr = std::make_shared<CachedProbe>();
  probePtr->info = info;

  std::string preset;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    preset = impl_->targetPreset.empty() ? std::string("7.1.4") : impl_->targetPreset;
  }
  const ic::LayoutTarget targetLayout = ic::makeBuiltinLayout(preset);

  ic::OpenOptions opts;
  opts.path = utf8Path;
  opts.target = targetLayout;
  opts.preferredSampleRate = at->sampleRate > 0 ? at->sampleRate : 48000;
  opts.engine = impl_->enginePref;

  auto session = ic::Session::create(opts, impl_->out, &impl_->capture);
  session->setProbe(probePtr);
  std::string jocMode, jocMessage;
  std::shared_ptr<lp::OpenJocDiagnostics> jocDiagLocal;
  if (at->hasJOC) {
    bool jocSelected = false;
    // 7.1.4：优先自研 LP-JOC 逐声道独立渲染，避免 OpenJOC 兼容渲染器把
    // Lb/Ltr→Ls、Rb/Rtr→Rs、Ltf→L、Rtf→R 以约 -1.6 dB 复制叠加。
    if (preset == "7.1.4") {
      if (auto lj = std::make_unique<lp::LpJocCacheDecoder>(); lj->available()) {
        jocDiagLocal = lj->diagnostics();
        PlayerEngine::Impl* implPtr = impl_.get();
        lj->setJocMeterCallback([implPtr](const lp::JocSourceMeterFrame& frame) {
          std::lock_guard<std::mutex> g(implPtr->m);
          implPtr->jocSource = frame;
        });
        session->setDecoder(std::move(lj));
        jocMode = "lpjoc";
        jocMessage = "Dolby Atmos · 自研 LP-JOC 逐声道独立渲染（非 Dolby 认证）· " + preset;
        if (at->jocComplexityIndex > 0)
          jocMessage += " · complexity_index=" + std::to_string(at->jocComplexityIndex);
        jocSelected = true;
      }
    }
    if (!jocSelected && lp::OpenJocStreamDecoder::supported()) {
      // M19：OpenJOC C ABI 流式实时解码——ffmpeg 只抽裸流，不整段预渲染；打开文件后首帧几十毫秒内产出。
      auto oj = std::make_unique<lp::OpenJocStreamDecoder>();
      jocDiagLocal = oj->diagnostics();
      session->setDecoder(std::move(oj));
      jocMode = "openjoc";
      jocMessage = "Dolby Atmos · JOC 实时流式渲染（OpenJOC C ABI）· " + preset;
      if (at->jocComplexityIndex > 0)
        jocMessage += " · complexity_index=" + std::to_string(at->jocComplexityIndex);
    } else if (!jocSelected && !lp::OpenJocStreamDecoder::supported()) {
      if (auto oj = std::make_unique<lp::OpenJocCliDecoder>(); oj->available()) {
        // 兜底：构建未带 OpenJOC C ABI 动态库时才退回旧 CLI 整段渲染
        jocDiagLocal = oj->diagnostics();
        session->setDecoder(std::move(oj));
        jocMode = "openjoc";
        jocMessage = "Dolby Atmos · JOC 渲染（OpenJOC CLI）· " + preset;
        if (at->jocComplexityIndex > 0)
          jocMessage += " · complexity_index=" + std::to_string(at->jocComplexityIndex);
      } else {
        session->setDecoder(std::make_unique<lp::FfmpegCliDecoder>());
        jocMode = "bed-fallback";
        jocMessage = "OpenJOC 不可用，当前为 bed 声道床解码；顶部/后环绕可能被混入侧环绕，不代表 Atmos 最终听感";
      }
    }
  } else {
    session->setDecoder(std::make_unique<lp::FfmpegCliDecoder>());
  }
  impl_->resetMeterState();
  impl_->attachCallbacks(session.get());
  if (!session->open()) {
    std::string e = "会话打开失败";
    {
      std::lock_guard<std::mutex> g(impl_->m);
      if (!impl_->err.empty()) e = impl_->err;
      impl_->err = e;
    }
    if (error) *error = e;
    return false;
  }
  impl_->session = std::move(session);
  {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->pendingSeekSec = -1.0;
    impl_->demo = false;
    impl_->trackName = baseName(utf8Path);
    impl_->jocMode = std::move(jocMode);
    impl_->jocMessage = std::move(jocMessage);
    impl_->jocDiag = std::move(jocDiagLocal);
    impl_->jocRealtimeFlag.store(impl_->jocMode == "openjoc" && impl_->jocDiag && impl_->jocDiag->realtime,
                                 std::memory_order_relaxed);
    impl_->mediaPath = info.path;
    impl_->formatName = info.formatName;
    impl_->formatLongName = info.formatLongName;
    impl_->audioCodecName = at->codecName;
    impl_->audioProfile = at->profile;
    impl_->audioCodecTag = at->codecTag;
    impl_->sourceLayout = at->layoutName;
    impl_->audioStreamIndex = at->streamIndex;
    impl_->sourceSampleRate = at->sampleRate;
    impl_->sourceChannels = at->channels;
    impl_->hasJOC = at->hasJOC;
    impl_->jocComplexityIndex = at->jocComplexityIndex;
    impl_->jocBitstreamChecked = at->jocBitstreamChecked;
    impl_->jocBitstreamJoc = at->jocBitstreamJoc;
    impl_->jocDec3Present = at->jocDec3Present;
    impl_->jocDec3Joc = at->jocDec3Joc;
    impl_->jocCrossVerified = at->jocCrossVerified;
    if (const ic::TrackInfo* vt = info.firstVideo()) {
      impl_->hasVideo = true;
      impl_->videoCodecName = vt->codecName;
    } else {
      impl_->hasVideo = false;
      impl_->videoCodecName.clear();
    }
  }
  impl_->fillMeta(impl_->session.get(), info, at);
  return true;
}

bool PlayerEngine::openDemo(std::string* error) {
  close();
  impl_->resetViz();
  std::string preset;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    preset = impl_->targetPreset.empty() ? std::string("7.1.4") : impl_->targetPreset;
  }
  const ic::LayoutTarget demoLayout = ic::makeBuiltinLayout(preset);
  auto probePtr = std::make_shared<CachedProbe>();
  ic::MediaInfo& info = probePtr->info;
  info.path = "luminous://mock-" + preset;
  info.container = ic::Container::Mkv;
  info.formatName = "matroska,webm";
  info.formatLongName = "Mock " + preset + " signal";
  info.durationSec = 180.0;
  info.conf = ic::ProbeConfidence::Medium;
  ic::TrackInfo ti;
  ti.index = 0;
  ti.streamIndex = 0;
  ti.type = ic::TrackType::Audio;
  ti.codec = ic::Codec::Pcm;
  ti.codecName = "pcm_f32le";
  ti.profile = "Mock " + preset + " signal";
  ti.sampleRate = 48000;
  ti.channels = demoLayout.channelCount();
  ti.layoutName = preset;
  ti.durationSec = 180.0;
  ti.isDefault = true;
  info.tracks.push_back(ti);
  const ic::TrackInfo* at = info.firstAudio();

  ic::OpenOptions opts;
  opts.path = info.path;
  opts.target = demoLayout;
  opts.preferredSampleRate = 48000;
  opts.engine = impl_->enginePref;

  auto session = ic::Session::create(opts, impl_->out, &impl_->capture);
  session->setProbe(probePtr);
  // 演示音：每通道正弦 500+250·c Hz，峰值 0.06（避免刺耳）
  session->setDecoder(std::make_unique<lp::MockSignalDecoder>(demoLayout, 48000, 180.0, 0.06f));
  impl_->resetMeterState();
  impl_->attachCallbacks(session.get());
  if (!session->open()) {
    std::string e = "演示会话打开失败";
    if (error) *error = e;
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->err = e;
    return false;
  }
  impl_->session = std::move(session);
  {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->pendingSeekSec = -1.0;
    impl_->demo = true;
    impl_->trackName = "Luminous Demo · " + preset;
    impl_->jocMode.clear();
    impl_->jocMessage.clear();
    impl_->jocDiag.reset();
    impl_->mediaPath = info.path;
    impl_->formatName = info.formatName;
    impl_->formatLongName = info.formatLongName;
    impl_->audioCodecName = ti.codecName;
    impl_->audioProfile = ti.profile;
    impl_->audioCodecTag.clear();
    impl_->sourceLayout = ti.layoutName;
    impl_->audioStreamIndex = ti.streamIndex;
    impl_->sourceSampleRate = ti.sampleRate;
    impl_->sourceChannels = ti.channels;
    impl_->hasJOC = false;
    impl_->jocComplexityIndex = -1;
    impl_->jocBitstreamChecked = impl_->jocBitstreamJoc = false;
    impl_->jocDec3Present = impl_->jocDec3Joc = impl_->jocCrossVerified = false;
  }
  impl_->fillMeta(impl_->session.get(), info, at);
  return true;
}

bool PlayerEngine::play() {
  if (!impl_->session) return false;
  const bool ok = impl_->session->play();
  if (ok) {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->ended = false;
  } else {
    std::lock_guard<std::mutex> g(impl_->m);
    if (impl_->hint.empty()) impl_->hint = "输出设备启动失败";
  }
  return ok;
}

bool PlayerEngine::pause() { return impl_->session ? impl_->session->pause() : false; }

bool PlayerEngine::togglePlay() {
  if (!impl_->session) return false;
  if (impl_->session->state() == ic::SessionState::Playing) return pause();
  return play();
}

bool PlayerEngine::setEnginePreference(ic::EnginePreference pref) {
  if (!impl_) return false;
  ic::Session* s = nullptr;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->enginePref = pref;
    s = impl_->session.get();
  }
  if (!s) return true;
  // 不在锁内调用 switchEngine：EngineSwitched 事件回调会再次进入本对象的锁
  if (!s->switchEngine(pref)) return false;
  const std::string eng = ic::toString(s->activeEngine());
  const std::string why = ic::reasonTextZh(s->decision().reasonKey);
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->engineText = eng;
  impl_->engineReason = why;
  return true;
}

ic::EnginePreference PlayerEngine::enginePreference() const {
  if (!impl_) return ic::EnginePreference::Auto;
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->enginePref;
}

void PlayerEngine::setVolume(float volume) {
  if (!impl_) return;
  const float v = lp::ui::clampVolume(volume);
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->volume = v;
  if (impl_->juce) impl_->juce->setMasterGain(lp::ui::effectiveMasterGain(impl_->volume, impl_->muted));
}

float PlayerEngine::volume() const {
  if (!impl_) return 1.0f;
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->volume;
}

void PlayerEngine::setMuted(bool muted) {
  if (!impl_) return;
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->muted = muted;
  if (impl_->juce) impl_->juce->setMasterGain(lp::ui::effectiveMasterGain(impl_->volume, impl_->muted));
}

bool PlayerEngine::isMuted() const {
  if (!impl_) return false;
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->muted;
}

std::string PlayerEngine::targetLayoutPreset() const {
  if (!impl_) return "7.1.4";
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->targetPreset.empty() ? std::string("7.1.4") : impl_->targetPreset;
}

bool PlayerEngine::setTargetLayout(const std::string& preset, std::string* message) {
  if (!impl_) return false;
  const ic::LayoutTarget target = ic::makeBuiltinLayout(preset);
  if (target.empty()) {
    if (message) *message = "不支持的布局预设：" + preset;
    return false;
  }
  std::string oldPreset;
  bool hasSession = false, wasDemo = false;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    oldPreset = impl_->targetPreset.empty() ? std::string("7.1.4") : impl_->targetPreset;
    if (preset == oldPreset) {
      if (message) *message = "目标布局已是 " + preset + "（" + std::to_string(target.channelCount()) + " 只音箱）";
      return true;
    }
    hasSession = impl_->session != nullptr;
    wasDemo = impl_->demo;
  }
  if (!hasSession) {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->targetPreset = preset;
    if (message) *message = "目标布局已设为 " + preset + "（下次打开文件生效）";
    return true;
  }

  // 记录当前位置；播放中先暂停，应用后保持暂停（A05 试音也要求输出停止）
  const PlayerSnapshot before = snapshot();
  const double oldPos = before.posSec;
  const bool wasEnded = before.ended || before.stateText == "ENDED";
  if (before.playing) pause();
  std::string path;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    path = impl_->mediaPath;
  }

  {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->targetPreset = preset;
  }
  std::string err;
  const bool ok = wasDemo ? openDemo(&err) : openFile(path, &err);
  if (!ok) {
    {
      std::lock_guard<std::mutex> g(impl_->m);
      impl_->targetPreset = oldPreset;
    }
    std::string ignore;
    if (wasDemo) openDemo(&ignore); else openFile(path, &ignore);
    if (message) *message = "应用目标布局失败：" + err;
    return false;
  }

  PlayerSnapshot after = snapshot();
  if (after.durationSec > 0.1 && !wasEnded && oldPos > 0.05) {
    // JOC 异步准备时 seekFraction 会先记为 pendingSeekSec，等就绪后自动落地，位置不丢
    seekFraction(std::min(1.0, oldPos / after.durationSec));
  }
  if (message) {
    *message = "目标布局已设为 " + preset + "（" + std::to_string(target.channelCount()) + " 只音箱）";
    if (after.jocPreparing) {
      *message += "；JOC 正按新布局重新渲染";
    } else if (after.renderLayout != preset && !after.renderLayout.empty()) {
      std::string shown = after.renderLayout;
      if (shown.rfind("ffmpeg:", 0) == 0) shown = shown.substr(7);
      *message += "；当前文件实际渲染 " + shown + "（不做上混）";
    }
  }
  return true;
}

void PlayerEngine::probeOutputDeviceForSetup() {
  if (!impl_ || !impl_->juce || impl_->out != impl_->juce.get()) return;
  if (impl_->session) return; // 播放会话已给出权威设备映射，不覆盖
  const auto devs = impl_->juce->outputDevices(false);
  if (devs.empty()) return;
  const ic::AudioDeviceInfo* chosen = nullptr;
  for (const auto& d : devs)
    if (d.isDefault) { chosen = &d; break; }
  if (!chosen) chosen = &devs.front();
  const ic::AudioDeviceInfo& d = *chosen;
  int ch = d.maxOutputChannels > 0 ? d.maxOutputChannels : 2;
  // 与 Session::open 相同的设备布局选取口径：按通道数取最接近的内置布局，再截断到设备通道数
  ic::LayoutTarget devLayout = ic::makeBuiltinLayout("2.0");
  for (const char* nm : {"7.1.4", "5.1.4", "7.1", "5.1", "2.0"}) {
    const ic::LayoutTarget cand = ic::makeBuiltinLayout(nm);
    if (cand.channelCount() <= ch) { devLayout = cand; break; }
  }
  if (devLayout.channelCount() > ch) {
    while (devLayout.speakers.size() > static_cast<size_t>(ch)) devLayout.speakers.pop_back();
  }
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->deviceChNames.clear();
  for (const auto& sp : devLayout.speakers) impl_->deviceChNames.push_back(sp.name);
  impl_->deviceLayout = devLayout.name;
  impl_->deviceChannels = devLayout.channelCount();
  impl_->deviceName = d.name;
  impl_->deviceUid = d.uid;
  impl_->deviceSampleRate = d.nominalSampleRate > 0.0 ? static_cast<int>(d.nominalSampleRate + 0.5) : 48000;
}

std::vector<ic::AudioDeviceInfo> PlayerEngine::outputDevices(bool rescan) {
  if (!impl_ || !impl_->juce || impl_->out != impl_->juce.get()) return {};
  return impl_->juce->outputDevices(rescan);
}

bool PlayerEngine::setOutputDevice(const std::string& uid, std::string* message) {
  if (!impl_ || uid.empty()) {
    if (message) *message = "无效的输出设备";
    return false;
  }
  if (!impl_->juce || impl_->out != impl_->juce.get()) {
    if (message) *message = "当前为模拟输出，无法切换物理输出设备";
    return false;
  }
  const ic::AudioDeviceInfo cur = impl_->juce->currentDeviceInfo();
  if (cur.uid == uid) {
    if (message) *message = "已在使用该输出设备：" + cur.name;
    return true;
  }
  const auto devs = impl_->juce->outputDevices(false);
  const ic::AudioDeviceInfo* target = nullptr;
  for (const auto& d : devs)
    if (d.uid == uid) { target = &d; break; }
  if (!target) {
    if (message) *message = "未找到输出设备（请刷新设备列表后重试）";
    return false;
  }

  const PlayerSnapshot before = snapshot();
  const double oldPos = before.posSec;
  bool hadSession = false, wasDemo = false, wasPlaying = false;
  std::string path;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    hadSession = impl_->session != nullptr;
    wasDemo = impl_->demo;
    path = impl_->mediaPath;
  }
  wasPlaying = before.playing;
  impl_->juce->stopTestTone();
  if (hadSession) {
    if (before.playing) pause();
    // 先释放 Session（含其线程/输出回调）再切换 AudioDeviceManager 设备
    std::unique_ptr<ic::Session> old = std::move(impl_->session);
    old.reset();
  }

  std::string err;
  if (!impl_->juce->selectOutputDevice(uid, &err)) {
    if (hadSession) {
      std::string ignore;
      const bool ok = wasDemo ? openDemo(&ignore) : openFile(path, &ignore);
      if (ok) {
        const PlayerSnapshot a = snapshot();
        if (a.durationSec > 0.1 && oldPos > 0.05) seekFraction(std::min(1.0, oldPos / a.durationSec));
      }
    }
    if (message) *message = "切换输出设备失败：" + err;
    return false;
  }
  // 更新设备字段（此时无会话，可直接探测新设备布局）
  probeOutputDeviceForSetup();
  bool reopened = false;
  std::string reopenErr;
  if (hadSession) {
    reopened = wasDemo ? openDemo(&reopenErr) : openFile(path, &reopenErr);
    if (reopened) {
      const PlayerSnapshot a = snapshot();
      if (a.durationSec > 0.1 && oldPos > 0.05) seekFraction(std::min(1.0, oldPos / a.durationSec));
      if (wasPlaying) play();
    }
  }
  const PlayerSnapshot after = snapshot();
  const int ch = after.deviceChannels > 0 ? after.deviceChannels : target->maxOutputChannels;
  const int sr = after.deviceSampleRate > 0 ? after.deviceSampleRate : static_cast<int>(target->nominalSampleRate + 0.5);
  if (message) {
    *message = "输出设备已切换为 " + target->name + "（" + std::to_string(ch) + " ch · " + std::to_string(sr / 1000) +
               " kHz）";
    if (hadSession) {
      *message += reopened ? "；当前文件已按新设备重开并保持原位置" : "；但重新打开当前文件失败：" + reopenErr;
    }
  }
  return reopened || !hadSession;
}

bool PlayerEngine::setStereoDownmixEnabled(bool enabled, std::string* message) {
  if (!impl_) return false;
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->downmixEnabled = enabled;
  impl_->updateRoutingStateLocked();
  impl_->applyDownmixLocked();
  if (message) *message = enabled ? "Downmix To ST 已开启" : "Downmix To ST 已关闭";
  return true;
}

bool PlayerEngine::setStereoDownmixTarget(const std::string& channelName, int target) {
  if (!impl_ || channelName.empty()) return false;
  if (target < 0 || target > 3) return false;
  std::lock_guard<std::mutex> g(impl_->m);
  DownmixCfg cfg = impl_->downmixCfgLocked(channelName);
  cfg.target = target;
  impl_->setDownmixCfgLocked(channelName, cfg);
  impl_->updateRoutingStateLocked();
  impl_->applyDownmixLocked();
  return true;
}

bool PlayerEngine::setStereoDownmixAttenuationDb(const std::string& channelName, float attenuationDb) {
  if (!impl_ || channelName.empty()) return false;
  if (!std::isfinite(attenuationDb)) return false;
  const float clamped = std::clamp(attenuationDb, 0.0f, 60.0f);
  std::lock_guard<std::mutex> g(impl_->m);
  DownmixCfg cfg = impl_->downmixCfgLocked(channelName);
  cfg.attenuationDb = clamped;
  impl_->setDownmixCfgLocked(channelName, cfg);
  impl_->applyDownmixLocked();
  return true;
}

bool PlayerEngine::canTestSpeakerSlot(int slot, std::string* reason) const {
  if (!impl_ || slot < 0 || slot >= kSlots) {
    if (reason) *reason = "无效的声道";
    return false;
  }
  if (!impl_->juce || impl_->out != impl_->juce.get()) {
    if (reason) *reason = "当前为模拟输出，无法向物理音箱发出测试音";
    return false;
  }
  std::lock_guard<std::mutex> g(impl_->m);
  if (!impl_->session && impl_->deviceChNames.empty()) {
    if (reason) *reason = "请先打开文件或演示";
    return false;
  }
  const std::string name = kSlotNames[slot];
  for (const auto& dn : impl_->deviceChNames)
    if (dn == name) return true;
  if (reason) {
    *reason = "当前设备（" + impl_->deviceLayout + "，" + std::to_string(impl_->deviceChannels) +
              "ch）未覆盖 " + name + " 声道";
  }
  return false;
}

bool PlayerEngine::startSpeakerTone(int slot, double durationSec, std::string* reason) {
  if (!canTestSpeakerSlot(slot, reason)) return false;
  int devIdx = -1;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    const std::string name = kSlotNames[slot];
    for (size_t i = 0; i < impl_->deviceChNames.size(); ++i)
      if (impl_->deviceChNames[i] == name) { devIdx = static_cast<int>(i); break; }
  }
  if (devIdx < 0) {
    if (reason) *reason = "设备未覆盖该声道";
    return false;
  }
  if (!impl_->juce->startTestTone(devIdx, 880.0, durationSec)) {
    if (reason) *reason = "测试音启动失败：" + impl_->juce->lastError();
    return false;
  }
  return true;
}

void PlayerEngine::stopSpeakerTone() {
  if (impl_ && impl_->juce) impl_->juce->stopTestTone();
}

void PlayerEngine::seekFraction(double f) {
  if (!impl_ || !impl_->session) return;
  f = std::clamp(f, 0.0, 1.0);
  const double durSec = impl_->durationSec;
  if (durSec <= 0.0) return;
  if (impl_->session->decoderPreparing()) {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->pendingSeekSec = f * durSec;
    return;
  }
  {
    std::lock_guard<std::mutex> g(impl_->m);
    impl_->pendingSeekSec = -1.0;
  }
  impl_->session->seek(static_cast<int64_t>(f * durSec * 1e6));
}

void PlayerEngine::close() {
  if (!impl_) return;
  if (impl_->calibrator) impl_->calibrator->cancel();
  if (impl_->juce) {
    impl_->juce->stopCalibrationChirp();
    impl_->juce->stopTestTone();
  }
  if (impl_->session) {
    std::unique_ptr<ic::Session> old = std::move(impl_->session);
    old.reset(); // 停线程/关输出（先 join 分析线程，再释放可视化分析器；不持锁，避免与回调互锁）
  }
  std::lock_guard<std::mutex> g(impl_->m);
  impl_->pendingSeekSec = -1.0;
  impl_->vizAnalyzer.reset();
  impl_->vizLayoutPtr.reset();
  impl_->vizPrepared = false;
  impl_->vizRate = 0;
  impl_->vizName.clear();
  impl_->jocDiag.reset();
  impl_->jocRealtimeFlag.store(false, std::memory_order_relaxed);
  impl_->jocMode.clear();
  impl_->jocMessage.clear();
  impl_->mediaPath.clear();
  impl_->formatName.clear();
  impl_->formatLongName.clear();
  impl_->audioCodecName.clear();
  impl_->audioProfile.clear();
  impl_->audioCodecTag.clear();
  impl_->sourceLayout.clear();
  impl_->audioStreamIndex = -1;
  impl_->sourceSampleRate = 0;
  impl_->sourceChannels = 0;
  impl_->hasJOC = false;
  impl_->jocComplexityIndex = -1;
  impl_->jocBitstreamChecked = impl_->jocBitstreamJoc = false;
  impl_->jocDec3Present = impl_->jocDec3Joc = impl_->jocCrossVerified = false;
  impl_->hasVideo = false;
  impl_->videoCodecName.clear();
}

luminous::AudioVisualData PlayerEngine::vizLatest() const {
  luminous::AudioVisualData out;
  if (!impl_) return out;
  std::shared_ptr<luminous::AudioAnalyzer> an;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    an = impl_->vizAnalyzer;
  }
  if (an) return an->latest();
  return out;
}

luminous::SpeakerLayout PlayerEngine::vizLayout() const {
  if (!impl_) return {};
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->vizLayoutPtr ? *impl_->vizLayoutPtr : luminous::SpeakerLayout{};
}

lp::JocSourceMeterFrame PlayerEngine::jocSourceMeters() const {
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->jocSource;
}

ic::MeterFrame PlayerEngine::latestSlotMeter() const {
  if (!impl_) return {};
  std::lock_guard<std::mutex> g(impl_->m);
  return impl_->slotMeter;
}

bool PlayerEngine::hasSession() const { return impl_ && impl_->session != nullptr; }

bool PlayerEngine::isJocRealtime() const noexcept {
  return impl_ && impl_->jocRealtimeFlag.load(std::memory_order_relaxed);
}

bool PlayerEngine::isPlaying() const {
  if (!impl_) return false;
  ic::Session* se = nullptr;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    se = impl_->session.get();
  }
  return se && se->state() == ic::SessionState::Playing;
}

int PlayerEngine::deviceChannels() const {
  if (!impl_ || !impl_->out) return 0;
  if (impl_->out == impl_->juce.get() && impl_->juce) return impl_->juce->currentDeviceInfo().maxOutputChannels;
  const auto d = impl_->out->devices();
  return d.empty() ? 0 : d[0].maxOutputChannels;
}

int PlayerEngine::deviceSampleRate() const {
  if (!impl_ || !impl_->out) return 0;
  if (impl_->out == impl_->juce.get() && impl_->juce)
    return static_cast<int>(impl_->juce->currentDeviceInfo().nominalSampleRate + 0.5);
  const auto d = impl_->out->devices();
  return d.empty() ? 0 : static_cast<int>(d[0].nominalSampleRate + 0.5);
}

std::string PlayerEngine::deviceName() const {
  if (!impl_ || !impl_->out) return {};
  if (impl_->out == impl_->juce.get() && impl_->juce) return impl_->juce->currentDeviceInfo().name;
  const auto d = impl_->out->devices();
  return d.empty() ? std::string() : d[0].name;
}

PlayerSnapshot PlayerEngine::snapshot() const {
  PlayerSnapshot s;
  if (!impl_) return s;
  // JOC 异步准备完成后落地挂起的跳转（在锁外调用 Session::seek，避免跨模块持锁）
  double pending = -1.0;
  {
    std::lock_guard<std::mutex> g(impl_->m);
    if (impl_->pendingSeekSec >= 0.0 && impl_->session && !impl_->session->decoderPreparing()) {
      pending = impl_->pendingSeekSec;
      impl_->pendingSeekSec = -1.0;
    }
  }
  if (pending >= 0.0 && impl_->session) impl_->session->seek(static_cast<int64_t>(pending * 1e6));

  std::lock_guard<std::mutex> g(impl_->m);
  ic::Session* se = impl_->session.get();
  s.hasSession = se != nullptr;
  s.demo = impl_->demo;
  s.trackName = impl_->trackName;
  s.containerText = impl_->containerText;
  s.codecText = impl_->codecText;
  s.durationSec = impl_->durationSec;
  s.rmsDb = impl_->rms;
  s.peakDb = impl_->peak;
  s.lufs = impl_->lufs;
  s.diffuseness = impl_->diff;
  s.energy = impl_->energy;
  s.renderLayout = impl_->renderLayout;
  s.renderChannels = impl_->renderChannels;
  s.targetLayout = impl_->targetPreset.empty() ? std::string("7.1.4") : impl_->targetPreset;
  s.targetChannels = ic::makeBuiltinLayout(s.targetLayout).channelCount();
  s.deviceLayout = impl_->deviceLayout;
  s.deviceChannels = impl_->deviceChannels;
  s.deviceSampleRate = impl_->deviceSampleRate;
  s.engine = impl_->engineText;
  s.engineReason = impl_->engineReason;
  s.enginePref = impl_->enginePref;
  s.deviceName = impl_->deviceName;
  s.deviceUid = impl_->deviceUid;
  s.ended = impl_->ended;
  s.error = impl_->err;
  s.hint = impl_->hint;
  if (!impl_->routeHint.empty()) {
    if (!s.hint.empty()) s.hint += "；";
    s.hint += impl_->routeHint;
  }
  s.allRouted = impl_->allRouted;
  s.jocMode = impl_->jocMode;
  s.jocMessage = impl_->jocMessage;
  s.mediaPath = impl_->mediaPath;
  s.formatName = impl_->formatName;
  s.formatLongName = impl_->formatLongName;
  s.audioCodecName = impl_->audioCodecName;
  s.audioProfile = impl_->audioProfile;
  s.audioCodecTag = impl_->audioCodecTag;
  s.sourceLayout = impl_->sourceLayout;
  s.audioStreamIndex = impl_->audioStreamIndex;
  s.sourceSampleRate = impl_->sourceSampleRate;
  s.sourceChannels = impl_->sourceChannels;
  s.hasJOC = impl_->hasJOC;
  s.jocComplexityIndex = impl_->jocComplexityIndex;
  s.jocBitstreamChecked = impl_->jocBitstreamChecked;
  s.jocBitstreamJoc = impl_->jocBitstreamJoc;
  s.jocDec3Present = impl_->jocDec3Present;
  s.jocDec3Joc = impl_->jocDec3Joc;
  s.jocCrossVerified = impl_->jocCrossVerified;
  s.hasVideo = impl_->hasVideo;
  s.videoCodecName = impl_->videoCodecName;
  if (impl_->jocDiag) {
    std::lock_guard<std::mutex> dg(impl_->jocDiag->m);
    s.jocRenderMode = impl_->jocDiag->renderMode;
    s.jocRenderSummary = impl_->jocDiag->summary;
    s.jocRenderLog = impl_->jocDiag->log;
    s.jocCachePath = impl_->jocDiag->cachePath;
    s.jocOpenjocExe = impl_->jocDiag->openjocExe;
    s.jocFfmpegExe = impl_->jocDiag->ffmpegExe;
    s.jocFromCache = impl_->jocDiag->fromCache;
    s.jocSanitized = impl_->jocDiag->sanitized;
    s.jocRealtime = impl_->jocDiag->realtime;
    s.jocSkippedAccessUnits = impl_->jocDiag->skippedAccessUnits;
  }
  s.renderChNames = impl_->renderChNames;
  s.isaLayout = impl_->isaLayout;
  s.isaChNames = impl_->isaChNames;
  s.deviceChNames = impl_->deviceChNames;
  s.renderToIsa = impl_->renderToIsa;
  s.isaToDevice = impl_->isaToDevice;
  s.downmixEnabled = impl_->downmixEnabled;
  s.downmixAvailable = true;
  s.downmixRoutes.clear();
  {
    const std::vector<std::string> defNames = defaultDownmixChannelNames();
    const std::vector<std::string>& dnames = impl_->renderChNames.empty() ? defNames : impl_->renderChNames;
    s.downmixRoutes.reserve(dnames.size());
    for (const auto& nm : dnames) {
      const DownmixCfg cfg = impl_->downmixCfgLocked(nm);
      StereoDownmixRowSnapshot row;
      row.channel = nm;
      row.target = cfg.target;
      row.attenuationDb = cfg.attenuationDb;
      s.downmixRoutes.push_back(std::move(row));
    }
  }
  if (impl_->out) {
    s.latencyFrames = impl_->out->latencyFrames();
    const ic::OutputConfig oc = impl_->out->config();
    if (oc.sampleRate > 0) s.deviceSampleRate = oc.sampleRate;
    if (oc.channels > 0) s.deviceChannels = oc.channels;
  }
  s.downmixAvailable = !(s.deviceChannels > 0 && s.deviceChannels < 2);
  if (se) {
    s.playing = se->state() == ic::SessionState::Playing;
    s.stateText = ic::toString(se->state());
    s.posSec = static_cast<double>(se->positionUs()) / 1e6;
    const ic::SessionStats st = se->stats();
    s.underrunFrames = st.framesUnderrun;
    s.jocPreparing = se->decoderPreparing();
    if (s.jocPreparing) {
      s.jocPreparingStatus = se->decoderPreparingStatus();
      s.stateText = "PREPARING";
    } else if (s.jocMode == "openjoc" || s.jocMode == "lpjoc") {
      s.jocError = se->decoderError();
      if (!s.jocError.empty()) {
        s.stateText = "ERROR";
        if (s.error.empty()) s.error = s.jocError;
      }
    }
  } else {
    s.stateText = "IDLE";
  }
  if (impl_->calibrator) {
    const lp::LoopbackCalibrationResult lr = impl_->calibrator->result();
    s.loopbackRunning = (lr.state == lp::LoopbackCalibrationResult::State::Running);
    s.loopbackDone = (lr.state == lp::LoopbackCalibrationResult::State::Done);
    s.loopbackFailed = (lr.state == lp::LoopbackCalibrationResult::State::Failed);
    s.loopbackDelayMs = lr.delayMs;
    s.loopbackCorrelation = lr.correlation;
    s.loopbackInputSampleRate = lr.inputSampleRate;
    s.loopbackInputName = lr.inputName;
    s.loopbackMessage = lr.error;
  }
  return s;
}

std::vector<lp::InputDeviceInfo> PlayerEngine::inputDevices() {
  return lp::LoopbackCalibrator::listInputDevices();
}

bool PlayerEngine::startLoopbackCalibration(const std::string& inputDeviceName, std::string* error) {
  if (!impl_ || !impl_->calibrator) {
    if (error) *error = "回环校准模块不可用";
    return false;
  }
  return impl_->calibrator->start(inputDeviceName, error);
}

void PlayerEngine::cancelLoopbackCalibration() {
  if (impl_ && impl_->calibrator) impl_->calibrator->cancel();
}

void PlayerEngine::resetLoopbackCalibration() {
  if (impl_ && impl_->calibrator) impl_->calibrator->reset();
}