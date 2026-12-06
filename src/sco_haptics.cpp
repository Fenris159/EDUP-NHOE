#include "edtrace/sco_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"

#include <array>
#include <cmath>
#include <limits>

namespace edtrace {
namespace {
constexpr std::uint64_t kActiveWatchdogMs = 120000;

struct Point { unsigned ms; float low, high; };
// Uneven bursts on both motors settle as the ship stabilizes.
constexpr std::array<Point, 20> kEngage{{
    {0,0,0}, {30,.94f,.73f}, {90,.44f,.31f}, {150,.85f,.66f}, {215,.34f,.42f},
    {282,.76f,.29f}, {365,.36f,.49f}, {459,.66f,.28f}, {517,.28f,.35f}, {624,.57f,.44f},
    {746,.29f,.24f}, {843,.50f,.29f}, {948,.25f,.32f}, {1100,.43f,.24f}, {1240,.25f,.19f},
    {1430,.34f,.22f}, {1615,.19f,.12f}, {1810,.23f,.15f}, {2100,.11f,.07f}, {2500,0,0},
}};
// The high motor softens early while the low motor carries the slowdown.
constexpr std::array<Point, 8> kDisengage{{
    {0,0,0}, {80,.27f,.18f}, {180,.56f,.31f}, {390,.54f,.27f},
    {850,.43f,.19f}, {1400,.26f,.095f}, {1980,.10f,.027f}, {2500,0,0},
}};

template <std::size_t Size>
HapticFrame Envelope(const std::array<Point, Size>& points, std::uint64_t elapsed) noexcept {
  if (elapsed >= points.back().ms) return {};
  for (std::size_t i = 1; i < Size; ++i) {
    const auto& next = points[i];
    if (elapsed >= next.ms) continue;
    const auto& start = points[i - 1];
    const auto fraction = static_cast<float>(elapsed - start.ms) / static_cast<float>(next.ms - start.ms);
    return {start.low + (next.low - start.low) * fraction, start.high + (next.high - start.high) * fraction, 0, 0};
  }
  return {};
}

float ClampUnit(float value) noexcept {
  return !std::isfinite(value) || value <= 0.0f ? 0.0f : value >= 1.0f ? 1.0f : value;
}

float ClampScale(float value, float hi) noexcept {
  return !std::isfinite(value) ? 1.0f : value <= 0.0f ? 0.0f : value >= hi ? hi : value;
}

HapticFrame ScaleFrame(HapticFrame frame, float gain) noexcept {
  if (gain == 1.0f) return frame;
  if (!std::isfinite(gain) || gain <= 0.0f) return {};
  return {HapticUnit(frame.low * gain), HapticUnit(frame.high * gain),
          HapticUnit(frame.left * gain), HapticUnit(frame.right * gain)};
}

float TriangleWave(std::uint64_t elapsed_ms, std::uint64_t period_ms) noexcept {
  if (!period_ms) return 0.5f;
  const std::uint64_t phase = elapsed_ms % period_ms;
  const std::uint64_t half = period_ms / 2;
  if (!half) return 1.0f;
  if (phase < half) return static_cast<float>(phase) / static_cast<float>(half);
  return static_cast<float>(period_ms - phase) / static_cast<float>(period_ms - half);
}

bool ValidEmitter(std::uint64_t object) noexcept {
  return object && object != std::numeric_limits<std::uint64_t>::max();
}

std::uint64_t Deadline(std::uint64_t now, std::uint64_t duration) noexcept {
  const auto maximum = std::numeric_limits<std::uint64_t>::max();
  return now > maximum - duration ? maximum : now + duration;
}
}  // namespace

bool ScoHaptics::Observes(OnFootInputKind kind, std::uint32_t id) noexcept {
  switch (kind) {
    case OnFootInputKind::Unregister:
      return true;
    case OnFootInputKind::Switch:
      return id == odyssey::kSwScoBoost;
    case OnFootInputKind::Parameter:
      return id == odyssey::kRtpcScoInterference;
    case OnFootInputKind::State:
      return id == odyssey::kStPlayerVesselShutdown;
    case OnFootInputKind::Post:
      return id == odyssey::kEvHyperdriveJump || id == odyssey::kEvSupercruiseManualExit;
    default:
      return false;
  }
}

void ScoHaptics::SetActive(bool active) noexcept {
  if (!active) {
    pulse_ = Pulse::None;
    interference_ = 0.0f;
  }
  active_ = active;
}

void ScoHaptics::Reset() noexcept {
  phase_ = Phase::Idle;
  pulse_ = Pulse::None;
  sco_object_ = 0;
  pulse_start_ = 0;
  active_start_ = 0;
  active_deadline_ = 0;
  interference_ = 0.0f;
  interference_percent_scale_ = false;
}

void ScoHaptics::Accept(const OnFootInput& input, bool permitted) noexcept {
  if (input.kind == OnFootInputKind::State) {
    if (input.result == 1 && input.id == odyssey::kStPlayerVesselShutdown &&
        input.state == odyssey::kStShutDown) {
      Reset();
    }
    return;
  }
  if (input.kind == OnFootInputKind::Post) {
    if (input.playing && (input.id == odyssey::kEvHyperdriveJump ||
                          input.id == odyssey::kEvSupercruiseManualExit)) {
      Reset();
    }
    return;
  }
  if (input.kind == OnFootInputKind::Unregister) {
    if (input.result == 1 && sco_object_ && input.object == sco_object_) {
      Reset();
    }
    return;
  }
  if (input.kind == OnFootInputKind::Parameter) {
    if (input.result != 1 || input.id != odyssey::kRtpcScoInterference || !std::isfinite(input.value)) return;
    // Supercruise_SCOInterference is updated globally via AudioSystem (object == UINT64_MAX).
    if (!active_ || !permitted) {
      interference_ = 0.0f;
      return;
    }
    if (input.value > 1.5f) interference_percent_scale_ = true;
    interference_ = interference_percent_scale_ ? ClampUnit(input.value / 100.0f) : ClampUnit(input.value);
    if (phase_ == Phase::Active) active_deadline_ = Deadline(input.milliseconds, kActiveWatchdogMs);
    return;
  }
  if (input.kind != OnFootInputKind::Switch || input.result != 1 ||
      input.id != odyssey::kSwScoBoost || !ValidEmitter(input.object)) {
    return;
  }
  const auto now = input.milliseconds;
  if (input.state == odyssey::kSwScoWarmup || input.state == odyssey::kSwScoEngage ||
      input.state == odyssey::kSwOn) {
    sco_object_ = input.object;
    if (phase_ != Phase::Active) {
      phase_ = Phase::Active;
      active_start_ = now;
      active_deadline_ = Deadline(now, kActiveWatchdogMs);
      if (active_ && permitted) {
        pulse_ = Pulse::Engage;
        pulse_start_ = now;
      } else {
        pulse_ = Pulse::None;
      }
    }
    return;
  }
  if (input.state == odyssey::kSwScoDisengage) {
    if (phase_ == Phase::Active && (!sco_object_ || sco_object_ == input.object)) {
      phase_ = Phase::Disengaging;
      interference_ = 0.0f;
      if (active_ && permitted) {
        pulse_ = Pulse::Disengage;
        pulse_start_ = now;
      } else {
        pulse_ = Pulse::None;
      }
    }
    return;
  }
  if (input.state == odyssey::kSwIdle || input.state == odyssey::kSwOff) {
    if (phase_ == Phase::Active && (!sco_object_ || sco_object_ == input.object)) {
      // Abrupt Active -> Idle (without Disengage) cancels immediately.
      phase_ = Phase::Idle;
      pulse_ = Pulse::None;
      interference_ = 0.0f;
    } else if (phase_ == Phase::Disengaging && (!sco_object_ || sco_object_ == input.object)) {
      // Normal Disengage -> Idle completion lets the 2.5 s slowdown finish.
      phase_ = Phase::Idle;
      interference_ = 0.0f;
    } else if (phase_ == Phase::Idle) {
      sco_object_ = input.object;
    }
  }
}

HapticFrame ScoHaptics::Sample(std::uint64_t now) noexcept {
  if (!active_) return {};
  const float master = ClampScale(scales_.master_scale, 1.0f);
  if (master <= 0.0f) return {};
  HapticFrame result{};
  if (pulse_ != Pulse::None && now >= pulse_start_) {
    const auto elapsed = now - pulse_start_;
    const auto raw = pulse_ == Pulse::Engage ? Envelope(kEngage, elapsed) : Envelope(kDisengage, elapsed);
    const float aspect = ClampScale(pulse_ == Pulse::Engage ? scales_.engage_jolt : scales_.disengage_jolt, 2.0f);
    result = ScaleFrame(raw, master * aspect);
    if (!HapticNonzero(raw) && elapsed >= 2500) pulse_ = Pulse::None;
  }
  if (phase_ == Phase::Active) {
    if (now >= active_deadline_) {
      phase_ = Phase::Idle;
      interference_ = 0.0f;
    } else if (interference_ > 0.01f && now >= active_start_) {
      // Asymmetric multi-period buffeting avoids a repetitive single-frequency buzz.
      const auto elapsed = now - active_start_;
      const float buffet_low = 0.82f + 0.18f * TriangleWave(elapsed, 170);
      const float buffet_high = 0.78f + 0.22f * TriangleWave(elapsed, 110);
      const float buffet_trig = 0.80f + 0.20f * TriangleWave(elapsed, 130);
      const HapticFrame turbulence{
          HapticUnit(0.36f * interference_ * buffet_low),
          HapticUnit(0.30f * interference_ * buffet_high),
          HapticUnit(0.16f * interference_ * buffet_trig),
          HapticUnit(0.16f * interference_ * buffet_trig),
      };
      const float turb_scale = master * ClampScale(scales_.turbulence, 2.0f);
      result = HapticMaximum(result, ScaleFrame(turbulence, turb_scale));
    }
  }
  return result;
}

}  // namespace edtrace
