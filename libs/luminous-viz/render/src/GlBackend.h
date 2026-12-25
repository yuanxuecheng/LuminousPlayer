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

/// 当前 GL 上下文是否满足体积渲染管线要求（OpenGL >= 3.3 且关键入口已解析）。
/// 旧显卡 / "Microsoft 基本显示适配器"（仅 OpenGL 1.1）下必须返回 false，
/// 避免后续调用未解析的 GL 3.3+ 函数指针导致空指针访问崩溃。
bool glContextSupportsModernPipeline();

/// 用主题背景色清屏。
void clearToTheme();

/// 描述当前 GL 上下文（版本 + 渲染器字符串），用于启动日志与状态栏。
juce::String describeGlContext();

} // namespace luminous::render
