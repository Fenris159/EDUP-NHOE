#pragma once
#include "edtrace/haptics_config.hpp"
#include "edtrace/onfoot_haptics.hpp"
#include "edtrace/sco_haptics.hpp"
#include "edtrace/ship_weapon_haptics.hpp"
#include <cstdint>

namespace edtrace {
struct OnFootRuntimeStats {
  bool configured = false, active = false, faulted = false;
  std::uint64_t queued = 0, processed = 0, dropped = 0, accepted = 0, rejected = 0;
  std::uint64_t duplicate_cues = 0, expired_holds = 0, actor_overflows = 0, output_frames = 0;
  bool ship_configured = false, ship_active = false;
  std::uint64_t ship_motion_posts = 0, ship_motion_rejected = 0;
  bool sco_configured = false, sco_active = false;
};
void StartOnFootFeedback(float strength, bool ship_enabled = false, float ship_strength = 0,
                         bool onfoot_enabled = true, ShipMotionPost post_motion = nullptr,
                         ShipMotionCancel cancel_motion = nullptr,
                         bool sco_enabled = false, float sco_strength = 0) noexcept;
void SetOnFootFeedbackStrength(float strength) noexcept;
void SetShipWeaponFeedbackStrength(float strength) noexcept;
void SetScoFeedbackStrength(float strength) noexcept;
void SetOnFootTelemetrySink(OnFootTelemetrySink sink) noexcept;
// Updates per-action left/right trigger routing for OnFootHaptics live
// (lock-free; applied on the policy worker tick). Never affects ShipWeaponHaptics.
void SetOnFootTriggerRouting(const TriggerRouting& routing) noexcept;
// Applies all per-domain and per-aspect multipliers from nhoe.ini live on the
// policy worker (safe to call on startup and hot-reload).
void ApplyHapticsConfig(const HapticsConfig& config) noexcept;
ShipWeaponAdmission BeginShipWeaponInput(OnFootInputKind kind, std::uint64_t object, std::uint32_t id) noexcept;
// Policy-worker check while its submission gate is held. Native adapters
// recheck after any stop servicing and immediately before enqueueing a cue.
bool ShipMotionAdmissionOpen(std::uint64_t object) noexcept;
void QueueOnFootInput(const OnFootInput& input) noexcept;
// One existing restoration worker owns policy and output. Time is supplied
// explicitly so event lifetime behavior has a deterministic verification seam.
void TickOnFootFeedback(bool ready, std::uint64_t milliseconds, HapticFrame travel = {},
                        bool ship_ready = false, bool sco_ready = false, bool seat_ready = false) noexcept;
bool StopOnFootFeedback() noexcept;
// Resets queue, flags, and policy engines while no Wwise sources are attached
// so a subsequent StartOnFootFeedback (e.g. after a startup failure or live
// telemetry enable) can re-initialize cleanly.
void ResetOnFootFeedback() noexcept;
OnFootRuntimeStats GetOnFootRuntimeStats() noexcept;
}  // namespace edtrace
