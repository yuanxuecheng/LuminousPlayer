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
  JUCE_APPLICATION_VERSION_STRING="0.2.3"
)

# ---- 应用图标：参考 Owlocus 猫头鹰轮廓重绘的暖黑金抽象金色猫头鹰 ----
if(APPLE)
  set(LP_APP_ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/lp_icon_mac_1024.png")
else()
  set(LP_APP_ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icons/lp_icon_win_1024.png")
endif()

juce_add_gui_app(LuminousPlayer
  PRODUCT_NAME "Luminous Player"
  COMPANY_NAME "Luminous"
  VERSION 0.2.3
  BUNDLE_ID "com.luminous.player"
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "Luminous Player 需要访问音频输入设备以进行声学回环延迟校准。"
  HARDENED_RUNTIME_ENABLED FALSE
  ICON_BIG "${LP_APP_ICON_BIG}"
)

# ---- 内置字体：随应用复制，运行时从应用资源目录直接加载（不依赖系统安装）----
set(LP_BUNDLED_FONTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Resources/fonts")
if(APPLE)
  add_custom_command(TARGET LuminousPlayer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/Resources/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${LP_BUNDLED_FONTS_DIR}"
            "$<TARGET_BUNDLE_CONTENT_DIR:LuminousPlayer>/Resources/fonts"
    COMMENT "Bundle bundled fonts into Luminous Player.app/Contents/Resources/fonts")
elseif(WIN32)
  # Windows：同样嵌入 exe 资源（单文件拷贝到新电脑也能一致渲染），同时保留 fonts 目录作为许可文本与文件回退。
  enable_language(RC)
  target_sources(LuminousPlayer PRIVATE Resources/fonts/lp_fonts.rc)
  add_custom_command(TARGET LuminousPlayer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:LuminousPlayer>/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${LP_BUNDLED_FONTS_DIR}" "$<TARGET_FILE_DIR:LuminousPlayer>/fonts"
    COMMENT "Copy bundled fonts next to Luminous Player executable")
  # Windows：把 FFmpeg/FFprobe 及其共享 DLL 一并复制到 exe 目录，用户无需自行安装或配置 PATH。
  if(LP_BUNDLED_TOOLS_DIR AND EXISTS "${LP_BUNDLED_TOOLS_DIR}/ffmpeg.exe")
    add_custom_command(TARGET LuminousPlayer POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffmpeg.exe" "$<TARGET_FILE_DIR:LuminousPlayer>/ffmpeg.exe"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffprobe.exe" "$<TARGET_FILE_DIR:LuminousPlayer>/ffprobe.exe"
      COMMENT "Copy bundled ffmpeg/ffprobe next to Luminous Player executable")
    file(GLOB LP_BUNDLED_WIN_DLLS "${LP_BUNDLED_TOOLS_DIR}/*.dll")
    foreach(lp_dll IN LISTS LP_BUNDLED_WIN_DLLS)
      add_custom_command(TARGET LuminousPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${lp_dll}" "$<TARGET_FILE_DIR:LuminousPlayer>"
        COMMENT "Copy bundled FFmpeg runtime DLL")
    endforeach()
  endif()
endif()

target_sources(LuminousPlayer PRIVATE
  Source/Fonts.cpp
  Source/Fonts.h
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
# ---- macOS 打包：内置 ffmpeg/ffprobe（Finder 启动时 PATH 有限）----
if(APPLE)
  set_target_properties(LuminousPlayer PROPERTIES
    BUILD_RPATH "@executable_path/../Frameworks"
    INSTALL_RPATH "@executable_path/../Frameworks"
  )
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
juce_add_console_app(lp_audio_selftest PRODUCT_NAME "lp-audio-selftest" VERSION 0.2.3)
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
if(APPLE)
  if(LP_BUNDLED_TOOLS_DIR AND EXISTS "${LP_BUNDLED_TOOLS_DIR}/ffmpeg")
    add_custom_command(TARGET lp_audio_selftest POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffmpeg" "$<TARGET_FILE_DIR:lp_audio_selftest>/ffmpeg"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${LP_BUNDLED_TOOLS_DIR}/ffprobe" "$<TARGET_FILE_DIR:lp_audio_selftest>/ffprobe")
  endif()
endif()

if(WIN32)
  # VideoPreview 的 MJPEG 缓存帧用系统 WIC 解码（windowscodecs + shlwapi 内存流 + COM）。
  target_link_libraries(LuminousPlayer PRIVATE windowscodecs shlwapi ole32 opengl32)
  target_link_libraries(lp_audio_selftest PRIVATE windowscodecs shlwapi ole32)
endif()