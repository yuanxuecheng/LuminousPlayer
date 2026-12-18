#pragma once
#include "export.h"
#include "layout.h"

#include <vector>

namespace ic {

// 三层布局显式建模（PRD §6.7）：
//   [渲染布局 renderLayout] --renderToIsa--> [内部分析布局 isaLayout] --isaToDevice--> [设备布局 deviceLayout]
// 映射表 int[N]：-1 表示丢弃/静音。
// 注意（通道顺序陷阱）：禁止隐式重混；匹配只按规范通道名一一对应，不按位置猜。
struct ChannelMap {
  LayoutTarget renderLayout;
  LayoutTarget isaLayout;
  LayoutTarget deviceLayout;
  std::vector<int> renderToIsa;  // size = render.channelCount()
  std::vector<int> isaToDevice;  // size = isa.channelCount()

  // 合成映射：render 通道 i -> device 通道（-1 表示没有落点）
  std::vector<int> renderToDevice() const;
  // 反查：device 通道 j <- render 通道（-1 表示该设备通道无信号）
  std::vector<int> deviceToRender() const;
  bool allRenderChannelsRouted() const noexcept;
  bool isIdentityPermutation() const noexcept;
};

ICORE_API ChannelMap buildChannelMap(const LayoutTarget& render, const LayoutTarget& isa,
                                     const LayoutTarget& device);

} // namespace ic