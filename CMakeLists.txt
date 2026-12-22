cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  # Apple Silicon (arm64) macOS 13+；Intel 构建可在命令行覆盖 -DCMAKE_OSX_ARCHITECTURES=x86_64。
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version" FORCE)
endif()

project(LuminousPlayer VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(LP_BUILD_TESTS "Build unit tests" ON)
option(LP_BUILD_CLI "Build lp-cli" ON)
option(LP_BUILD_GUI "Build JUCE desktop app (requires libs/third_party/JUCE)" OFF)

# ---- JUCE OpenGL 性能补丁（LuminousPlayer 本地修改，JUCE 目录被 .gitignore 排除，不随主仓库提交）----
# 修复 Windows 下非重绘 GL 子窗每次 SwapBuffers 后重复 setVisible(true)→InvalidateRect→WM_PAINT→
# triggerRepaint 的 60 Hz 自激循环（旧 Intel 驱动下 lp-gl 线程恒占约 60% 单核，播放/暂停都一样）。
# 补丁在 configure 阶段幂等应用；若 JUCE 头已含 hasShownWindow 标记则跳过。
set(LP_JUCE_GL_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/libs/third_party/JUCE/modules/juce_opengl/native/juce_OpenGL_windows.h")
if(WIN32 AND EXISTS "${LP_JUCE_GL_HEADER}")
  file(READ "${LP_JUCE_GL_HEADER}" _lp_juce_gl_src)
  if(NOT _lp_juce_gl_src MATCHES "hasShownWindow")
    find_package(Git QUIET)
    if(NOT GIT_FOUND)
      message(FATAL_ERROR "LuminousPlayer needs git to apply apps/LuminousPlayer/patches/juce_OpenGL_windows_show_once.patch")
    endif()
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}/libs/third_party/JUCE" apply --whitespace=nowarn
              "${CMAKE_CURRENT_SOURCE_DIR}/apps/LuminousPlayer/patches/juce_OpenGL_windows_show_once.patch"
      RESULT_VARIABLE _lp_juce_patch_rc ERROR_VARIABLE _lp_juce_patch_err)
    if(NOT _lp_juce_patch_rc EQUAL 0)
      message(FATAL_ERROR "Failed to apply JUCE OpenGL performance patch: ${_lp_juce_patch_err}")
    endif()
    message(STATUS "Applied LuminousPlayer JUCE OpenGL performance patch (show GL child window once)")
  endif()
endif()

if(MSVC)
  add_compile_options(/utf-8)
endif()

# 将 OpenJOC C ABI 运行库（openjoc_capi.dll 等）复制到可执行文件同目录；
# 变量由 libs/media/ffmpeg/CMakeLists.txt 在发现动态库时写入缓存。
function(lp_deploy_openjoc_runtime target_name)
  # macOS 运行时由 apps/LuminousPlayer/CMakeLists.txt 放入 .app/Contents/Frameworks（或可执行文件旁），
  # 并配合 @executable_path rpath，避免在 bundle 内错误拷贝到 Contents/MacOS 之外的层级。
  if(APPLE)
    return()
  endif()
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
# 自研 LP-JOC 内核（静态库）：播放器 JOC 后端用于逐声道独立渲染，消除 OpenJOC 兼容渲染器串扰。
add_subdirectory(libs/lpjoc)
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