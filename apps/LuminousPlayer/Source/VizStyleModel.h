#pragma once
// M21：可视化风格枚举的纯函数工具（不依赖 JUCE / GL），便于单测与启动参数解析。
// 风格序号与 luminous::render::VizStyle 一致：
//   0 = 体积多球（默认） / 1 = 声波池 / 2 = 金丝声弦 / 3 = 声幕极光

#include <optional>
#include <string_view>

namespace lp::ui {

inline constexpr int kVizStyleCount = 4;

/// 解析 LP_VIZ_STYLE 或 settings.json 里的风格名。支持数字与常见别名；
/// 空白与大小写宽容处理，无法识别返回 std::nullopt（调用方忽略，不覆盖默认）。
inline std::optional<int> parseVizStyleToken(std::string_view token) noexcept {
  std::size_t begin = 0;
  std::size_t end = token.size();
  auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (begin < end && isSpace(token[begin])) ++begin;
  while (end > begin && isSpace(token[end - 1])) --end;
  if (begin == end) return std::nullopt;

  char buf[24]{};
  const std::size_t n = end - begin;
  if (n >= sizeof(buf)) return std::nullopt;
  for (std::size_t i = 0; i < n; ++i) {
    char c = token[begin + i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    buf[i] = c;
  }
  const std::string_view s(buf, n);
  if (s == "0" || s == "volume" || s == "multi" || s == "multiball") return 0;
  if (s == "1" || s == "wavepool" || s == "pool") return 1;
  if (s == "2" || s == "strings" || s == "string") return 2;
  if (s == "3" || s == "aurora" || s == "veil") return 3;
  return std::nullopt;
}

/// 顶栏「视图」按钮 / V 键的四态循环：体积多球 → 声波池 → 金丝声弦 → 声幕极光 → 体积多球。
inline int nextVizStyle(int current) noexcept {
  if (current < 0 || current >= kVizStyleCount) return 0;
  return (current + 1) % kVizStyleCount;
}

} // namespace lp::ui