cmake_minimum_required(VERSION 3.24)
project(LuminousPlayer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(LP_BUILD_TESTS "Build unit tests" ON)
option(LP_BUILD_CLI "Build lp-cli" ON)
option(LP_BUILD_GUI "Build JUCE desktop app (requires libs/third_party/JUCE)" OFF)

if(MSVC)
  add_compile_options(/utf-8)
endif()

# 将 OpenJOC C ABI 运行库（openjoc_capi.dll 等）复制到可执行文件同目录；
# 变量由 libs/media/ffmpeg/CMakeLists.txt 在发现动态库时写入缓存。
function(lp_deploy_openjoc_runtime target_name)
  if(LP_OPENJOC_CAPI_RUNTIME AND EXISTS "${LP_OPENJOC_CAPI_RUNTIME}")
    add_custom_command(TARGET ${target_name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LP_OPENJOC_CAPI_RUNTIME}"
              "$<TARGET_FILE_DIR:${target_name}>/${LP_OPENJOC_CAPI_RUNTIME_NAME}"
      COMMENT "Deploy OpenJOC C ABI runtime beside ${target_name}")
  endif()
endfunction()

# ---- ImmersiveCore（独立内核，见 PRD §16）----
add_subdirectory(libs/immersive-core)

# ---- 应用侧核心 / 媒体 / CLI ----
add_subdirectory(libs/core)
add_subdirectory(libs/platform/mock)
add_subdirectory(libs/media/probe)
add_subdirectory(libs/media/ffmpeg)

if(LP_BUILD_CLI)
  add_subdirectory(apps/lp-cli)
endif()

if(LP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/unit)
endif()

if(LP_BUILD_GUI)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libs/third_party/JUCE/CMakeLists.txt")
    add_subdirectory(apps/LuminousPlayer)
  else()
    message(FATAL_ERROR "LP_BUILD_GUI=ON but libs/third_party/JUCE is missing (see scripts/fetch_juce.ps1)")
  endif()
endif()