#pragma once

#include "edtrace/haptic_frame.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace edtrace {

struct FlightBaseProfile {
  const char* section;
  std::uint16_t vendor, product;
  float limit = 0.10f, low_hz = 0, high_hz = 0;
  constexpr bool matches(unsigned vid, unsigned pid) const {
    return vid == vendor && pid && (!product || product == pid ||
        (vendor == 0x4098 && (pid == 0xb003 || pid == 0xb005)));
  }
};

struct ForceFeedbackConfig {
  // Overall torque cap in [0.0, 1.0] (default 30% for safe wrist/desk torque).
  float strength = 0.30f;
  // Low-frequency rumble sine wave frequency in Hz [8..45].
  float low_hz = 20.0f;
  // High-frequency detail sine wave frequency in Hz [25..100].
  float high_hz = 52.0f;
  FlightBaseProfile bases[6]{{"MozaAB6", 0x346e, 0x1002}, {"MozaAB9", 0x346e, 0x1000},
                             {"VPforceRhino", 0xffff, 0x2055}, {"WinCtrlCyberTaurus", 0x4098, 0xb001},
                             {"BrunnerFFB", 0x25bb, 0}, {"FFBeastJoystick", 0x045b, 0x58f9}};
  bool limit_mix = false;

  void SelectBase(std::uint16_t vendor, std::uint16_t product) noexcept {
    if (!vendor || !product) {
      strength = std::min(strength, 0.10f);
      limit_mix = true;
      return;
    }
    for (const auto& base : bases) {
      if (!base.matches(vendor, product)) continue;
      strength = std::min(strength, base.limit);
      if (base.low_hz > 0) low_hz = base.low_hz;
      if (base.high_hz > 0) high_hz = base.high_hz;
      limit_mix = true;
      break;
    }
  }
};

inline float FfbTestStrength(std::uint16_t vendor, std::uint16_t product) noexcept {
  ForceFeedbackConfig cfg{};
  cfg.SelectBase(vendor, product);
  return std::min(0.25f, cfg.strength);
}

// If no fresh haptic frame arrives within this window, FFB drops to zero so a
// stick or wheel never gets stuck oscillating after an abrupt cutoff.
inline constexpr std::uint64_t kFfbSourceLeaseMs = 150;
// Hardware-enforced finite effect duration (500 ms) refreshed every 250 ms so
// even a stalled or crashed host process lets FFB hardware stop on its own.
inline constexpr std::uint32_t kFfbEffectDurationUs = 500000u;
inline constexpr std::uint64_t kFfbRefreshIntervalMs = 250u;
inline constexpr float kFfbMinLowHz = 8.0f;
inline constexpr float kFfbMaxLowHz = 45.0f;
inline constexpr float kFfbMinHighHz = 25.0f;
inline constexpr float kFfbMaxHighHz = 100.0f;
inline constexpr float kFfbNoiseFloor = 0.005f;

// Mirror of GameInputFeedbackAxes bits so mapping logic stays portable to
// native Linux verification builds without including Windows/GameInput headers.
inline constexpr std::uint32_t kFfbAxisLinearX = 0x01u;
inline constexpr std::uint32_t kFfbAxisLinearY = 0x02u;
inline constexpr std::uint32_t kFfbAxisLinearZ = 0x04u;
inline constexpr std::uint32_t kFfbAxisAngularX = 0x08u;
inline constexpr std::uint32_t kFfbAxisAngularY = 0x10u;
inline constexpr std::uint32_t kFfbAxisAngularZ = 0x20u;
inline constexpr std::uint32_t kFfbAxisNormal = 0x40u;

struct FfbSignal {
  float low_mag = 0.0f;
  float high_mag = 0.0f;
  float low_hz = 20.0f;
  float high_hz = 52.0f;
  float combined_mag = 0.0f;
  float combined_hz = 20.0f;
  bool active = false;
};

struct FfbAxisGain {
  float linear_x = 0.0f;
  float linear_y = 0.0f;
  float linear_z = 0.0f;
  float angular_x = 0.0f;
  float angular_y = 0.0f;
  float angular_z = 0.0f;
  float normal = 0.0f;
};

inline float ClampFfbFrequency(float hz, float lo, float hi, float fallback) noexcept {
  if (!std::isfinite(hz)) return fallback;
  return hz < lo ? lo : (hz > hi ? hi : hz);
}

inline bool FfbSourceFresh(bool known, std::uint64_t now_ms, std::uint64_t written_ms) noexcept {
  return known && now_ms >= written_ms && now_ms - written_ms < kFfbSourceLeaseMs;
}

inline FfbSignal MapHapticFrameToFfb(HapticFrame frame, const ForceFeedbackConfig& config, HapticFrame cue={}) noexcept {
  FfbSignal out{};
  out.low_hz = ClampFfbFrequency(config.low_hz, kFfbMinLowHz, kFfbMaxLowHz, 20.0f);
  out.high_hz = ClampFfbFrequency(config.high_hz, kFfbMinHighHz, kFfbMaxHighHz, 52.0f);
  if (out.high_hz < out.low_hz) out.high_hz = out.low_hz;

  const float scale = HapticUnit(config.strength);
  if (scale <= 0.0f) return out;

  const float eff_low = std::max(HapticUnit(frame.low), HapticTriggerFallback(frame.left));
  const float eff_high = std::max(HapticUnit(frame.high), HapticTriggerFallback(frame.right));
  float low_mag = HapticUnit(eff_low * scale);
  float high_mag = HapticUnit(eff_high * scale);
  if (low_mag < kFfbNoiseFloor && !cue.low && !cue.left) low_mag = 0.0f;
  if (high_mag < kFfbNoiseFloor && !cue.high && !cue.right) high_mag = 0.0f;

  const float mix = config.limit_mix && low_mag + high_mag > scale ? scale / (low_mag + high_mag) : 1.0f;
  out.low_mag = low_mag * mix;
  out.high_mag = high_mag * mix;
  out.combined_mag = std::max(low_mag, high_mag);
  const float sum = low_mag + high_mag;
  if (sum > 0.0f) {
    out.combined_hz = (low_mag * out.low_hz + high_mag * out.high_hz) / sum;
    out.active = true;
  } else {
    out.combined_hz = out.low_hz;
  }
  return out;
}

// Distributes a scalar force magnitude across supported FFB axes without
// exceeding the requested Euclidean torque magnitude on 2-axis sticks.
inline FfbAxisGain MapFfbAxes(std::uint32_t axis_mask, float magnitude) noexcept {
  FfbAxisGain out{};
  const float mag = HapticUnit(magnitude);
  if (mag <= 0.0f || !axis_mask) return out;
  if ((axis_mask & (kFfbAxisLinearX | kFfbAxisLinearY)) == (kFfbAxisLinearX | kFfbAxisLinearY)) {
    constexpr float kInvSqrt2 = 0.70710678f;
    out.linear_x = mag * kInvSqrt2;
    out.linear_y = mag * kInvSqrt2;
    return out;
  }
  if (axis_mask & kFfbAxisLinearX) { out.linear_x = mag; return out; }
  if (axis_mask & kFfbAxisLinearY) { out.linear_y = mag; return out; }
  if (axis_mask & kFfbAxisAngularZ) { out.angular_z = mag; return out; }
  if (axis_mask & kFfbAxisAngularX) { out.angular_x = mag; return out; }
  if (axis_mask & kFfbAxisAngularY) { out.angular_y = mag; return out; }
  if (axis_mask & kFfbAxisLinearZ) { out.linear_z = mag; return out; }
  if (axis_mask & kFfbAxisNormal) { out.normal = mag; return out; }
  return out;
}

inline std::uint32_t FfbDirectInputMagnitude(float magnitude) noexcept {
  const float mag = HapticUnit(magnitude);
  const long rounded = std::lround(mag * 10000.0f);
  return rounded <= 0 ? 0u : (rounded >= 10000 ? 10000u : static_cast<std::uint32_t>(rounded));
}

inline std::uint32_t FfbDirectInputPeriodUs(float hz) noexcept {
  const float clamped = ClampFfbFrequency(hz, kFfbMinLowHz, kFfbMaxHighHz, 20.0f);
  const long rounded = std::lround(1000000.0f / clamped);
  return rounded < 5000 ? 5000u : static_cast<std::uint32_t>(rounded);
}

}  // namespace edtrace
