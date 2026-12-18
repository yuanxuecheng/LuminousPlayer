#pragma once
// ============================================================================
// Luminous/Render/GlBackend.h — 与具体 OpenGL 上下文相关的工具
//
// 只允许本层接触 juce::OpenGLContext / GL 调用。
// ============================================================================

#include <juce_opengl/juce_opengl.h>

namespace luminous::render {

/// 解析 juce::gl:: 的函数指针。要求当前线程已有激活的 GL 上下文。
///
/// JUCE 的壳会在创建 `juce::OpenGLContext` 时自动加载；嵌入 SDK 用的是宿主
/// 上下文，没有这一步，所以渲染器在 initialise() 里主动调用一次。
/// 重复调用是安全的（只是重新查一遍地址）。
bool ensureGlFunctions();

/// 用主题背景色清屏。
void clearToTheme();

/// 描述当前 GL 上下文（版本 + 渲染器字符串），用于启动日志与状态栏。
juce::String describeGlContext();

} // namespace luminous::render
