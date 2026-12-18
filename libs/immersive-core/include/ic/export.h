#pragma once
// Luminous Player · 对外唯一公开头目录：libs/immersive-core/include/ic/*.h
// 本目录不得出现任何 UI 概念（JUCE / NSView / 窗口 / 主题），见 PRD §16.1。

#if defined(_WIN32) && defined(ICORE_BUILD_SHARED)
#  if defined(ICORE_EXPORTS)
#    define ICORE_API __declspec(dllexport)
#  else
#    define ICORE_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && defined(ICORE_BUILD_SHARED)
#  define ICORE_API __attribute__((visibility("default")))
#else
#  define ICORE_API
#endif

#define ICORE_VERSION_MAJOR 1
#define ICORE_VERSION_MINOR 0
#define ICORE_VERSION_PATCH 0
#define ICORE_VERSION_STRING "1.0.0"

// 编译开关默认值（由 CMake 覆盖为 0/1）
#ifndef IC_WITH_OPENJOC
#  define IC_WITH_OPENJOC 0
#endif
#ifndef IC_WITH_ANALYSIS
#  define IC_WITH_ANALYSIS 1
#endif