// M9 单测：.lumenproj 工程文件（XXH64 / 序列化 / 解析校验 / 媒体变更检测）
#include "lp/project_file.h"

#include "mini_test.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::filesystem::path tempPath(const std::string& name) {
  auto p = std::filesystem::temp_directory_path() / ("lp_m9_" + name);
  std::error_code ec;
  std::filesystem::remove(p, ec);
  return p;
}

std::string pathUtf8(const std::filesystem::path& p) {
  const auto u8 = p.u8string();
  return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

lp::Project sampleProject() {
  lp::Project p;
  p.name = "验收-某晚会片段";
  p.mediaPath = "D:/media/sample.mp4";
  p.mediaHash = "xxh64:0123456789abcdef";
  p.mediaDurationSec = 312.4;
  p.engineMode = "immersive";
  p.engineResolved = "A";
  p.targetLayoutPreset = "7.1.4";
  p.speakers = {{"FL", -30.0, 0.0}, {"TFL", -45.0, 45.0}};
  p.deviceUid = "WASAPI/扬声器 (USB Audio)";
  p.deviceName = "扬声器 (USB Audio)";
  p.deviceChannels = 12;
  p.deviceSampleRate = 48000;
  p.mapRender = {0, 1, 2, 3};
  p.mapIsa = {0, 1, 2, 3};
  p.mapDevice = {0, 1, 2, 3};
  p.analysisWindowMs = 400;
  p.analysisHopMs = 10;
  p.loudnessProfile = "itu-1770-4";
  p.camera = {1.0, 2.0, 3.0, 0.5, 0.25, -0.5};
  p.theme = "amber";
  p.markers = {{42.5, "左前上方对象漂移异常"}, {88.0, "第二处标记"}};
  p.engineBLatencyMs = 92.0;
  p.userTrimMs = -3.5;
  p.loopbackDelayMs = 104.12;
  p.loopbackCorrelation = 0.98;
  p.loopbackInput = "CABLE Output (VB-Audio Virtual Cable)";
  return p;
}

} // namespace

TEST_CASE("M9 XXH64：标准测试向量") {
  CHECK(lp::xxh64("", 0) == 0xEF46DB3751D8E999ULL);
  CHECK(lp::xxh64("a", 1) == 0xD24EC4F1A98C6E5BULL);
  CHECK(lp::xxh64("abc", 3) == 0x44BC2CF5AD770999ULL);
  CHECK(lp::formatXxh64(0xEF46DB3751D8E999ULL) == "xxh64:ef46db3751d8e999");
}

TEST_CASE("M9 XXH64 文件哈希：流式与一次性结果一致") {
  const auto path = tempPath("xxh_file.bin");
  std::vector<unsigned char> data(70013);
  for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<unsigned char>((i * 31 + 7) & 0xFF);
  {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  }
  uint64_t h = 0;
  std::string err;
  CHECK(lp::xxh64File(pathUtf8(path), h, &err));
  CHECK(h == lp::xxh64(data.data(), data.size()));
  uint64_t missing = 0;
  CHECK(!lp::xxh64File(pathUtf8(path) + ".missing", missing, &err));
  CHECK(!err.empty());
  std::error_code ec;
  std::filesystem::remove(path, ec);
}

TEST_CASE("M9 工程文件：全字段序列化 → 解析往返一致") {
  const lp::Project in = sampleProject();
  const std::string json = lp::projectToJson(in, true);
  CHECK(json.find("\"schema\": \"lumen.project/1\"") != std::string::npos);
  CHECK(json.find("\"left\"") == std::string::npos);
  lp::Project out;
  std::string err;
  CHECK(lp::projectFromJson(json, out, &err));
  CHECK(out.schema == "lumen.project/1");
  CHECK(out.name == in.name);
  CHECK(out.mediaPath == in.mediaPath);
  CHECK(out.mediaHash == in.mediaHash);
  CHECK(out.mediaDurationSec == in.mediaDurationSec);
  CHECK(out.engineMode == "immersive");
  CHECK(out.engineResolved == "A");
  CHECK(out.targetLayoutPreset == "7.1.4");
  CHECK(out.speakers.size() == 2);
  CHECK(out.speakers[0].name == "FL");
  CHECK(out.speakers[0].az == -30.0);
  CHECK(out.speakers[1].el == 45.0);
  CHECK(out.deviceUid == in.deviceUid);
  CHECK(out.deviceName == in.deviceName);
  CHECK(out.deviceChannels == 12);
  CHECK(out.deviceSampleRate == 48000);
  CHECK(out.mapRender == in.mapRender);
  CHECK(out.mapIsa == in.mapIsa);
  CHECK(out.mapDevice == in.mapDevice);
  CHECK(out.analysisWindowMs == 400);
  CHECK(out.analysisHopMs == 10);
  CHECK(out.loudnessProfile == "itu-1770-4");
  CHECK(out.camera == in.camera);
  CHECK(out.theme == "amber");
  CHECK(out.markers.size() == 2);
  CHECK(out.markers[0].t == 42.5);
  CHECK(out.markers[0].note == "左前上方对象漂移异常");
  CHECK(out.markers[1].t == 88.0);
  CHECK(out.engineBLatencyMs == 92.0);
  CHECK(out.userTrimMs == -3.5);
  CHECK(out.loopbackDelayMs == 104.12);
  CHECK(out.loopbackCorrelation == 0.98);
  CHECK(out.loopbackInput == "CABLE Output (VB-Audio Virtual Cable)");
}

TEST_CASE("M9 工程文件：损坏/缺字段/schema 不符给出明确错误") {
  lp::Project out;
  std::string err;
  CHECK(!lp::projectFromJson("{not json", out, &err));
  CHECK(!err.empty());
  CHECK(!lp::projectFromJson("[]", out, &err));
  CHECK(!lp::projectFromJson("{\"schema\":\"lumen.project/2\",\"media\":{\"path\":\"a.mp4\"}}", out, &err));
  CHECK(err.find("lumen.project/1") != std::string::npos);
  CHECK(!lp::projectFromJson("{\"schema\":\"lumen.project/1\",\"media\":{}}", out, &err));
  CHECK(err.find("media.path") != std::string::npos);
  CHECK(!lp::projectFromJson(
      "{\"schema\":\"lumen.project/1\",\"media\":{\"path\":\"a.mp4\"},\"engine\":{\"mode\":\"turbo\"}}", out, &err));
  CHECK(err.find("engine.mode") != std::string::npos);
  CHECK(!lp::projectFromJson(
      "{\"schema\":\"lumen.project/1\",\"media\":{\"path\":\"a.mp4\"},\"viz\":{\"camera\":[1,2,3]}}", out, &err));
  CHECK(err.find("viz.camera") != std::string::npos);
  CHECK(!lp::projectFromJson(
      "{\"schema\":\"lumen.project/1\",\"media\":{\"path\":\"a.mp4\"},\"markers\":[{\"t\":-1,\"note\":\"x\"}]}", out, &err));
  CHECK(err.find("markers") != std::string::npos);
}

TEST_CASE("M9 工程文件：媒体 hash 一致/已变更/缺失/未记录") {
  const auto media = tempPath("media.bin");
  {
    std::ofstream out(media, std::ios::binary);
    out << "luminous test media bytes 0123456789";
  }
  lp::Project p;
  p.mediaPath = pathUtf8(media);
  CHECK(lp::checkProjectMedia(p) == lp::ProjectMediaState::NoHash);
  uint64_t h = 0;
  CHECK(lp::xxh64File(p.mediaPath, h, nullptr));
  p.mediaHash = lp::formatXxh64(h);
  CHECK(lp::checkProjectMedia(p) == lp::ProjectMediaState::Match);
  {
    std::ofstream out(media, std::ios::binary | std::ios::trunc);
    out << "changed bytes";
  }
  std::string actual;
  CHECK(lp::checkProjectMedia(p, &actual) == lp::ProjectMediaState::Changed);
  CHECK(actual != p.mediaHash);
  std::error_code ec;
  std::filesystem::remove(media, ec);
  CHECK(lp::checkProjectMedia(p) == lp::ProjectMediaState::Missing);
}

TEST_CASE("M9 工程文件：保存后加载可往返，缺失文件报错") {
  const auto path = tempPath("roundtrip.lumenproj");
  lp::Project in = sampleProject();
  in.mediaPath = "D:/中文路径/样片.mp4";
  in.markers = {{1.25, "左前上方对象漂移异常"}};
  std::string err;
  CHECK(lp::saveProjectFile(pathUtf8(path), in, &err));
  CHECK(std::filesystem::exists(path));
  lp::Project out;
  CHECK(lp::loadProjectFile(pathUtf8(path), out, &err));
  CHECK(out.name == in.name);
  CHECK(out.mediaPath == in.mediaPath);
  CHECK(out.markers.size() == 1);
  CHECK(out.markers[0].note == "左前上方对象漂移异常");
  CHECK(out.loopbackDelayMs == 104.12);
  CHECK(out.loopbackCorrelation == 0.98);
  CHECK(out.loopbackInput == "CABLE Output (VB-Audio Virtual Cable)");
  std::error_code ec;
  std::filesystem::remove(path, ec);
  CHECK(!lp::loadProjectFile(pathUtf8(path), out, &err));
  CHECK(!err.empty());
}

TEST_CASE("M17 工程文件：旧版 calibration 缺省回环字段保持未校准") {
  const std::string legacy =
      "{\"schema\":\"lumen.project/1\",\"media\":{\"path\":\"a.mp4\"},"
      "\"calibration\":{\"engineBLatencyMs\":10.7,\"userTrimMs\":0.0}}";
  lp::Project out;
  std::string err;
  CHECK(lp::projectFromJson(legacy, out, &err));
  CHECK(out.engineBLatencyMs == 10.7);
  CHECK(out.loopbackDelayMs == -1.0);
  CHECK(out.loopbackCorrelation == 0.0);
  CHECK(out.loopbackInput.empty());
}