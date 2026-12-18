// 布局与三层通道映射测试（PRD §6.7 / §11.2：8 种布局 × 6 种设备布局 = 48 组合）
#include "ic/channel_map.h"
#include "ic/layout.h"
#include "mini_test.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace ic;

namespace {

LayoutTarget reversed714() {
  LayoutTarget t = makeBuiltinLayout("7.1.4");
  t.name = "7.1.4-reordered";
  std::reverse(t.speakers.begin(), t.speakers.end());
  return t;
}

// 自定义布局：缺 C 与 Lb，多出 Lw / Rw（用于验证 -1 丢弃与新增通道）
LayoutTarget customPartial() {
  LayoutTarget t;
  t.name = "custom-partial";
  for (const auto& s : makeBuiltinLayout("7.1.4").speakers) {
    if (s.name == "C" || s.name == "Lb") continue;
    t.speakers.push_back(s);
  }
  t.speakers.push_back(Speaker{"Lw", -60.0f, 0.0f, 1.0f, false});
  t.speakers.push_back(Speaker{"Rw", 60.0f, 0.0f, 1.0f, false});
  return t;
}

std::vector<LayoutTarget> eightRenderLayouts() {
  std::vector<LayoutTarget> v;
  for (const auto& n : builtinLayoutNames()) v.push_back(makeBuiltinLayout(n));
  v.push_back(reversed714());
  v.push_back(customPartial());
  return v;
}

std::vector<LayoutTarget> sixDeviceLayouts() {
  std::vector<LayoutTarget> v;
  for (const auto& n : builtinLayoutNames()) v.push_back(makeBuiltinLayout(n));
  return v;
}

} // namespace

TEST_CASE("layout / 内置布局通道数与名称") {
  CHECK(builtinLayoutNames().size() == 6);
  CHECK_EQ(makeBuiltinLayout("2.0").channelCount(), 2);
  CHECK_EQ(makeBuiltinLayout("5.1").channelCount(), 6);
  CHECK_EQ(makeBuiltinLayout("7.1").channelCount(), 8);
  CHECK_EQ(makeBuiltinLayout("5.1.4").channelCount(), 10);
  CHECK_EQ(makeBuiltinLayout("7.1.4").channelCount(), 12);
  CHECK_EQ(makeBuiltinLayout("9.1.6").channelCount(), 16);
  CHECK(makeBuiltinLayout("不存在").empty());
  CHECK_EQ(makeBuiltinLayout("7.1.4").name, std::string("7.1.4"));
}

TEST_CASE("layout / 坐标约定与方向向量") {
  const LayoutTarget t = makeBuiltinLayout("7.1.4");
  CHECK_EQ(t.indexOf("L"), 0);
  CHECK_EQ(t.indexOf("R"), 1);
  CHECK_EQ(t.indexOf("C"), 2);
  CHECK_EQ(t.indexOf("LFE"), 3);
  CHECK_EQ(t.indexOf("Ls"), 4);
  CHECK_EQ(t.indexOf("Rs"), 5);
  CHECK_EQ(t.indexOf("Lb"), 6);
  CHECK_EQ(t.indexOf("Rb"), 7);
  CHECK_EQ(t.indexOf("Ltf"), 8);
  CHECK_EQ(t.indexOf("Rtf"), 9);
  CHECK_EQ(t.indexOf("Ltr"), 10);
  CHECK_EQ(t.indexOf("Rtr"), 11);
  CHECK_EQ(t.indexOf("ltr"), 10); // 大小写不敏感
  CHECK_EQ(t.indexOf("NOPE"), -1);
  CHECK(t.speakers[3].isLfe);

  float d[3];
  LayoutTarget::direction(Speaker{"C", 0, 0}, d);
  CHECK_NEAR(d[0], 0.0, 1e-6);
  CHECK_NEAR(d[1], 1.0, 1e-6);
  CHECK_NEAR(d[2], 0.0, 1e-6);

  LayoutTarget::direction(Speaker{"R", 90, 0}, d);
  CHECK_NEAR(d[0], 1.0, 1e-6);
  CHECK_NEAR(d[1], 0.0, 1e-6);

  LayoutTarget::direction(Speaker{"Top", 0, 90}, d);
  CHECK_NEAR(d[2], 1.0, 1e-6);

  // 左前上 45°/45°：水平分量 0.5√2，z = 0.5√2
  LayoutTarget::direction(Speaker{"Tfl", -45, 45}, d);
  CHECK_NEAR(d[0], -0.5, 1e-6);
  CHECK_NEAR(d[1], 0.5, 1e-6);
  CHECK_NEAR(d[2], 0.70710678, 1e-6);
}

TEST_CASE("layout / 8 种渲染布局 × 6 种设备布局 = 48 组合映射") {
  const auto renders = eightRenderLayouts();
  const auto devices = sixDeviceLayouts();
  CHECK_EQ(renders.size(), size_t(8));
  CHECK_EQ(devices.size(), size_t(6));
  int combos = 0;
  for (const auto& r : renders) {
    for (const auto& d : devices) {
      ++combos;
      // ISA 布局 = 渲染布局（分析侧与渲染侧同构）；Map A 必须是恒等
      const ChannelMap m = buildChannelMap(r, r, d);
      REQUIRE(m.renderToIsa.size() == r.speakers.size());
      for (size_t i = 0; i < m.renderToIsa.size(); ++i)
        CHECK_EQ(m.renderToIsa[i], static_cast<int>(i));

      // render → device 必须与按名字查表一致
      const auto r2d = m.renderToDevice();
      REQUIRE(r2d.size() == r.speakers.size());
      for (size_t i = 0; i < r.speakers.size(); ++i)
        CHECK_EQ(r2d[i], d.indexOf(r.speakers[i].name));

      // device → render 反查：每个设备通道落点正确
      const auto d2r = m.deviceToRender();
      REQUIRE(d2r.size() == d.speakers.size());
      for (size_t j = 0; j < d.speakers.size(); ++j) {
        int expect = -1;
        for (size_t i = r.speakers.size(); i-- > 0;) {
          if (r.speakers[i].name == d.speakers[j].name) {
            expect = static_cast<int>(i);
            break; // 与 deviceToRender 的"先到先得"规则一致：取最小下标
          }
        }
        CHECK_EQ(d2r[j], expect);
      }

      // 相同布局：恒等置换且全通道落位
      if (r.name == d.name) {
        CHECK(m.isIdentityPermutation());
        CHECK(m.allRenderChannelsRouted());
      }
    }
  }
  CHECK_EQ(combos, 48);
}

TEST_CASE("channelmap / 缺失通道 → -1；新增通道 → 无落点") {
  const LayoutTarget r = customPartial();
  const LayoutTarget d = makeBuiltinLayout("7.1.4");
  const ChannelMap m = buildChannelMap(r, r, d);
  // 自定义布局缺 C / Lb：设备侧 C 与 Lb 无信号
  const auto d2r = m.deviceToRender();
  CHECK_EQ(d2r[static_cast<size_t>(d.indexOf("C"))], -1);
  CHECK_EQ(d2r[static_cast<size_t>(d.indexOf("Lb"))], -1);
  // Lw / Rw 在设备上不存在 → 渲染侧 -1（丢弃）
  CHECK_EQ(m.renderToDevice()[static_cast<size_t>(r.indexOf("Lw"))], -1);
  CHECK_EQ(m.renderToDevice()[static_cast<size_t>(r.indexOf("Rw"))], -1);
  CHECK(!m.allRenderChannelsRouted());
}

TEST_CASE("channelmap / 反序布局仍按名字对齐") {
  const LayoutTarget r = reversed714();
  const LayoutTarget d = makeBuiltinLayout("7.1.4");
  const ChannelMap m = buildChannelMap(r, r, d);
  const auto r2d = m.renderToDevice();
  for (size_t i = 0; i < r.speakers.size(); ++i) CHECK_EQ(r2d[i], d.indexOf(r.speakers[i].name));
  CHECK(!m.isIdentityPermutation());
  CHECK(m.allRenderChannelsRouted());
}

TEST_CASE("channelmap / 三通道三层链路合成") {
  // render 7.1.4 → isa 5.1 → device 7.1：L/R 落位，顶部与后环绕被丢弃
  const LayoutTarget render = makeBuiltinLayout("7.1.4");
  const LayoutTarget isa = makeBuiltinLayout("5.1");
  const LayoutTarget device = makeBuiltinLayout("7.1");
  const ChannelMap m = buildChannelMap(render, isa, device);
  const auto r2d = m.renderToDevice();
  CHECK_EQ(r2d[static_cast<size_t>(render.indexOf("L"))], device.indexOf("L"));
  CHECK_EQ(r2d[static_cast<size_t>(render.indexOf("Rs"))], device.indexOf("Rs"));
  CHECK_EQ(r2d[static_cast<size_t>(render.indexOf("Lb"))], -1);
  CHECK_EQ(r2d[static_cast<size_t>(render.indexOf("Rtf"))], -1);
}