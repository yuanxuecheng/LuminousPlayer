#pragma once

#include <juce_graphics/juce_graphics.h>

// Luminous Player 内置字体：随应用分发并从应用资源目录直接加载，
// 不依赖用户电脑上是否安装思源黑体/宋体或 JetBrains Mono，保证 Windows / macOS 排版一致。
namespace lp::fonts {

void initialise();

juce::Typeface::Ptr sans();   // 思源黑体 SC Regular（正文/按钮/标签）
juce::Typeface::Ptr serif();  // 思源宋体 SC Medium（标题/品牌字）
juce::Typeface::Ptr mono();   // JetBrains Mono Regular（时间码/数值/日志）

juce::File resourceDirectory();

} // namespace lp::fonts