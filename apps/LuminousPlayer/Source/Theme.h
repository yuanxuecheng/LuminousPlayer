#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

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
  juce::FontOptions opts("Source Han Serif SC", size, juce::Font::plain);
  // 部分系统以 Noto Serif CJK SC 名称注册
  juce::Font f(opts);
  if (!f.getTypefaceName().containsIgnoreCase("Source Han") && !f.getTypefaceName().containsIgnoreCase("Noto"))
    f = juce::Font(juce::FontOptions("Noto Serif CJK SC", size, juce::Font::plain));
  return f.withExtraKerningFactor(kerning);
}
inline juce::Font sans(float size, float kerning = 0.0f) {
  size = readablePx(size, kMinReadableBodyPx);
  juce::Font f(juce::FontOptions("Source Han Sans SC", size, juce::Font::plain));
  if (!f.getTypefaceName().containsIgnoreCase("Source Han") && !f.getTypefaceName().containsIgnoreCase("Noto"))
    f = juce::Font(juce::FontOptions("Noto Sans CJK SC", size, juce::Font::plain));
  return f.withExtraKerningFactor(kerning);
}
inline juce::Font mono(float size, float kerning = 0.0f) {
  size = readablePx(size, kMinReadableBodyPx);
  juce::Font f(juce::FontOptions("JetBrains Mono", size, juce::Font::plain));
  if (!f.getTypefaceName().containsIgnoreCase("JetBrains"))
    f = juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), size, juce::Font::plain));
  return f.withExtraKerningFactor(kerning);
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