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
    {0,0,0}, {30,.62f,.48f}, {90,.29f,.20f}, {150,.56f,.44f}, {215,.22f,.28f},
    {282,.50f,.19f}, {365,.24f,.32f}, {459,.44f,.18f}, {517,.18f,.23f}, {624,.38f,.29f},
    {746,.19f,.16f}, {843,.33f,.19f}, {948,.16f,.21f}, {1100,.28f,.16f}, {1240,.16f,.13f},
    {1430,.22f,.15f}, {1615,.13f,.08f}, {1810,.15f,.10f}, {2100,.07f,.05f}, {2500,0,0},
}};
// The high motor softens early while the low motor carries the slowdown.
constexpr std::array<Point, 8> kDisengage{{
    {0,0,0}, {80,.20f,.14f}, {180,.42f,.24f}, {390,.40f,.20f},
    {850,.32f,.14f}, {1400,.19f,.07f}, {1980,.08f,.02f}, {2500,0,0},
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
    if (phase_ == Phase::Active) {
      if (input.milliseconds >= active_deadline_) {
        phase_ = Phase::Idle;
        interference_ = 0.0f;
      } else if (interference_ > 0.0f) {
        active_deadline_ = Deadline(input.milliseconds, kActiveWatchdogMs);
      }
    }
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

HapticFrame ScoHaptics::Sample(std::uint64_t now, HapticFrame* raw_frame) noexcept {
  if (!active_) return {};
  const float master = ClampScale(scales_.master_scale, 1.0f);
  if (master <= 0.0f && !raw_frame) return {};
  HapticFrame result{};
  if (pulse_ != Pulse::None && now >= pulse_start_) {
    const auto elapsed = now - pulse_start_;
    const auto raw = pulse_ == Pulse::Engage ? Envelope(kEngage, elapsed) : Envelope(kDisengage, elapsed);
    const float aspect = ClampScale(pulse_ == Pulse::Engage ? scales_.engage_jolt : scales_.disengage_jolt, 2.0f);
    if (raw_frame) *raw_frame=raw;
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
      // Keep impulse triggers quiet during routine SCO cruising (<= 0.75) and
      // add only a subtle accent up to 0.08 at peak violent turbulence (> 0.75).
      const float trig_env = interference_ > 0.75f
          ? ((interference_ - 0.75f) / 0.25f) * 0.08f * buffet_trig
          : 0.0f;
      const HapticFrame turbulence{
          HapticUnit(0.24f * interference_ * buffet_low),
          HapticUnit(0.20f * interference_ * buffet_high),
          HapticUnit(trig_env),
          HapticUnit(trig_env),
      };
      if (raw_frame) *raw_frame=HapticMaximum(*raw_frame,turbulence);
      const float turb_scale = master * ClampScale(scales_.turbulence, 2.0f);
      result = HapticMaximum(result, ScaleFrame(turbulence, turb_scale));
    }
  }
  return result;
}

}  // namespace edtrace
