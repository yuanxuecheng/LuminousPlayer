#include "ic/layout.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace ic {
namespace {
std::string upper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return s;
}

Speaker mk(const char* name, float az, float el, bool lfe = false) {
  Speaker s;
  s.name = name;
  s.azimuthDeg = az;
  s.elevationDeg = el;
  s.isLfe = lfe;
  return s;
}

constexpr float kPi = 3.14159265358979323846f;
inline float rad(float deg) { return deg * kPi / 180.0f; }
} // namespace

int LayoutTarget::indexOf(const std::string& speakerName) const noexcept {
  const std::string key = upper(speakerName);
  for (size_t i = 0; i < speakers.size(); ++i) {
    if (upper(speakers[i].name) == key) return static_cast<int>(i);
  }
  return -1;
}

void LayoutTarget::direction(const Speaker& s, float out[3]) noexcept {
  const float az = rad(s.azimuthDeg);
  const float el = rad(s.elevationDeg);
  const float ce = std::cos(el);
  out[0] = std::sin(az) * ce; // 右
  out[1] = std::cos(az) * ce; // 前
  out[2] = std::sin(el);      // 上
}

const std::vector<std::string>& builtinLayoutNames() {
  static const std::vector<std::string> names = {"2.0", "5.1", "7.1", "5.1.4", "7.1.4", "9.1.6"};
  return names;
}

LayoutTarget makeBuiltinLayout(const std::string& presetName) {
  LayoutTarget t;
  t.name = presetName;

  const Speaker L = mk("L", -30.0f, 0.0f);
  const Speaker R = mk("R", 30.0f, 0.0f);
  const Speaker C = mk("C", 0.0f, 0.0f);
  const Speaker LFE = mk("LFE", 0.0f, -30.0f, true);
  const Speaker Ls = mk("Ls", -90.0f, 0.0f);
  const Speaker Rs = mk("Rs", 90.0f, 0.0f);
  const Speaker Lb = mk("Lb", -135.0f, 0.0f);
  const Speaker Rb = mk("Rb", 135.0f, 0.0f);
  const Speaker Ltf = mk("Ltf", -45.0f, 45.0f);
  const Speaker Rtf = mk("Rtf", 45.0f, 45.0f);
  const Speaker Ltr = mk("Ltr", -135.0f, 45.0f);
  const Speaker Rtr = mk("Rtr", 135.0f, 45.0f);
  const Speaker Lw = mk("Lw", -60.0f, 0.0f);
  const Speaker Rw = mk("Rw", 60.0f, 0.0f);
  const Speaker Ltm = mk("Ltm", -90.0f, 60.0f);
  const Speaker Rtm = mk("Rtm", 90.0f, 60.0f);

  if (presetName == "2.0") {
    t.speakers = {L, R};
  } else if (presetName == "5.1") {
    t.speakers = {L, R, C, LFE, Ls, Rs};
  } else if (presetName == "7.1") {
    t.speakers = {L, R, C, LFE, Ls, Rs, Lb, Rb};
  } else if (presetName == "5.1.4") {
    t.speakers = {L, R, C, LFE, Ls, Rs, Ltf, Rtf, Ltr, Rtr};
  } else if (presetName == "7.1.4") {
    t.speakers = {L, R, C, LFE, Ls, Rs, Lb, Rb, Ltf, Rtf, Ltr, Rtr};
  } else if (presetName == "9.1.6") {
    t.speakers = {L, R, C, LFE, Lw, Rw, Ls, Rs, Lb, Rb, Ltf, Rtf, Ltm, Rtm, Ltr, Rtr};
  } else {
    t.name.clear();
  }
  return t;
}

} // namespace ic