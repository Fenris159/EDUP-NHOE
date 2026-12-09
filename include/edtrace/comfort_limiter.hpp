#pragma once

#include "edtrace/haptic_frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace edtrace {

struct ComfortConfig {
  bool enabled = true;
  bool apply_to_native = true;
  bool sustain_taper = true;
  // Global ceiling across all 4 motors (0.0..1.0; INI 0..100, default 85%).
  float peak_ceiling = 0.85f;
  // Prolonged-sustain grip ceiling after grace + ramp (0.0..1.0; INI 0..100, default 32%).
  float sustain_grip_ceiling = 0.32f;
  // Prolonged-sustain trigger ceiling after grace + ramp (0.0..1.0; INI 0..100, default 18%).
  float sustain_trigger_ceiling = 0.18f;
  // Mute motor output while in full-screen preview menus or external vanity
  // cameras (ShipYard, OutFitting, Livery, Engineers, Carrier 3D, Holo-Me,
  // External_Vanity*). Set MuteMenuCameras=0 in nhoe.ini to disable.
  bool mute_menu_cameras = true;
};

// Pure, allocation-free, noexcept mixer-stage ergonomic limiter.
// Preserves full discrete peak headroom (up to PeakCeiling) across a 1.5 s grace
// window so short catastrophic cues hit cleanly, while tapering prolonged high-
// output or high-duty-cycle rumble (native or added) smoothly down to comfortable
// sustain ceilings over 1.5..3.5 s to prevent hand/finger fatigue.
class ComfortLimiter {
 public:
  static constexpr std::uint64_t kGraceMs = 1500;
  static constexpr std::uint64_t kRampMs = 2000;
  static constexpr std::uint64_t kMaxLoadMs = kGraceMs + kRampMs;
  static constexpr float kQuietThreshold = 0.05f;

  ComfortLimiter() noexcept = default;
  explicit ComfortLimiter(const ComfortConfig& config) noexcept { SetConfig(config); }

  void SetConfig(const ComfortConfig& config) noexcept {
    ComfortConfig sanitized{};
    sanitized.enabled = config.enabled;
    sanitized.apply_to_native = config.apply_to_native;
    sanitized.sustain_taper = config.sustain_taper;
    sanitized.peak_ceiling = SanitizeCeiling(config.peak_ceiling, 0.85f);
    sanitized.sustain_grip_ceiling = SanitizeCeiling(config.sustain_grip_ceiling, 0.32f);
    sanitized.sustain_trigger_ceiling = SanitizeCeiling(config.sustain_trigger_ceiling, 0.18f);
    sanitized.mute_menu_cameras = config.mute_menu_cameras;
    const bool mode_changed = config_.apply_to_native != sanitized.apply_to_native;
    config_ = sanitized;
    if (!config_.enabled || !config_.sustain_taper || mode_changed) Reset();
  }

  const ComfortConfig& Config() const noexcept { return config_; }
  bool Enabled() const noexcept { return config_.enabled; }
  bool ApplyToNative() const noexcept { return config_.apply_to_native; }
  bool MuteMenuCameras() const noexcept { return config_.mute_menu_cameras; }

  void Reset() noexcept {
    load_half_ms_.fill(0);
    prev_state_.fill(ChannelState::Quiet);
    last_ms_ = 0;
    clock_known_ = false;
  }

  HapticFrame Apply(HapticFrame authored, HapticFrame added, std::uint64_t now_ms) noexcept {
    if (!config_.enabled) return HapticMaximum(authored, added);
    if (config_.apply_to_native) {
      return LimitFrame(HapticMaximum(authored, added), now_ms);
    }
    const HapticFrame limited_added = LimitFrame(added, now_ms);
    return HapticMaximum(authored, limited_added);
  }

 private:
  static constexpr std::uint64_t kGraceHalfMs = kGraceMs * 2;
  static constexpr std::uint64_t kRampHalfMs = kRampMs * 2;
  static constexpr std::uint64_t kMaxLoadHalfMs = kMaxLoadMs * 2;

  enum class ChannelState : std::uint8_t { Quiet = 0, Moderate = 1, AboveSustain = 2 };

  static float SanitizeCeiling(float value, float fallback) noexcept {
    if (!std::isfinite(value)) return fallback;
    return value <= 0.0f ? 0.0f : value >= 1.0f ? 1.0f : value;
  }

  HapticFrame LimitFrame(HapticFrame in, std::uint64_t now_ms) noexcept {
    const float peak_cap = config_.peak_ceiling;
    const std::array<float, 4> input{
        HapticUnit(in.low), HapticUnit(in.high), HapticUnit(in.left), HapticUnit(in.right)};
    if (!config_.sustain_taper) {
      return {std::min(input[0], peak_cap), std::min(input[1], peak_cap),
              std::min(input[2], peak_cap), std::min(input[3], peak_cap)};
    }

    std::uint64_t step = 0;
    if (!clock_known_) {
      clock_known_ = true;
      last_ms_ = now_ms;
    } else if (now_ms >= last_ms_) {
      const std::uint64_t delta = now_ms - last_ms_;
      step = delta > kMaxLoadMs ? kMaxLoadMs : delta;
      last_ms_ = now_ms;
    } else {
      last_ms_ = now_ms;
    }

    std::array<float, 4> out{};
    for (std::size_t i = 0; i < 4; ++i) {
      const float sustain_cap = std::min(
          peak_cap, i < 2 ? config_.sustain_grip_ceiling : config_.sustain_trigger_ceiling);
      if (step > 0) {
        // Track load in exact half-millisecond units so high-duty-cycle bursts
        // (>50% on) accumulate fatigue cleanly while quiet pauses recover 1:1
        // and moderate rumble recovers at 0.5x even on 1 ms steps.
        if (prev_state_[i] == ChannelState::AboveSustain) {
          const std::uint64_t delta_half = step * 2;
          load_half_ms_[i] = (load_half_ms_[i] + delta_half >= kMaxLoadHalfMs)
                                 ? kMaxLoadHalfMs
                                 : (load_half_ms_[i] + delta_half);
        } else if (prev_state_[i] == ChannelState::Quiet) {
          const std::uint64_t recovery = step * 2;
          load_half_ms_[i] = (load_half_ms_[i] <= recovery) ? 0 : (load_half_ms_[i] - recovery);
        } else {
          load_half_ms_[i] = (load_half_ms_[i] <= step) ? 0 : (load_half_ms_[i] - step);
        }
      }

      float cap = peak_cap;
      if (load_half_ms_[i] > kGraceHalfMs && peak_cap > sustain_cap) {
        const float frac =
            static_cast<float>(load_half_ms_[i] - kGraceHalfMs) / static_cast<float>(kRampHalfMs);
        cap = peak_cap + (sustain_cap - peak_cap) * frac;
      }

      const float v = input[i];
      out[i] = v < cap ? v : cap;
      if (v > sustain_cap) {
        prev_state_[i] = ChannelState::AboveSustain;
      } else if (v <= kQuietThreshold) {
        prev_state_[i] = ChannelState::Quiet;
      } else {
        prev_state_[i] = ChannelState::Moderate;
      }
    }
    return {out[0], out[1], out[2], out[3]};
  }

  ComfortConfig config_{};
  std::array<std::uint64_t, 4> load_half_ms_{};
  std::array<ChannelState, 4> prev_state_{
      ChannelState::Quiet, ChannelState::Quiet, ChannelState::Quiet, ChannelState::Quiet};
  std::uint64_t last_ms_ = 0;
  bool clock_known_ = false;
};

}  // namespace edtrace
