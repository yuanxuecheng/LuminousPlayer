#include "GlBackend.h"
#include "RenderCoreGl.h"

#include <cstdio>

namespace luminous::render {

namespace {
struct GlVersionNumber {
    int major = 0;
    int minor = 0;
};

GlVersionNumber parseGlVersion(const char* text) {
    GlVersionNumber out;
    if (text == nullptr) return out;
    const char* p = text;
    while (*p != 0 && (*p < '0' || *p > '9')) ++p;
    if (*p == 0) return out;
    if (std::sscanf(p, "%d.%d", &out.major, &out.minor) != 2) out.minor = 0;
    return out;
}
} // namespace

bool ensureGlFunctions() {
    // JUCE 的 GL 函数指针是进程级的；只要有任意一个已激活的 GL 上下文，
    // 就能解析出来（SDK 场景下这个上下文属于宿主，而不是 juce::OpenGLContext）。
    juce::gl::loadFunctions();
    juce::gl::loadExtensions();

    using namespace juce::gl;
    if (glGetString == nullptr) return false;
    return glGetString(GL_VERSION) != nullptr;
}

bool glContextSupportsModernPipeline() {
    using namespace juce::gl;
    if (glGetString == nullptr) return false;
    const auto* versionText = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const auto version = parseGlVersion(versionText);
    if (version.major < 3 || (version.major == 3 && version.minor < 3)) return false;

    // 仅靠版本号还不够：极端环境下驱动版本字符串与入口解析可能不一致，
    // 在调用任何现代 GL 函数前确认本渲染器用到的入口都非空。
    if (glCreateShader == nullptr || glShaderSource == nullptr || glCompileShader == nullptr ||
        glGetShaderiv == nullptr || glGetProgramiv == nullptr || glAttachShader == nullptr ||
        glLinkProgram == nullptr || glUseProgram == nullptr || glDeleteShader == nullptr ||
        glDeleteProgram == nullptr || glGetShaderInfoLog == nullptr || glGetProgramInfoLog == nullptr ||
        glGenVertexArrays == nullptr || glBindVertexArray == nullptr || glDeleteVertexArrays == nullptr ||
        glGenFramebuffers == nullptr || glBindFramebuffer == nullptr || glDeleteFramebuffers == nullptr ||
        glFramebufferTexture2D == nullptr || glGenBuffers == nullptr || glBindBuffer == nullptr ||
        glBufferData == nullptr || glDeleteBuffers == nullptr || glGenTextures == nullptr ||
        glBindTexture == nullptr || glTexImage2D == nullptr) {
        return false;
    }
    return true;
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
