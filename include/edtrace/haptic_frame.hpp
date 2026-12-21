#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace edtrace {
struct MotorLevels {
  using Row = std::array<int,8>;
  static constexpr Row full{100,100,100,100,100,100,100,100};
  std::array<Row,3> activity{full,full,full};
  float gain(int mode, unsigned i) const {
    const int level = mode >= 0 && mode < 3 ? activity[mode][i] :
        std::min(activity[0][i],std::min(activity[1][i],activity[2][i]));
    return level * .01f;
  }
};
struct SeatEffects {
  float engine = 0, boost = 0, weapons = 0, equipment = 0, impacts = 0;
  float srv = 0, turret = 0, landing = 0, hit = 0;
  std::uint64_t hit_start = 0, since = 0;
  float travel = 0, engine_only = 0, shields = 0;
};
struct HapticFrame {
  float low = 0, high = 0, left = 0, right = 0;
};
constexpr unsigned kMotorPulseMs = 1500;
struct MotorPulse {
  unsigned char motor = 0, level = 0, master = 0, hz = 0;
  bool Valid() const { return motor < 8 && level <= 100 && master <= 60 && hz >= 25 && hz <= 80; }
  float SeatGain() const { return master * level * .0001f; }
  HapticFrame Pad(unsigned mask) const {
    const float v = (mask & (1u << motor)) ? level * .01f : 0;
    return {motor==0 ? v : 0, motor==1 ? v : 0, motor==2 ? v : 0, motor==3 ? v : 0};
  }
};
inline float HapticUnit(float value) noexcept {
  return !std::isfinite(value) || value <= 0 ? 0 : value >= 1 ? 1 : value;
}
inline HapticFrame HapticScale(HapticFrame value, float scale) noexcept {
  scale = HapticUnit(scale);
  return {HapticUnit(value.low) * scale, HapticUnit(value.high) * scale,
          HapticUnit(value.left) * scale, HapticUnit(value.right) * scale};
}
inline HapticFrame HapticMaximum(HapticFrame first, HapticFrame second) noexcept {
  const auto maximum = [](float a, float b) { a = HapticUnit(a); b = HapticUnit(b); return a > b ? a : b; };
  return {maximum(first.low, second.low), maximum(first.high, second.high),
          maximum(first.left, second.left), maximum(first.right, second.right)};
}
inline bool HapticNonzero(HapticFrame value) noexcept {
  return HapticUnit(value.low) > 0 || HapticUnit(value.high) > 0 || HapticUnit(value.left) > 0 || HapticUnit(value.right) > 0;
}
// Preserve a trigger-only cue when its corresponding grip channel is silent.
inline float HapticTriggerFallback(float trigger) noexcept {
  return 0.5f * HapticUnit(trigger);
}
}  // namespace edtrace
