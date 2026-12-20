#include "lp/project_file.h"

#include "lp/json.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace lp {
namespace {

constexpr uint64_t kP1 = 11400714785074694791ULL;
constexpr uint64_t kP2 = 14029467366897019727ULL;
constexpr uint64_t kP3 = 1609587929392839161ULL;
constexpr uint64_t kP4 = 9650029242287828579ULL;
constexpr uint64_t kP5 = 2870177450012600261ULL;

inline uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline uint64_t read64(const unsigned char* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
  return v;
}
inline uint32_t read32(const unsigned char* p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (8 * i);
  return v;
}
inline uint64_t round64(uint64_t acc, uint64_t input) {
  acc += input * kP2;
  acc = rotl64(acc, 31);
  acc *= kP1;
  return acc;
}
inline uint64_t mergeRound(uint64_t acc, uint64_t val) {
  val = round64(0, val);
  acc ^= val;
  acc = acc * kP1 + kP4;
  return acc;
}

// 流式 XXH64 状态（与参考实现逐字节一致）
struct Xxh64State {
  uint64_t total = 0;
  uint64_t v1 = 0, v2 = 0, v3 = 0, v4 = 0;
  unsigned char mem[32] = {};
  size_t memSize = 0;
  bool large = false;

  explicit Xxh64State(uint64_t seed = 0) { reset(seed); }
  void reset(uint64_t seed) {
    total = 0;
    memSize = 0;
    large = false;
    v1 = seed + kP1 + kP2;
    v2 = seed + kP2;
    v3 = seed;
    v4 = seed - kP1;
  }
  void stripe(uint64_t& v, const unsigned char* p) { v = round64(v, read64(p)); }
  void update(const void* data, size_t len) {
    const auto* p = static_cast<const unsigned char*>(data);
    total += len;
    if (len == 0) return;
    if (memSize + len < 32) {
      std::memcpy(mem + memSize, p, len);
      memSize += len;
      return;
    }
    // 先拼满 mem 里的 32 字节块
    if (memSize > 0) {
      const size_t fill = 32 - memSize;
      std::memcpy(mem + memSize, p, fill);
      stripe(v1, mem);
      stripe(v2, mem + 8);
      stripe(v3, mem + 16);
      stripe(v4, mem + 24);
      large = true;
      p += fill;
      len -= fill;
      memSize = 0;
    }
    while (len >= 32) {
      stripe(v1, p);
      stripe(v2, p + 8);
      stripe(v3, p + 16);
      stripe(v4, p + 24);
      large = true;
      p += 32;
      len -= 32;
    }
    if (len > 0) {
      std::memcpy(mem, p, len);
      memSize = len;
    }
  }
  uint64_t digest() const {
    uint64_t h = 0;
    if (large) {
      h = rotl64(v1, 1) + rotl64(v2, 7) + rotl64(v3, 12) + rotl64(v4, 18);
      h = mergeRound(h, v1);
      h = mergeRound(h, v2);
      h = mergeRound(h, v3);
      h = mergeRound(h, v4);
    } else {
      h = v3 + kP5; // v3 初始即 seed
    }
    h += total;
    const unsigned char* p = mem;
    size_t len = memSize;
    while (len >= 8) {
      h ^= round64(0, read64(p));
      h = rotl64(h, 27) * kP1 + kP4;
      p += 8;
      len -= 8;
    }
    if (len >= 4) {
      h ^= static_cast<uint64_t>(read32(p)) * kP1;
      h = rotl64(h, 23) * kP2 + kP3;
      p += 4;
      len -= 4;
    }
    while (len > 0) {
      h ^= static_cast<uint64_t>(*p) * kP5;
      h = rotl64(h, 11) * kP1;
      ++p;
      --len;
    }
    h ^= h >> 33;
    h *= kP2;
    h ^= h >> 29;
    h *= kP3;
    h ^= h >> 32;
    return h;
  }
};

void fail(std::string* error, const std::string& msg) {
  if (error) *error = msg;
}

const Json* member(const Json& obj, const std::string& key) {
  if (!obj.isObject()) return nullptr;
  return obj.find(key);
}

std::filesystem::path fsPath(const std::string& utf8) {
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
  return s;
}

} // namespace

uint64_t xxh64(const void* data, size_t len, uint64_t seed) {
  Xxh64State st(seed);
  st.update(data, len);
  return st.digest();
}

std::string formatXxh64(uint64_t hash) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "xxh64:%016llx", static_cast<unsigned long long>(hash));
  return std::string(buf);
}

bool xxh64File(const std::string& utf8Path, uint64_t& outHash, std::string* error) {
  std::error_code ec;
  const std::filesystem::path p = fsPath(utf8Path);
  if (!std::filesystem::is_regular_file(p, ec)) {
    fail(error, "文件不存在或不可读");
    return false;
  }
  std::ifstream in(p, std::ios::binary);
  if (!in) {
    fail(error, "无法打开文件读取哈希");
    return false;
  }
  Xxh64State st(0);
  std::vector<char> buf(64 * 1024);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) st.update(buf.data(), static_cast<size_t>(got));
  }
  if (in.bad()) {
    fail(error, "读取文件失败");
    return false;
  }
  outHash = st.digest();
  return true;
}

std::string projectToJson(const Project& p, bool pretty) {
  Json root = Json::makeObject();
  root["schema"] = Json::makeString(p.schema.empty() ? kProjectSchema : p.schema);
  root["name"] = Json::makeString(p.name);

  Json media = Json::makeObject();
  media["path"] = Json::makeString(p.mediaPath);
  media["hash"] = Json::makeString(p.mediaHash);
  media["durationSec"] = Json::makeNumber(p.mediaDurationSec);
  root["media"] = std::move(media);

  Json engine = Json::makeObject();
  engine["mode"] = Json::makeString(p.engineMode.empty() ? "auto" : p.engineMode);
  engine["resolved"] = Json::makeString(p.engineResolved);
  root["engine"] = std::move(engine);

  Json target = Json::makeObject();
  target["preset"] = Json::makeString(p.targetLayoutPreset.empty() ? "7.1.4" : p.targetLayoutPreset);
  Json speakers = Json::makeArray();
  for (const auto& sp : p.speakers) {
    Json o = Json::makeObject();
    o["name"] = Json::makeString(sp.name);
    o["az"] = Json::makeNumber(sp.az);
    o["el"] = Json::makeNumber(sp.el);
    speakers.push(std::move(o));
  }
  target["speakers"] = std::move(speakers);
  root["targetLayout"] = std::move(target);

  Json device = Json::makeObject();
  device["uid"] = Json::makeString(p.deviceUid);
  device["name"] = Json::makeString(p.deviceName);
  device["channels"] = Json::makeNumber(p.deviceChannels);
  device["sampleRate"] = Json::makeNumber(p.deviceSampleRate);
  root["device"] = std::move(device);

  auto intArray = [](const std::vector<int>& v) {
    Json a = Json::makeArray();
    for (int x : v) a.push(Json::makeNumber(x));
    return a;
  };
  Json cm = Json::makeObject();
  cm["render"] = intArray(p.mapRender);
  cm["isa"] = intArray(p.mapIsa);
  cm["device"] = intArray(p.mapDevice);
  root["channelMap"] = std::move(cm);

  Json analysis = Json::makeObject();
  analysis["windowMs"] = Json::makeNumber(p.analysisWindowMs);
  analysis["hopMs"] = Json::makeNumber(p.analysisHopMs);
  analysis["loudnessProfile"] = Json::makeString(p.loudnessProfile.empty() ? "itu-1770-4" : p.loudnessProfile);
  root["analysis"] = std::move(analysis);

  Json viz = Json::makeObject();
  Json cam = Json::makeArray();
  for (double c : p.camera) cam.push(Json::makeNumber(c));
  viz["camera"] = std::move(cam);
  viz["theme"] = Json::makeString(p.theme.empty() ? "amber" : p.theme);
  root["viz"] = std::move(viz);

  Json markers = Json::makeArray();
  for (const auto& m : p.markers) {
    Json o = Json::makeObject();
    o["t"] = Json::makeNumber(m.t);
    o["note"] = Json::makeString(m.note);
    markers.push(std::move(o));
  }
  root["markers"] = std::move(markers);

  Json cal = Json::makeObject();
  cal["engineBLatencyMs"] = Json::makeNumber(p.engineBLatencyMs);
  cal["userTrimMs"] = Json::makeNumber(p.userTrimMs);
  cal["loopbackDelayMs"] = Json::makeNumber(p.loopbackDelayMs);
  cal["loopbackCorrelation"] = Json::makeNumber(p.loopbackCorrelation);
  cal["loopbackInput"] = Json::makeString(p.loopbackInput);
  root["calibration"] = std::move(cal);

  return root.dump(pretty ? 2 : -1);
}

bool projectFromJson(const std::string& text, Project& out, std::string* error) {
  Json root;
  std::string perr;
  if (!Json::parse(text, root, &perr)) {
    fail(error, "工程文件不是有效的 JSON：" + perr);
    return false;
  }
  if (!root.isObject()) {
    fail(error, "工程文件顶层必须是 JSON 对象");
    return false;
  }
  const Json* schema = member(root, "schema");
  if (!schema || !schema->isString()) {
    fail(error, "工程文件缺少 schema 字段（需要 lumen.project/1）");
    return false;
  }
  if (schema->asString() != kProjectSchema) {
    fail(error, "不支持的工程文件 schema：" + schema->asString() + "（需要 lumen.project/1）");
    return false;
  }
  const Json* media = member(root, "media");
  if (!media || !media->isObject()) {
    fail(error, "工程文件缺少 media 对象");
    return false;
  }
  const Json* mediaPath = member(*media, "path");
  if (!mediaPath || !mediaPath->isString() || mediaPath->asString().empty()) {
    fail(error, "工程文件缺少 media.path（媒体文件路径）");
    return false;
  }

  Project p;
  p.schema = schema->asString();
  if (const Json* v = member(root, "name"); v && v->isString()) p.name = v->asString();
  p.mediaPath = mediaPath->asString();
  if (const Json* v = member(*media, "hash"); v && v->isString()) p.mediaHash = v->asString();
  if (const Json* v = member(*media, "durationSec"); v && v->isNumber()) p.mediaDurationSec = v->asNumber();

  if (const Json* engine = member(root, "engine"); engine && engine->isObject()) {
    if (const Json* v = member(*engine, "mode"); v && v->isString()) p.engineMode = v->asString();
    if (const Json* v = member(*engine, "resolved"); v && v->isString()) p.engineResolved = v->asString();
    if (p.engineMode != "auto" && p.engineMode != "immersive" && p.engineMode != "system") {
      fail(error, "engine.mode 无效：" + p.engineMode + "（应为 auto / immersive / system）");
      return false;
    }
    if (!p.engineResolved.empty() && p.engineResolved != "A" && p.engineResolved != "B") {
      fail(error, "engine.resolved 无效：" + p.engineResolved + "（应为 A 或 B）");
      return false;
    }
  }

  if (const Json* target = member(root, "targetLayout"); target && target->isObject()) {
    if (const Json* v = member(*target, "preset"); v && v->isString() && !v->asString().empty()) {
      p.targetLayoutPreset = v->asString();
    }
    if (const Json* sps = member(*target, "speakers"); sps && sps->isArray()) {
      for (const auto& sv : sps->items()) {
        if (!sv.isObject()) {
          fail(error, "targetLayout.speakers 元素必须是对象");
          return false;
        }
        const Json* nm = member(sv, "name");
        if (!nm || !nm->isString() || nm->asString().empty()) {
          fail(error, "targetLayout.speakers 元素缺少 name");
          return false;
        }
        ProjectSpeaker sp;
        sp.name = nm->asString();
        if (const Json* v = member(sv, "az"); v && v->isNumber()) sp.az = v->asNumber();
        if (const Json* v = member(sv, "el"); v && v->isNumber()) sp.el = v->asNumber();
        p.speakers.push_back(std::move(sp));
      }
    }
  }

  if (const Json* device = member(root, "device"); device && device->isObject()) {
    if (const Json* v = member(*device, "uid"); v && v->isString()) p.deviceUid = v->asString();
    if (const Json* v = member(*device, "name"); v && v->isString()) p.deviceName = v->asString();
    if (const Json* v = member(*device, "channels"); v && v->isNumber()) p.deviceChannels = static_cast<int>(v->asInt());
    if (const Json* v = member(*device, "sampleRate"); v && v->isNumber()) p.deviceSampleRate = static_cast<int>(v->asInt());
  }

  auto readIntArray = [&](const Json* arr, std::vector<int>& dst, const char* label) -> bool {
    if (!arr) return true;
    if (!arr->isArray()) {
      fail(error, std::string("channelMap.") + label + " 必须是数组");
      return false;
    }
    for (const auto& v : arr->items()) {
      if (!v.isNumber()) {
        fail(error, std::string("channelMap.") + label + " 元素必须是数字");
        return false;
      }
      dst.push_back(static_cast<int>(v.asInt()));
    }
    return true;
  };
  if (const Json* cm = member(root, "channelMap"); cm && cm->isObject()) {
    if (!readIntArray(member(*cm, "render"), p.mapRender, "render")) return false;
    if (!readIntArray(member(*cm, "isa"), p.mapIsa, "isa")) return false;
    if (!readIntArray(member(*cm, "device"), p.mapDevice, "device")) return false;
  }

  if (const Json* analysis = member(root, "analysis"); analysis && analysis->isObject()) {
    if (const Json* v = member(*analysis, "windowMs"); v && v->isNumber()) p.analysisWindowMs = static_cast<int>(v->asInt());
    if (const Json* v = member(*analysis, "hopMs"); v && v->isNumber()) p.analysisHopMs = static_cast<int>(v->asInt());
    if (const Json* v = member(*analysis, "loudnessProfile"); v && v->isString()) p.loudnessProfile = v->asString();
    if (p.analysisWindowMs <= 0 || p.analysisHopMs <= 0) {
      fail(error, "analysis.windowMs / analysis.hopMs 必须为正数");
      return false;
    }
  }

  if (const Json* viz = member(root, "viz"); viz && viz->isObject()) {
    if (const Json* cam = member(*viz, "camera")) {
      if (!cam->isArray() || cam->items().size() != 6) {
        fail(error, "viz.camera 必须是 6 个数字的数组");
        return false;
      }
      for (size_t i = 0; i < 6; ++i) {
        if (!cam->items()[i].isNumber()) {
          fail(error, "viz.camera 元素必须是数字");
          return false;
        }
        p.camera[i] = cam->items()[i].asNumber();
      }
    }
    if (const Json* v = member(*viz, "theme"); v && v->isString() && !v->asString().empty()) p.theme = v->asString();
  }

  if (const Json* markers = member(root, "markers")) {
    if (!markers->isArray()) {
      fail(error, "markers 必须是数组");
      return false;
    }
    for (const auto& mv : markers->items()) {
      if (!mv.isObject()) {
        fail(error, "markers 元素必须是对象");
        return false;
      }
      const Json* tv = member(mv, "t");
      if (!tv || !tv->isNumber() || tv->asNumber() < 0.0) {
        fail(error, "markers 元素 t 必须是非负数字");
        return false;
      }
      ProjectMarker m;
      m.t = tv->asNumber();
      if (const Json* nv = member(mv, "note"); nv && nv->isString()) m.note = nv->asString();
      p.markers.push_back(std::move(m));
    }
  }

  if (const Json* cal = member(root, "calibration"); cal && cal->isObject()) {
    if (const Json* v = member(*cal, "engineBLatencyMs"); v && v->isNumber()) p.engineBLatencyMs = v->asNumber();
    if (const Json* v = member(*cal, "userTrimMs"); v && v->isNumber()) p.userTrimMs = v->asNumber();
    if (const Json* v = member(*cal, "loopbackDelayMs"); v && v->isNumber()) {
      const double d = v->asNumber();
      if (d >= -1.0 && d <= 2000.0) p.loopbackDelayMs = d;
    }
    if (const Json* v = member(*cal, "loopbackCorrelation"); v && v->isNumber()) {
      const double c = v->asNumber();
      if (c >= 0.0 && c <= 1.0) p.loopbackCorrelation = c;
    }
    if (const Json* v = member(*cal, "loopbackInput"); v && v->isString()) p.loopbackInput = v->asString();
  }

  out = std::move(p);
  return true;
}

bool saveProjectFile(const std::string& utf8Path, const Project& project, std::string* error) {
  if (utf8Path.empty()) {
    fail(error, "工程文件路径为空");
    return false;
  }
  std::error_code ec;
  const std::filesystem::path p = fsPath(utf8Path);
  if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) {
    fail(error, "无法写入工程文件");
    return false;
  }
  const std::string text = projectToJson(project, true) + "\n";
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!out.good()) {
    fail(error, "写入工程文件失败");
    return false;
  }
  return true;
}

bool loadProjectFile(const std::string& utf8Path, Project& out, std::string* error) {
  std::error_code ec;
  const std::filesystem::path p = fsPath(utf8Path);
  if (!std::filesystem::is_regular_file(p, ec)) {
    fail(error, "工程文件不存在或不可读");
    return false;
  }
  std::ifstream in(p, std::ios::binary);
  if (!in) {
    fail(error, "无法读取工程文件");
    return false;
  }
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return projectFromJson(text, out, error);
}

ProjectMediaState checkProjectMedia(const Project& project, std::string* actualHash) {
  if (actualHash) actualHash->clear();
  if (project.mediaHash.empty()) return ProjectMediaState::NoHash;
  std::error_code ec;
  const std::filesystem::path p = fsPath(project.mediaPath);
  if (!std::filesystem::is_regular_file(p, ec)) return ProjectMediaState::Missing;
  uint64_t h = 0;
  if (!xxh64File(project.mediaPath, h, nullptr)) return ProjectMediaState::Missing;
  const std::string actual = formatXxh64(h);
  if (actualHash) *actualHash = actual;
  if (lower(actual) == lower(project.mediaHash)) return ProjectMediaState::Match;
  // 也接受不带前缀的 16 位十六进制
  std::string want = lower(project.mediaHash);
  if (want.rfind("xxh64:", 0) == 0) want = want.substr(6);
  const std::string got = lower(actual).substr(6);
  return want == got ? ProjectMediaState::Match : ProjectMediaState::Changed;
}

} // namespace lp