# -----------------------------------------------------------------------------
# ImmersiveCore · 可独立编译的解码渲染内核（PRD §16）
# 边界判据：本目录不得出现 #include <juce_*> / NSView / 任何 UI 概念。
# 独立构建：cmake -S libs/immersive-core -B build/ic && cmake --build build/ic && ctest --test-dir build/ic
# -----------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.28)
project(ImmersiveCore VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IC_WITH_JOC "Enable built-in LP-JOC renderer availability in decision matrix" OFF)
option(IC_WITH_ANALYSIS "Enable metering/DSP (ISA analyzer)" ON)
option(IC_BUILD_TESTS "Build ImmersiveCore self tests" ON)

find_package(Threads REQUIRED)

set(IC_SOURCES
  src/types.cpp
  src/layout.cpp
  src/channel_map.cpp
  src/decision.cpp
  src/event.cpp
  src/session.cpp
)

set(IC_ANALYSIS_SOURCES
  src/analysis/k_weighting.cpp
  src/analysis/true_peak.cpp
  src/analysis/analyzer.cpp
)

if(IC_WITH_ANALYSIS)
  list(APPEND IC_SOURCES ${IC_ANALYSIS_SOURCES})
endif()

add_library(immersive-core STATIC ${IC_SOURCES})
add_library(ImmersiveCore::immersive-core ALIAS immersive-core)

target_include_directories(immersive-core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
target_include_directories(immersive-core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(immersive-core PUBLIC cxx_std_20)
target_link_libraries(immersive-core PUBLIC Threads::Threads)

if(IC_WITH_JOC)
  target_compile_definitions(immersive-core PUBLIC IC_WITH_JOC=1)
else()
  target_compile_definitions(immersive-core PUBLIC IC_WITH_JOC=0)
endif()
if(IC_WITH_ANALYSIS)
  target_compile_definitions(immersive-core PUBLIC IC_WITH_ANALYSIS=1)
else()
  target_compile_definitions(immersive-core PUBLIC IC_WITH_ANALYSIS=0)
endif()

if(MSVC)
  target_compile_options(immersive-core PRIVATE /utf-8 /W4 /permissive-)
  if(LP_STRICT_WARNINGS)
    target_compile_options(immersive-core PRIVATE /WX)
  endif()
else()
  target_compile_options(immersive-core PRIVATE -Wall -Wextra -Wpedantic)
  if(LP_STRICT_WARNINGS)
    target_compile_options(immersive-core PRIVATE -Werror)
  endif()
endif()

# ---- 自测（不依赖外部测试框架；可用 ctest 单独跑）----
if(IC_BUILD_TESTS)
  enable_testing()
  add_executable(ic_selftest
    tests/ic_selftest.cpp
    tests/test_decision.cpp
    tests/test_layout_channelmap.cpp
    tests/test_analysis.cpp
    tests/test_session.cpp
  )
  target_link_libraries(ic_selftest PRIVATE immersive-core)
  target_include_directories(ic_selftest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src tests)
  if(MSVC)
    target_compile_options(ic_selftest PRIVATE /utf-8 /W4 /permissive-)
  else()
    target_compile_options(ic_selftest PRIVATE -Wall -Wextra)
  endif()
  add_test(NAME immersive-core.selftest COMMAND ic_selftest)
endif()