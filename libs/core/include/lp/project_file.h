#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lp {

// PRD §6.11：Luminous Player 工程文件（.lumenproj）模型与校验。
// 纯 C++（只依赖 lp-core），GUI / CLI / 单测共用。
inline constexpr const char* kProjectSchema = "lumen.project/1";
inline constexpr const char* kProjectExtension = ".lumenproj";

// ---- XXH64（PRD §6.11 media.hash = "xxh64:..."，无第三方依赖）----
uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0);
// "xxh64:<16 位小写十六进制>"
std::string formatXxh64(uint64_t hash);
bool xxh64File(const std::string& utf8Path, uint64_t& outHash, std::string* error = nullptr);

struct ProjectSpeaker {
  std::string name;
  double az = 0.0;
  double el = 0.0;
};

struct ProjectMarker {
  double t = 0.0;
  std::string note;
};

struct Project {
  std::string schema = kProjectSchema;
  std::string name;
  // media
  std::string mediaPath;
  std::string mediaHash; // "xxh64:..." 或空
  double mediaDurationSec = 0.0;
  // engine
  std::string engineMode = "auto"; // auto / immersive / system
  std::string engineResolved;      // A / B / 空
  // targetLayout
  std::string targetLayoutPreset = "7.1.4";
  std::vector<ProjectSpeaker> speakers;
  // device
  std::string deviceUid;
  std::string deviceName;
  int deviceChannels = 0;
  int deviceSampleRate = 0;
  // channelMap
  std::vector<int> mapRender;
  std::vector<int> mapIsa;
  std::vector<int> mapDevice;
  // analysis
  int analysisWindowMs = 400;
  int analysisHopMs = 10;
  std::string loudnessProfile = "itu-1770-4";
  // viz
  std::array<double, 6> camera{0.0, 0.0, 3.0, 0.0, 0.0, 0.0};
  std::string theme = "amber";
  // markers
  std::vector<ProjectMarker> markers;
  // calibration
  double engineBLatencyMs = 0.0;
  double userTrimMs = 0.0;
  double loopbackDelayMs = -1.0; // M16/M17 声学回环实测延迟（-1 = 未校准）
  double loopbackCorrelation = 0.0;
  std::string loopbackInput;
};

std::string projectToJson(const Project& project, bool pretty = true);
bool projectFromJson(const std::string& text, Project& out, std::string* error = nullptr);
bool saveProjectFile(const std::string& utf8Path, const Project& project, std::string* error = nullptr);
bool loadProjectFile(const std::string& utf8Path, Project& out, std::string* error = nullptr);

enum class ProjectMediaState {
  Match,   // hash 一致
  Changed, // 文件存在但 hash 不一致 → 提示“文件已变更，映射可能失效”
  Missing, // 文件不存在
  NoHash,  // 工程未记录 hash
};
ProjectMediaState checkProjectMedia(const Project& project, std::string* actualHash = nullptr);

} // namespace lp