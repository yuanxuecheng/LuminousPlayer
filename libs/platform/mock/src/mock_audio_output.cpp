#include "lp/mock_audio_output.h"

#include <algorithm>
#include <chrono>

namespace lp {

MockAudioOutput::MockAudioOutput() : MockAudioOutput(Options{}) {}

MockAudioOutput::MockAudioOutput(Options opts) : realtime_(opts.realtime) {
  devices_ = std::move(opts.devices);
  if (devices_.empty()) {
    ic::AudioDeviceInfo d;
    d.uid = "mock-usb-12ch";
    d.name = "Mock USB 12ch";
    d.maxOutputChannels = 12;
    d.maxInputChannels = 0;
    d.nominalSampleRate = 48000.0;
    d.isDefault = true;
    devices_.push_back(d);
  }
  cfg_.bufferFrames = opts.bufferFrames > 0 ? opts.bufferFrames : 512;
}

MockAudioOutput::~MockAudioOutput() {
  stop();
  close();
}

bool MockAudioOutput::open(const ic::OutputConfig& cfg) {
  if (running_.load()) return false;
  cfg_ = cfg;
  if (cfg_.channels <= 0) cfg_.channels = devices_.empty() ? 12 : devices_.front().maxOutputChannels;
  if (cfg_.channels <= 0 || cfg_.channels > 32) return false;
  if (cfg_.sampleRate <= 0) cfg_.sampleRate = 48000;
  if (cfg_.bufferFrames <= 0) cfg_.bufferFrames = 512;
  buffers_.assign(static_cast<size_t>(cfg_.channels), std::vector<float>(static_cast<size_t>(cfg_.bufferFrames), 0.0f));
  ptrs_.assign(static_cast<size_t>(cfg_.channels), nullptr);
  opened_.store(true);
  return true;
}

bool MockAudioOutput::start(ic::RenderCallback cb) {
  if (!opened_.load() || running_.load()) return false;
  cb_ = std::move(cb);
  framesRendered_.store(0);
  running_.store(true);
  thread_ = std::thread([this] { threadLoop(); });
  return true;
}

void MockAudioOutput::stop() {
  running_.store(false);
  if (thread_.joinable()) thread_.join();
}

void MockAudioOutput::close() {
  stop();
  cb_ = nullptr;
  opened_.store(false);
}

void MockAudioOutput::setSink(Sink sink) {
  std::lock_guard<std::mutex> g(sinkMutex_);
  sink_ = std::move(sink);
}

void MockAudioOutput::pumpOnce(int frames) {
  if (!cb_ || frames <= 0) return;
  if (frames > cfg_.bufferFrames) frames = cfg_.bufferFrames;
  for (int c = 0; c < cfg_.channels; ++c) {
    std::fill(buffers_[static_cast<size_t>(c)].begin(), buffers_[static_cast<size_t>(c)].begin() + frames, 0.0f);
    ptrs_[static_cast<size_t>(c)] = buffers_[static_cast<size_t>(c)].data();
  }
  cb_(ptrs_.data(), cfg_.channels, frames);
  Sink sink;
  {
    std::lock_guard<std::mutex> g(sinkMutex_);
    sink = sink_;
  }
  if (sink) sink(ptrs_.data(), cfg_.channels, frames);
  framesRendered_.fetch_add(frames, std::memory_order_relaxed);
}

void MockAudioOutput::threadLoop() {
  const int block = cfg_.bufferFrames;
  const double blockSec = static_cast<double>(block) / static_cast<double>(cfg_.sampleRate);
  auto next = std::chrono::steady_clock::now();
  while (running_.load(std::memory_order_acquire)) {
    pumpOnce(block);
    if (realtime_) {
      next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(blockSec));
      const auto now = std::chrono::steady_clock::now();
      if (next > now) {
        std::this_thread::sleep_until(next);
      } else if (now - next > std::chrono::milliseconds(200)) {
        next = now; // 长时间阻塞后重新对齐，避免追赶风暴
      }
    } else {
      std::this_thread::yield();
    }
  }
}

} // namespace lp