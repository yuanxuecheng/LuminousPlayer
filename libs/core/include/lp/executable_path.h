#pragma once

// 可执行文件目录与打包内置工具查找（Windows / macOS / Linux）。
// macOS .app 从 Finder 启动时 PATH 不含用户自定义目录，因此 ffmpeg/ffprobe 等
// 外部工具必须优先从可执行文件同目录（Contents/MacOS）查找。

#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace lp {

#if defined(_WIN32)
inline std::string pathToUtf8String(const std::filesystem::path& p) {
  const std::wstring w = p.wstring();
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
#endif

inline std::filesystem::path executableDirectory() {
#if defined(_WIN32)
  std::wstring buf(32768, L'\0');
  const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (n > 0 && n < buf.size()) {
    buf.resize(n);
    return std::filesystem::path(buf).parent_path();
  }
  return {};
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  if (size == 0) return {};
  std::vector<char> buf(static_cast<size_t>(size) + 1u, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
  std::error_code ec;
  std::filesystem::path p = std::filesystem::weakly_canonical(std::filesystem::path(buf.data()), ec);
  if (ec) p = std::filesystem::path(buf.data());
  return p.parent_path();
#elif defined(__linux__)
  std::error_code ec;
  const std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::filesystem::path() : p.parent_path();
#else
  return {};
#endif
}

// 返回可执行文件同目录下 name 的 UTF-8 路径；不存在返回空串。
// Windows 的 OpenGL 兜底子目录 swgl/ 只放主程序副本与 Mesa 库，ffmpeg/ffprobe 及运行 DLL
// 仍在上一级应用目录，因此 exe 位于 swgl/ 时再查一次父目录。
inline std::string findAdjacentExecutable(const std::string& name) {
  if (name.empty()) return {};
  const std::filesystem::path dir = executableDirectory();
  if (dir.empty()) return {};
  auto existsIn = [&](const std::filesystem::path& d, std::filesystem::path& out) {
    std::error_code ec;
    const std::filesystem::path cand = d / name;
    if (!std::filesystem::is_regular_file(cand, ec) || ec) return false;
    out = cand;
    return true;
  };
  std::filesystem::path found;
  if (!existsIn(dir, found) && dir.filename() == "swgl") {
    existsIn(dir.parent_path(), found);
  }
  if (found.empty()) return {};
#if defined(_WIN32)
  return pathToUtf8String(found);
#else
  return found.string();
#endif
}

}  // namespace lp