#pragma once
// ============================================================================
// Luminous/Render/GlProgram.h — 最小 GLSL 程序封装（不依赖 juce::OpenGLContext）
//
// 为什么不用 juce::OpenGLShaderProgram：它的构造函数要求一个 juce::OpenGLContext&，
// 而 M7 的嵌入 SDK 运行在宿主自己的 GL 上下文里（没有 JUCE 上下文对象）。
// 这里只用 juce::gl:: 的函数指针，因此同一份渲染器既能跑在 JUCE 上下文中
// （standalone / 插件），也能跑在宿主上下文里（SDK）。
//
// 前提：调用任何方法前，当前线程必须已经有一个已激活的 GL 3.3 core 上下文，
// 且 juce::gl::loadFunctions() / loadExtensions() 已经执行过
// （VolumeRenderer::initialise() 会保证这一点）。
//
// 析构不碰 GL：上下文销毁后删除对象是合法的，资源必须显式 release()。
// ============================================================================

#include <juce_opengl/juce_opengl.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace luminous::render {

class GlProgram {
public:
    GlProgram() = default;
    ~GlProgram() = default;

    /// 编译并链接。失败时 error 里是驱动给出的日志，旧程序保持不变（由调用方决定）。
    bool build(const char* vertexSource, const char* fragmentSource, std::string& error);

    /// 删除 GL 对象。要求当前有 GL 上下文；可重复调用。
    void release();

    bool isValid() const noexcept { return program_ != 0; }
    void use() const;

    // ---- uniform ----
    void set1f(const char* name, float value) const;
    void set1i(const char* name, int value) const;
    void set2f(const char* name, float x, float y) const;
    void set3f(const char* name, float x, float y, float z) const;
    void set3fv(const char* name, int count, const float* values) const;
    void set4fv(const char* name, int count, const float* values) const;
    void set1fv(const char* name, int count, const float* values) const;

private:
    GLint uniform(const char* name) const;

    unsigned int program_ = 0;
    mutable std::vector<std::pair<std::string, GLint>> uniforms_;  ///< 位置缓存
};

} // namespace luminous::render
