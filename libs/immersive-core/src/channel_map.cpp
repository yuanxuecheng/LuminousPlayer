#include "ic/channel_map.h"

#include <algorithm>

namespace ic {

std::vector<int> ChannelMap::renderToDevice() const {
  std::vector<int> out(renderLayout.speakers.size(), -1);
  for (size_t r = 0; r < renderToIsa.size() && r < out.size(); ++r) {
    const int isa = renderToIsa[r];
    if (isa < 0 || static_cast<size_t>(isa) >= isaToDevice.size()) continue;
    out[r] = isaToDevice[static_cast<size_t>(isa)];
  }
  return out;
}

std::vector<int> ChannelMap::deviceToRender() const {
  std::vector<int> out(deviceLayout.speakers.size(), -1);
  const auto r2d = renderToDevice();
  for (size_t r = 0; r < r2d.size(); ++r) {
    const int d = r2d[r];
    if (d >= 0 && static_cast<size_t>(d) < out.size() && out[static_cast<size_t>(d)] < 0)
      out[static_cast<size_t>(d)] = static_cast<int>(r);
  }
  return out;
}

bool ChannelMap::allRenderChannelsRouted() const noexcept {
  const auto r2d = renderToDevice();
  if (r2d.size() != renderLayout.speakers.size()) return false;
  for (int v : r2d)
    if (v < 0) return false;
  return true;
}

bool ChannelMap::isIdentityPermutation() const noexcept {
  const auto r2d = renderToDevice();
  if (r2d.size() != deviceLayout.speakers.size()) return false;
  for (size_t i = 0; i < r2d.size(); ++i)
    if (r2d[i] != static_cast<int>(i)) return false;
  return true;
}

ChannelMap buildChannelMap(const LayoutTarget& render, const LayoutTarget& isa,
                           const LayoutTarget& device) {
  ChannelMap m;
  m.renderLayout = render;
  m.isaLayout = isa;
  m.deviceLayout = device;

  m.renderToIsa.assign(render.speakers.size(), -1);
  for (size_t r = 0; r < render.speakers.size(); ++r) {
    m.renderToIsa[r] = isa.indexOf(render.speakers[r].name);
  }

  m.isaToDevice.assign(isa.speakers.size(), -1);
  for (size_t a = 0; a < isa.speakers.size(); ++a) {
    m.isaToDevice[a] = device.indexOf(isa.speakers[a].name);
  }
  return m;
}

} // namespace ic