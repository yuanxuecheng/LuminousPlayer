# Luminous 可视化内核（core 分析 + render 体积渲染）
# 来源：原 Luminous 项目（D:\My Documents\My development\Luminous，commit f69eff1），
# 原样迁入，仅做 JUCE 8 兼容（GlBackend::describeGlContext 不再用 JUCE 9 的 getVersion）。
# 详见同目录 NOTICE.md。

set(LUMINOUS_VIZ_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

# 原有 core（零 JUCE 依赖）
add_library(luminous_core STATIC
    core/src/Version.cpp
    core/src/SpeakerLayout.cpp
    core/src/Fft.cpp
    core/src/AudioAnalyzer.cpp
)
target_include_directories(luminous_core PUBLIC core/include)
target_compile_features(luminous_core PUBLIC cxx_std_20)

# Shader 以二进制资源内嵌，文件名 → 符号：volume.frag → luminous_shaders::volume_frag
juce_add_binary_data(LuminousShaders
    HEADER_NAME "LuminousShaders.h"
    NAMESPACE luminous_shaders
    SOURCES
        render/shaders/fullscreen.vert
        render/shaders/volume.frag
        render/shaders/tonemap.frag
        render/shaders/strings.vert
        render/shaders/strings.frag
        render/shaders/aurora.vert
        render/shaders/aurora.frag
)

add_library(luminous_render STATIC
    render/src/GlBackend.cpp
    render/src/GlProgram.cpp
    render/src/VolumeRenderer.cpp
)
target_include_directories(luminous_render PUBLIC render/src)
target_compile_features(luminous_render PUBLIC cxx_std_20)

# 开发期 shader 热重载：指向迁入后的 shaders 目录（可用 LUMINOUS_SHADER_DIR 覆盖）
target_compile_definitions(luminous_render PRIVATE
    LUMINOUS_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/render/shaders"
)

target_link_libraries(luminous_render
    PUBLIC
        luminous_core
        juce::juce_opengl
        juce::juce_gui_basics
        juce::juce_graphics
    PRIVATE
        LuminousShaders
)