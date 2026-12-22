cmake_minimum_required(VERSION 3.24)
project(lpjoc LANGUAGES CXX)

# lp-joc：自研 E-AC-3 JOC 内核（纯 C++20 静态库，无 JUCE 依赖）。
# 可单独构建：cmake -S libs/lpjoc -B build-lpjoc -G "Visual Studio 18 2026" -A x64

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(LPJOC_IS_TOP_LEVEL ON)
else()
  set(LPJOC_IS_TOP_LEVEL OFF)
endif()

option(LPJOC_BUILD_TESTS "Build lpjoc standalone unit tests (lpjoc_tests)" ${LPJOC_IS_TOP_LEVEL})
option(LPJOC_BUILD_IC_ADAPTER "Build optional ic::IDecoder adapter target lpjoc_ic" OFF)

# 源文件用 GLOB(CONFIGURE_DEPENDS)：三条子线并行落地各自的 .cpp 时可独立编译/增量编译。
file(GLOB LPJOC_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER LPJOC_SOURCES EXCLUDE REGEX "lp_joc_ic_decoder\\.cpp$")

add_library(lpjoc STATIC ${LPJOC_SOURCES})
target_include_directories(lpjoc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(lpjoc PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(lpjoc PRIVATE /utf-8 /W3)
else()
  target_compile_options(lpjoc PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# 可选：ic::IDecoder 适配器（仅头文件依赖 libs/immersive-core/include，不链接 ic 库）。
if(LPJOC_BUILD_IC_ADAPTER)
  set(LPJOC_IC_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/../immersive-core/include")
  add_library(lpjoc_ic STATIC src/lp_joc_ic_decoder.cpp)
  target_include_directories(lpjoc_ic PUBLIC "${LPJOC_IC_INCLUDE}")
  target_link_libraries(lpjoc_ic PUBLIC lpjoc)
  target_compile_features(lpjoc_ic PUBLIC cxx_std_20)
  if(MSVC)
    target_compile_options(lpjoc_ic PRIVATE /utf-8 /W3)
  endif()

  # 适配器自测（独立可执行目标 lpjoc_ic_tests；源文件放在 tests_ic/，不并入 tests/ 的 lpjoc_tests）。
  add_executable(lpjoc_ic_tests tests_ic/test_ic_adapter.cpp)
  target_link_libraries(lpjoc_ic_tests PRIVATE lpjoc_ic)
  target_include_directories(lpjoc_ic_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_compile_definitions(lpjoc_ic_tests PRIVATE
    LPJOC_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    LPJOC_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  target_compile_features(lpjoc_ic_tests PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(lpjoc_ic_tests PRIVATE /utf-8 /W3)
    target_compile_definitions(lpjoc_ic_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  add_test(NAME lpjoc_ic_tests COMMAND lpjoc_ic_tests)
endif()

if(LPJOC_BUILD_TESTS)
  enable_testing()
  file(GLOB LPJOC_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
  add_executable(lpjoc_tests ${LPJOC_TEST_SOURCES})
  target_link_libraries(lpjoc_tests PRIVATE lpjoc)
  target_include_directories(lpjoc_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_compile_definitions(lpjoc_tests PRIVATE
    LPJOC_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    LPJOC_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
  target_compile_features(lpjoc_tests PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(lpjoc_tests PRIVATE /utf-8 /W3)
    target_compile_definitions(lpjoc_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  add_test(NAME lpjoc_tests COMMAND lpjoc_tests)
endif()