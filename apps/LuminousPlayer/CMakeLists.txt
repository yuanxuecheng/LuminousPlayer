cmake_minimum_required(VERSION 3.22)
project(LuminousPlayerApp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../libs/third_party/JUCE
                 ${CMAKE_CURRENT_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
# Luminous 可视化内核（原 Luminous 项目的 core + render，迁入见 libs/luminous-viz/NOTICE.md）
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../libs/luminous-viz
                 ${CMAKE_CURRENT_BINARY_DIR}/luminous-viz)

set(LP_APP_COMMON_SOURCES
  Source/JuceAudioOutput.cpp
  Source/JuceAudioOutput.h
  Source/CalibrationModel.h
  Source/LoopbackCalibrator.cpp
  Source/LoopbackCalibrator.h
  Source/PlayerEngine.cpp
  Source/PlayerEngine.h
  Source/LuminousVizView.cpp
  Source/LuminousVizView.h
  Source/VideoPreview.cpp
  Source/VideoPreview.h
)
set(LP_APP_COMMON_LIBS
  juce::juce_audio_devices
  juce::juce_audio_basics
  juce::juce_events
  juce::juce_core
  juce::juce_graphics
  juce::juce_opengl
  luminous_core
  luminous_render
  lp::core
  lp::media-probe
  lp::media-ffmpeg
  lp::platform-mock
  ImmersiveCore::immersive-core
)
set(LP_APP_COMMON_DEFS
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_STANDALONE_APPLICATION=1
  JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_APPLICATION_NAME_STRING="Luminous Player"
  JUCE_APPLICATION_VERSION_STRING="0.2.0"
)

juce_add_gui_app(LuminousPlayer
  PRODUCT_NAME "Luminous Player"
  COMPANY_NAME "Luminous"
  VERSION 0.2.0
  BUNDLE_ID "com.luminous.player"
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Luminous Player 需要访问音频输入设备以进行声学回环延迟校准。"
  HARDENED_RUNTIME_ENABLED FALSE
)

target_sources(LuminousPlayer PRIVATE
  Source/Main.cpp
  Source/MainComponent.cpp
  Source/MainComponent.h
  Source/DetachedWindows.cpp
  Source/DetachedWindows.h
  Source/Theme.h
  ${LP_APP_COMMON_SOURCES}
)

target_include_directories(LuminousPlayer PRIVATE Source)
target_link_libraries(LuminousPlayer PRIVATE
  juce::juce_gui_basics
  juce::juce_gui_extra
  ${LP_APP_COMMON_LIBS}
)

target_compile_definitions(LuminousPlayer PRIVATE ${LP_APP_COMMON_DEFS})

if(MSVC)
  target_compile_options(LuminousPlayer PRIVATE /utf-8)
endif()
lp_deploy_openjoc_runtime(LuminousPlayer)
if(NOT APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/third_party/_deps/openjoc")
  # 旧 CLI 整段渲染仅作为无 C ABI 构建时的后备；其可执行文件路径由 openjoc_cli_decoder.cpp 自动发现。
endif()

# ---- macOS 打包：OpenJOC 动态库 + 内置 ffmpeg/ffprobe（Finder 启动时 PATH 有限）----
if(APPLE)
  set_target_properties(LuminousPlayer PROPERTIES
    BUILD_RPATH "@executable_path/../Frameworks"
    INSTALL_RPATH "@executable_path/../Frameworks"
  )
  if(LP_OPENJOC_CAPI_RUNTIME AND EXISTS "${LP_OPENJOC_CAPI_RUNTIME}")
    add_custom_command(TARGET LuminousPlayer POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/Frameworks"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LP_OPENJOC_CAPI_RUNTIME}"
              "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/Frameworks/${LP_OPENJOC_CAPI_RUNTIME_NAME}"
      COMMENT "Deploy OpenJOC C ABI dylib into Luminous Player.app/Contents/Frameworks")
  endif()
  if(LP_BUNDLED_TOOLS_DIR AND EXISTS "${LP_BUNDLED_TOOLS_DIR}/ffmpeg")
    add_custom_command(TARGET LuminousPlayer POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LP_BUNDLED_TOOLS_DIR}/ffmpeg"
              "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/MacOS/ffmpeg"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LP_BUNDLED_TOOLS_DIR}/ffprobe"
              "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/MacOS/ffprobe"
      COMMENT "Bundle ffmpeg/ffprobe into Luminous Player.app/Contents/MacOS")
  endif()
endif()

# 无界面音频输出自检程序（真实 JUCE 设备 → Session → ISA 指标）
juce_add_console_app(lp_audio_selftest PRODUCT_NAME "lp-audio-selftest" VERSION 0.2.0)
target_sources(lp_audio_selftest PRIVATE
  Source/AudioSelfTest.cpp
  ${LP_APP_COMMON_SOURCES}
)
target_include_directories(lp_audio_selftest PRIVATE Source)
target_link_libraries(lp_audio_selftest PRIVATE
  juce::juce_gui_basics
  ${LP_APP_COMMON_LIBS}
)
target_compile_definitions(lp_audio_selftest PRIVATE ${LP_APP_COMMON_DEFS})
if(MSVC)
  target_compile_options(lp_audio_selftest PRIVATE /utf-8)
endif()
lp_deploy_openjoc_runtime(lp_audio_selftest)
if(APPLE)
  if(LP_OPENJOC_CAPI_RUNTIME AND EXISTS "${LP_OPENJOC_CAPI_RUNTIME}")
    add_custom_command(TARGET lp_audio_selftest POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${LP_OPENJOC_CAPI_RUNTIME}"
              "$<TARGET_FILE_DIR:lp_audio_selftest>/${LP_OPENJOC_CAPI_RUNTIME_NAME}")
  endif()
  if(LP_BUNDLED_TOOLS_DIR AND EXISTS "${LP_BUNDLED_TOOLS_DIR}/ffmpeg")
    add_custom_command(TARGET lp_audio_selftest POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffmpeg" "$<TARGET_FILE_DIR:lp_audio_selftest>/ffmpeg"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffprobe" "$<TARGET_FILE_DIR:lp_audio_selftest>/ffprobe")
  endif()
endif()

if(WIN32)
  # VideoPreview 的 MJPEG 缓存帧用系统 WIC 解码（windowscodecs + shlwapi 内存流 + COM）。
  target_link_libraries(LuminousPlayer PRIVATE windowscodecs shlwapi ole32)
  target_link_libraries(lp_audio_selftest PRIVATE windowscodecs shlwapi ole32)
endif()