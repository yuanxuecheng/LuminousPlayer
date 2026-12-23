#include "Fonts.h"

#include <cstring>
#include <mutex>
#include <vector>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lp::fonts {
namespace {

constexpr const char* kSansFile = "SourceHanSansSC-Regular.otf";
constexpr const char* kSerifFile = "SourceHanSerifSC-Medium.otf";
constexpr const char* kMonoFile = "JetBrainsMono-Regular.ttf";
constexpr int kSansResource = 101;
constexpr int kSerifResource = 102;
constexpr int kMonoResource = 103;

struct FontStore {
  juce::File directory;
  juce::MemoryBlock sansData;
  juce::MemoryBlock serifData;
  juce::MemoryBlock monoData;
  juce::Typeface::Ptr sansFace;
  juce::Typeface::Ptr serifFace;
  juce::Typeface::Ptr monoFace;
  bool loaded = false;
};

FontStore& store() {
  static FontStore s;
  return s;
}

juce::File findFontDirectory() {
  const auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
  std::vector<juce::File> candidates;
#if JUCE_MAC
  candidates.push_back(exeDir.getParentDirectory().getChildFile("Resources").getChildFile("fonts"));
#endif
  candidates.push_back(exeDir.getChildFile("fonts"));
  for (const auto& dir : candidates) {
    if (dir.getChildFile(kSansFile).existsAsFile() && dir.getChildFile(kSerifFile).existsAsFile() &&
        dir.getChildFile(kMonoFile).existsAsFile())
      return dir;
  }
  return candidates.front();
}

#if JUCE_WINDOWS
bool loadEmbeddedResource(int resourceId, juce::MemoryBlock& data) {
  const auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(resourceId), MAKEINTRESOURCEW(10)); // RT_RCDATA = 10
  if (res == nullptr) return false;
  const DWORD size = SizeofResource(nullptr, res);
  const auto handle = LoadResource(nullptr, res);
  const void* ptr = handle != nullptr ? LockResource(handle) : nullptr;
  if (ptr == nullptr || size == 0) return false;
  data.setSize(size);
  std::memcpy(data.getData(), ptr, size);
  return true;
}
#endif

juce::Typeface::Ptr loadFace(const juce::File& dir, const char* fileName, int resourceId, juce::MemoryBlock& data) {
#if JUCE_WINDOWS
  if (loadEmbeddedResource(resourceId, data)) {
    if (auto face = juce::Typeface::createSystemTypefaceFor(data.getData(), data.getSize())) return face;
    juce::Logger::writeToLog("Fonts: failed to create typeface from embedded resource");
  }
#endif
  const auto file = dir.getChildFile(fileName);
  if (!file.existsAsFile()) {
    juce::Logger::writeToLog("Fonts: missing bundled font " + file.getFullPathName());
    return {};
  }
  if (!file.loadFileAsData(data) || data.getSize() == 0) {
    juce::Logger::writeToLog("Fonts: failed to read bundled font " + file.getFullPathName());
    return {};
  }
  auto face = juce::Typeface::createSystemTypefaceFor(data.getData(), data.getSize());
  if (face == nullptr) {
    juce::Logger::writeToLog("Fonts: failed to create typeface from " + file.getFullPathName());
  }
  return face;
}

} // namespace

juce::File resourceDirectory() {
  initialise();
  return store().directory;
}

void initialise() {
  static std::once_flag once;
  std::call_once(once, [] {
    auto& s = store();
    s.directory = findFontDirectory();
    s.sansFace = loadFace(s.directory, kSansFile, kSansResource, s.sansData);
    s.serifFace = loadFace(s.directory, kSerifFile, kSerifResource, s.serifData);
    s.monoFace = loadFace(s.directory, kMonoFile, kMonoResource, s.monoData);
    s.loaded = true;
    juce::Logger::writeToLog("Fonts: bundled directory = " + s.directory.getFullPathName() +
                             " sans=" + juce::String(s.sansFace != nullptr ? "ok" : "fallback") +
                             " serif=" + juce::String(s.serifFace != nullptr ? "ok" : "fallback") +
                             " mono=" + juce::String(s.monoFace != nullptr ? "ok" : "fallback"));
  });
}

juce::Typeface::Ptr sans() {
  initialise();
  return store().sansFace;
}

juce::Typeface::Ptr serif() {
  initialise();
  return store().serifFace;
}

juce::Typeface::Ptr mono() {
  initialise();
  return store().monoFace;
}

} // namespace lp::fonts