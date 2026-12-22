#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include <unordered_map>

// Luminous Player 设计 token（唯一真源 Docs/mastergo-design-pack/mastergo/tokens.json，v1.2 黑金）
namespace lp::theme {

// JUCE 的 String(const char*) 按 ASCII 解释；含中文的 UTF-8 字面量统一走 fromUTF8
inline juce::String U8(const char* utf8) { return juce::String::fromUTF8(utf8); }

inline juce::Colour hex(uint32_t rgb, float alpha = 1.0f) {
  return juce::Colour(static_cast<juce::uint8>((rgb >> 16) & 0xFF), static_cast<juce::uint8>((rgb >> 8) & 0xFF),
                      static_cast<juce::uint8>(rgb & 0xFF))
      .withAlpha(alpha);
}

// 背景
inline const juce::Colour bgDeep = hex(0x050403);
inline const juce::Colour bgBase = hex(0x0A0806);
inline const juce::Colour bgPanel = hex(0x141110);
inline const juce::Colour bgElevated = hex(0x1C1714);
inline const juce::Colour bgInset = hex(0x070605);
// 文字
inline const juce::Colour textPrimary = hex(0xF3EDE3);
inline const juce::Colour textSecondary = hex(0xC6B8A6);
inline const juce::Colour textMuted = hex(0x8A7D6E);
inline const juce::Colour textGold = hex(0xE8C88F);
// 金 / 铜
inline const juce::Colour gold1 = hex(0xF5D9A6);
inline const juce::Colour gold2 = hex(0xD9A25A);
inline const juce::Colour gold3 = hex(0xA9743A);
inline const juce::Colour gold4 = hex(0x6B4A24);
inline const juce::Colour copper = hex(0xB4703C);
// 线
inline const juce::Colour hairline = hex(0x33291F);
inline const juce::Colour hairline2 = hex(0x241D16);
// 数据色
inline const juce::Colour cool = hex(0x6FB7C9);
inline const juce::Colour sage = hex(0x8FA98A);
inline const juce::Colour plum = hex(0x9B7FA6);
inline const juce::Colour rose = hex(0xC08A86);
inline const juce::Colour danger = hex(0xC9563F);

// 通道配色：L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr（7.1.4）
inline juce::Colour channelColour(int ch) {
  switch (ch) {
    case 0: return gold2;
    case 1: return copper;
    case 2: return gold1;
    case 3: return gold4;
    case 4:
    case 5: return cool;
    case 6:
    case 7: return sage;
    case 8:
    case 9: return plum;
    case 10:
    case 11: return rose;
    default: return textMuted;
  }
}

// 字阶：42/32/26/20/17/15/13/11/10/9；中文标题宋体，正文无衬线，数值等宽
// 可读性下限：面向中老年发烧友，界面最小字号不低于 12 px（正文/标签/数值），标题 13 px。
inline constexpr float kMinReadableBodyPx = 13.0f;
inline constexpr float kMinReadableTitlePx = 14.0f;
inline constexpr float kUiFontBoost = 1.06f; // 整体轻微放大，优先保证 1080p/1440 宽度下可读
inline float readablePx(float size, float minimum) { return juce::jmax(size * kUiFontBoost, minimum); }
inline juce::Font serif(float size, float kerning = 0.08f) {
  size = readablePx(size, kMinReadableTitlePx);
  // 字体对象缓存：paintVizAnalysisOverlay 等 30~60 Hz 软件绘制路径每帧会创建上百个同规格字体，
  // 每次走 FontOptions 构造 + getTypefaceName() 查询字体库非常昂贵；按 (size, kerning) 缓存后复用。
  static thread_local std::unordered_map<int, juce::Font> cache;
  const int key = static_cast<int>(size * 100.0f) * 100000 + static_cast<int>(kerning * 10000.0f);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  static const juce::String family = [] {
#if JUCE_MAC
    // macOS 原生中文字体：宋体标题（Songti SC）与黑体正文（PingFang SC）随系统内置，
    // 避免未安装思源字体系列时回退到无衬线导致标题/正文层次丢失。
    return juce::String("Songti SC");
#else
    juce::Font f(juce::FontOptions("Source Han Serif SC", readablePx(14.0f, 14.0f), juce::Font::plain));
    if (!f.getTypefaceName().containsIgnoreCase("Source Han") && !f.getTypefaceName().containsIgnoreCase("Noto"))
      return juce::String("Noto Serif CJK SC");
    return juce::String("Source Han Serif SC");
#endif
  }();
  juce::Font f(juce::FontOptions(family, size, juce::Font::plain));
  f = f.withExtraKerningFactor(kerning);
  cache.emplace(key, f);
  return f;
}
inline juce::Font sans(float size, float kerning = 0.0f) {
  size = readablePx(size, kMinReadableBodyPx);
  static thread_local std::unordered_map<int, juce::Font> cache;
  const int key = static_cast<int>(size * 100.0f) * 100000 + static_cast<int>(kerning * 10000.0f);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  static const juce::String family = [] {
#if JUCE_MAC
    return juce::String("PingFang SC");
#else
    juce::Font f(juce::FontOptions("Source Han Sans SC", readablePx(14.0f, 14.0f), juce::Font::plain));
    if (!f.getTypefaceName().containsIgnoreCase("Source Han") && !f.getTypefaceName().containsIgnoreCase("Noto"))
      return juce::String("Noto Sans CJK SC");
    return juce::String("Source Han Sans SC");
#endif
  }();
  juce::Font f(juce::FontOptions(family, size, juce::Font::plain));
  f = f.withExtraKerningFactor(kerning);
  cache.emplace(key, f);
  return f;
}
inline juce::Font mono(float size, float kerning = 0.0f) {
  size = readablePx(size, kMinReadableBodyPx);
  static thread_local std::unordered_map<int, juce::Font> cache;
  const int key = static_cast<int>(size * 100.0f) * 100000 + static_cast<int>(kerning * 10000.0f);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  static const juce::String family = [] {
#if JUCE_MAC
    return juce::String("Menlo");
#else
    juce::Font f(juce::FontOptions("JetBrains Mono", readablePx(14.0f, 14.0f), juce::Font::plain));
    if (!f.getTypefaceName().containsIgnoreCase("JetBrains"))
      return juce::String(juce::Font::getDefaultMonospacedFontName());
    return juce::String("JetBrains Mono");
#endif
  }();
  juce::Font f(juce::FontOptions(family, size, juce::Font::plain));
  f = f.withExtraKerningFactor(kerning);
  cache.emplace(key, f);
  return f;
}

// 黄金垂直渐变面板 + 1px 金铜描边 + 顶部高光
inline void fillPanel(juce::Graphics& g, juce::Rectangle<float> r, float radius = 14.0f, float borderAlpha = 0.7f) {
  juce::ColourGradient grad(hex(0x1A1512), r.getX(), r.getY(), hex(0x100D0B), r.getX(), r.getBottom(), false);
  g.setGradientFill(grad);
  g.fillRoundedRectangle(r, radius);
  g.setColour(gold3.withAlpha(borderAlpha));
  g.drawRoundedRectangle(r.reduced(0.5f), radius, 1.0f);
  g.setColour(gold1.withAlpha(0.10f));
  g.drawLine(r.getX() + radius, r.getY() + 1.0f, r.getRight() - radius, r.getY() + 1.0f, 1.0f);
}

} // namespace lp::theme