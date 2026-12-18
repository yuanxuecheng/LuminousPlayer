#include "PlayerEngine.h"

#include "JuceAudioOutput.h"

#include "ic/layout.h"
#include "ic/session.h"
#include "lp/ffmpeg_cli_decoder.h"
#include "lp/ffprobe_probe.h"
#include "lp/mock_audio_output.h"
#include "lp/mock_signal_decoder.h"

#include <algorithm>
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
  std::unique_ptr<lp::MockAudioOutput> mock; // 无系统音频设备时的兜底
  ic::IAudioOutput* out = nullptr;
  lp::NullCapture capture;
  std::unique_ptr<ic::Session> session;
  std::vector<std::string> renderNames;

  mutable std::mutex m;
  std::array<float, kSlots> rms{};
  std::array<float, kSlots> peak{};
  float lufs = -std::numeric_limits<float>::infinity();
  float diff = 0.0f;
  bool ended = false;
  std::string err;
  std::string hint;
  std::string trackName, containerText, codecText, engineText, deviceName, renderLayout, deviceLayout;
  double durationSec = 0.0;
  int renderChannels = 0, deviceChannels = 0, deviceSampleRate = 0;
  bool demo = false;
  bool allRouted = true;

  Impl() {
    juce = std::make_unique<lp::JuceAudioOutput>();
    if (!juce->devices().empty()) {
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
    ended = false;
    err.clear();
    hint.clear();
    renderNames.clear();
  }

  void attachCallbacks(ic::Session* s) {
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
    renderLayout = cm.renderLayout.name;
    renderChannels = cm.renderLayout.channelCount();
    deviceLayout = devLayout.name;
    deviceChannels = devLayout.channelCount();
    deviceSampleRate = 0;
    if (out) {
      const ic::OutputConfig oc = out->config();
      if (oc.sampleRate > 0) deviceSampleRate = oc.sampleRate;
      const auto devs = out->devices();
      if (!devs.empty()) {
        deviceName = devs[0].name;
        if (deviceSampleRate <= 0) deviceSampleRate = static_cast<int>(devs[0].nominalSampleRate + 0.5);
      }
    }
    if (deviceSampleRate <= 0) deviceSampleRate = 48000;
    durationSec = info.durationSec;
    containerText = ic::toString(info.container);
    codecText = at ? std::string(ic::toString(at->codec)) + " · " + at->layoutName + " · " +
                        std::to_string(at->sampleRate / 1000) + " kHz"
                   : std::string("-");
    engineText = ic::toString(s->activeEngine());
    allRouted = cm.allRenderChannelsRouted();
    if (!allRouted) {
      char buf[200];
      std::snprintf(buf, sizeof buf, "设备 %s（%d ch）仅覆盖部分声道：渲染布局 %s（%d ch）有通道未输出", devLayout.name.c_str(),
                    devLayout.channelCount(), cm.renderLayout.name.c_str(), cm.renderLayout.channelCount());
      hint = buf;
    }
  }
};

PlayerEngine::PlayerEngine() : impl_(std::make_unique<Impl>()) {}
PlayerEngine::~PlayerEngine() { close(); }

bool PlayerEngine::openFile(const std::string& utf8Path, std::string* error) {
  close();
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

  ic::OpenOptions opts;
  opts.path = utf8Path;
  opts.target = ic::makeBuiltinLayout("7.1.4");
  opts.preferredSampleRate = at->sampleRate > 0 ? at->sampleRate : 48000;

  auto session = ic::Session::create(opts, impl_->out, &impl_->capture);
  session->setProbe(probePtr);
  session->setDecoder(std::make_unique<lp::FfmpegCliDecoder>());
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
    impl_->demo = false;
    impl_->trackName = baseName(utf8Path);
  }
  impl_->fillMeta(impl_->session.get(), info, at);
  return true;
}

bool PlayerEngine::openDemo(std::string* error) {
  close();
  auto probePtr = std::make_shared<CachedProbe>();
  ic::MediaInfo& info = probePtr->info;
  info.path = "luminous://mock-7.1.4";
  info.container = ic::Container::Mkv;
  info.formatName = "matroska,webm";
  info.formatLongName = "Mock 7.1.4 signal";
  info.durationSec = 180.0;
  info.conf = ic::ProbeConfidence::Medium;
  ic::TrackInfo ti;
  ti.index = 0;
  ti.streamIndex = 0;
  ti.type = ic::TrackType::Audio;
  ti.codec = ic::Codec::Pcm;
  ti.codecName = "pcm_f32le";
  ti.profile = "Mock 12ch signal";
  ti.sampleRate = 48000;
  ti.channels = 12;
  ti.layoutName = "7.1.4";
  ti.durationSec = 180.0;
  ti.isDefault = true;
  info.tracks.push_back(ti);
  const ic::TrackInfo* at = info.firstAudio();

  ic::OpenOptions opts;
  opts.path = info.path;
  opts.target = ic::makeBuiltinLayout("7.1.4");
  opts.preferredSampleRate = 48000;

  auto session = ic::Session::create(opts, impl_->out, &impl_->capture);
  session->setProbe(probePtr);
  // 演示音：每通道正弦 500+250·c Hz，峰值 0.06（避免刺耳）
  session->setDecoder(std::make_unique<lp::MockSignalDecoder>(ic::makeBuiltinLayout("7.1.4"), 48000, 180.0, 0.06f));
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
    impl_->demo = true;
    impl_->trackName = "Luminous Demo · 7.1.4";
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

void PlayerEngine::seekFraction(double f) {
  if (!impl_->session) return;
  f = std::clamp(f, 0.0, 1.0);
  const double durSec = impl_->durationSec;
  if (durSec <= 0.0) return;
  impl_->session->seek(static_cast<int64_t>(f * durSec * 1e6));
}

void PlayerEngine::close() {
  if (!impl_ || !impl_->session) return;
  std::unique_ptr<ic::Session> old = std::move(impl_->session);
  old.reset(); // 停线程/关输出（不持锁，避免与回调互锁）
}

bool PlayerEngine::hasSession() const { return impl_ && impl_->session != nullptr; }

int PlayerEngine::deviceChannels() const {
  if (!impl_ || !impl_->out) return 0;
  const auto d = impl_->out->devices();
  return d.empty() ? 0 : d[0].maxOutputChannels;
}

int PlayerEngine::deviceSampleRate() const {
  if (!impl_ || !impl_->out) return 0;
  const auto d = impl_->out->devices();
  return d.empty() ? 0 : static_cast<int>(d[0].nominalSampleRate + 0.5);
}

std::string PlayerEngine::deviceName() const {
  if (!impl_ || !impl_->out) return {};
  const auto d = impl_->out->devices();
  return d.empty() ? std::string() : d[0].name;
}

PlayerSnapshot PlayerEngine::snapshot() const {
  PlayerSnapshot s;
  if (!impl_) return s;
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
  s.renderLayout = impl_->renderLayout;
  s.renderChannels = impl_->renderChannels;
  s.deviceLayout = impl_->deviceLayout;
  s.deviceChannels = impl_->deviceChannels;
  s.deviceSampleRate = impl_->deviceSampleRate;
  s.engine = impl_->engineText;
  s.deviceName = impl_->deviceName;
  s.ended = impl_->ended;
  s.error = impl_->err;
  s.hint = impl_->hint;
  s.allRouted = impl_->allRouted;
  if (impl_->out) {
    s.latencyFrames = impl_->out->latencyFrames();
    const ic::OutputConfig oc = impl_->out->config();
    if (oc.sampleRate > 0) s.deviceSampleRate = oc.sampleRate;
    if (oc.channels > 0) s.deviceChannels = oc.channels;
  }
  if (se) {
    s.playing = se->state() == ic::SessionState::Playing;
    s.stateText = ic::toString(se->state());
    s.posSec = static_cast<double>(se->positionUs()) / 1e6;
    const ic::SessionStats st = se->stats();
    s.underrunFrames = st.framesUnderrun;
  } else {
    s.stateText = "IDLE";
  }
  return s;
}