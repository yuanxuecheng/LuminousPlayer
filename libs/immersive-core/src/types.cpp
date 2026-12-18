#include "ic/types.h"

#include <algorithm>
#include <cctype>

namespace ic {
namespace {
std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
} // namespace

const char* toString(Container v) noexcept {
  switch (v) {
    case Container::Mp4: return "MP4";
    case Container::Mov: return "MOV";
    case Container::Mkv: return "MKV";
    case Container::Wav: return "WAV";
    case Container::Adm: return "ADM";
    case Container::Unknown: break;
  }
  return "UNKNOWN";
}

const char* toString(TrackType v) noexcept {
  switch (v) {
    case TrackType::Audio: return "audio";
    case TrackType::Video: return "video";
    case TrackType::Subtitle: return "subtitle";
    case TrackType::Unknown: break;
  }
  return "unknown";
}

const char* toString(Codec v) noexcept {
  switch (v) {
    case Codec::Eac3: return "EAC3";
    case Codec::Ac3: return "AC3";
    case Codec::TrueHd: return "TRUEHD";
    case Codec::Aac: return "AAC";
    case Codec::Pcm: return "PCM";
    case Codec::Flac: return "FLAC";
    case Codec::Opus: return "OPUS";
    case Codec::Vorbis: return "VORBIS";
    case Codec::Hevc: return "HEVC";
    case Codec::H264: return "H264";
    case Codec::Av1: return "AV1";
    case Codec::Vp9: return "VP9";
    case Codec::Mpeg2: return "MPEG2";
    case Codec::Unknown: break;
  }
  return "UNKNOWN";
}

const char* toString(ProbeConfidence v) noexcept {
  switch (v) {
    case ProbeConfidence::High: return "HIGH";
    case ProbeConfidence::Medium: return "MEDIUM";
    case ProbeConfidence::Low: break;
  }
  return "LOW";
}

const char* toString(EngineId v) noexcept {
  switch (v) {
    case EngineId::A: return "A";
    case EngineId::B: return "B";
    case EngineId::None: break;
  }
  return "NONE";
}

const char* toString(EnginePreference v) noexcept {
  switch (v) {
    case EnginePreference::Immersive: return "A";
    case EnginePreference::System: return "B";
    case EnginePreference::Auto: break;
  }
  return "AUTO";
}

const char* toString(MatchLevel v) noexcept {
  switch (v) {
    case MatchLevel::Yes: return "YES";
    case MatchLevel::Maybe: return "MAYBE";
    case MatchLevel::No: break;
  }
  return "NO";
}

const char* toString(SessionState v) noexcept {
  switch (v) {
    case SessionState::Idle: return "IDLE";
    case SessionState::Opening: return "OPENING";
    case SessionState::Ready: return "READY";
    case SessionState::Playing: return "PLAYING";
    case SessionState::Paused: return "PAUSED";
    case SessionState::Ended: return "ENDED";
    case SessionState::Error: return "ERROR";
  }
  return "IDLE";
}

Container containerFromName(const std::string& name) noexcept {
  const std::string s = lower(name);
  if (s == "mp4" || s == "m4v" || s == "m4a") return Container::Mp4;
  if (s == "mov" || s == "qt") return Container::Mov;
  if (s == "mkv" || s == "mk3d" || s == "webm") return Container::Mkv;
  if (s == "wav" || s == "wave") return Container::Wav;
  if (s == "adm" || s == "bw64") return Container::Adm;
  return Container::Unknown;
}

Codec codecFromName(const std::string& name) noexcept {
  const std::string s = lower(name);
  if (s == "eac3" || s == "e-ac-3") return Codec::Eac3;
  if (s == "ac3" || s == "ac-3") return Codec::Ac3;
  if (s == "truehd" || s == "mlp") return Codec::TrueHd;
  if (s == "aac") return Codec::Aac;
  if (s.rfind("pcm_", 0) == 0 || s == "pcm") return Codec::Pcm;
  if (s == "flac") return Codec::Flac;
  if (s == "opus") return Codec::Opus;
  if (s == "vorbis") return Codec::Vorbis;
  if (s == "hevc" || s == "h265") return Codec::Hevc;
  if (s == "h264" || s == "avc") return Codec::H264;
  if (s == "av1") return Codec::Av1;
  if (s == "vp9") return Codec::Vp9;
  if (s == "mpeg2video") return Codec::Mpeg2;
  return Codec::Unknown;
}

} // namespace ic