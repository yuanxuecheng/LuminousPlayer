#include "GlBackend.h"
#include "RenderCoreGl.h"

namespace luminous::render {

bool ensureGlFunctions() {
    // JUCE 的 GL 函数指针是进程级的；只要有任意一个已激活的 GL 上下文，
    // 就能解析出来（SDK 场景下这个上下文属于宿主，而不是 juce::OpenGLContext）。
    juce::gl::loadFunctions();
    juce::gl::loadExtensions();

    using namespace juce::gl;
    return glGetString(GL_VERSION) != nullptr;
}

void clearToTheme() {
    juce::OpenGLHelpers::clear(
        juce::Colour::fromFloatRGBA(Theme::bgR, Theme::bgG, Theme::bgB, 1.0f));
}

juce::String describeGlContext() {
    // JUCE 8 的 OpenGLContext 没有 getVersion()（JUCE 9 才有），
    // 统一直接读当前 GL 上下文的 GL_VERSION 字符串。
    using namespace juce::gl;
    juce::String s;
    if (const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION)))
        s << "OpenGL " << version;
    else
        return "no GL context";

    // 显卡/驱动字符串：远程桌面或驱动降级时能一眼看出是不是软件渲染。
    if (const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER)))
        s << " | " << renderer;
    if (const auto* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR)))
        s << " | " << vendor;

    s << " | " << juce::SystemStats::getOperatingSystemName();
    return s;
}

} // namespace luminous::render
