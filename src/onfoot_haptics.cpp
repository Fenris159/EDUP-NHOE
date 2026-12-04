#include "edtrace/onfoot_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/onfoot_profiles.hpp"
#include <cmath>
#include <limits>

namespace edtrace {
namespace {
constexpr std::uint32_t kAttached = odyssey::kRtpcAttached;
constexpr std::uint32_t kInside = odyssey::kRtpcInside;
constexpr std::uint32_t kFirstPerson = odyssey::kSwFirstPerson;
constexpr std::uint32_t kFirst = odyssey::kSwFirst;
constexpr std::uint32_t kThird = odyssey::kSwThird;
constexpr std::uint32_t kAmmo = odyssey::kRtpcAmmoLoaded;
constexpr std::uint32_t kTriggerOn = odyssey::kRtpcTriggerOn;
constexpr std::uint32_t kTriggerDuration = odyssey::kRtpcTriggerDuration;
// Humanoid_speed & humanoid_locomotion in the footstep bank:
// humanoid_locomotion has a hard authored step at 3.0 -> 3.001 separating walk
// from run/sprint; Humanoid_speed <= 2.0 stays silent. Unknown gait is quiet.
constexpr std::uint32_t kHumanoidSpeed = odyssey::kRtpcHumanoidSpeed;
constexpr float kMaxWalkingSpeed = 2.0f;
constexpr float kMaxWalkingLocomotion = 3.0f;

bool ValidObject(std::uint64_t object) noexcept {
  return object && object != std::numeric_limits<std::uint64_t>::max();
}

float ClampUnit(float value) noexcept {
  return !std::isfinite(value) || value <= 0.0f ? 0.0f : value >= 1.0f ? 1.0f : value;
}

float ClampRange(float value, float lo, float hi) noexcept {
  return !std::isfinite(value) ? lo : value < lo ? lo : value > hi ? hi : value;
}

// Deterministic triangle wave in [0, 1] with period period_ms (no trig drift).
float TriangleWave(std::uint64_t elapsed_ms, std::uint64_t period_ms) noexcept {
  if (!period_ms) return 0.5f;
  const std::uint64_t phase = elapsed_ms % period_ms;
  const std::uint64_t half = period_ms / 2;
  if (!half) return 1.0f;
  if (phase < half) return static_cast<float>(phase) / static_cast<float>(half);
  return static_cast<float>(period_ms - phase) / static_cast<float>(period_ms - half);
}

// Distance attenuation clamp(1 - d / R_max, 0, 1)^1.6 + subtle stereo azimuth pan.
HapticFrame SpatialAttenuate(HapticFrame base, float distance, float max_radius_m,
                             float azimuth, bool stereo_pan, float pan_depth = 0.30f) noexcept {
  if (!std::isfinite(distance) || distance < 0.0f || max_radius_m <= 0.0f || distance >= max_radius_m)
    return {};
  const float linear = ClampUnit(1.0f - distance / max_radius_m);
  const float gain = std::pow(linear, 1.6f);
  if (gain <= 0.005f) return {};
  float wl = 1.0f, wr = 1.0f;
  if (stereo_pan && std::isfinite(azimuth)) {
    const float az = ClampRange(azimuth, -1.0f, 1.0f);
    if (az > 0.0f) wl = 1.0f - pan_depth * az;
    else if (az < 0.0f) wr = 1.0f - pan_depth * (-az);
  }
  return {
    HapticUnit(base.low * gain * wl),
    HapticUnit(base.high * gain * wr),
    HapticUnit(base.left * gain * wl),
    HapticUnit(base.right * gain * wr)
  };
}

bool IsDeathStateValue(std::uint32_t state) noexcept {
  return state == odyssey::kStDeath || state == odyssey::kStAsphyxiationDeath ||
         state == odyssey::kStCzDeath || state == odyssey::kStCzAsphyxiationDeath;
}

}  // namespace

void OnFootHaptics::SetActive(bool active) noexcept {
  if (!active) {
    pulses_ = {}; held_ = {}; jetpacks_ = {}; loops_ = {}; cue_seen_ = {};
    for (auto& actor : actors_) actor.speed_known = false;
    for (auto& actor : actors_) actor.locomotion_known = false;
  }
  active_ = active;
}

void OnFootHaptics::Reset() noexcept {
  actors_ = {}; pulses_ = {}; held_ = {}; jetpacks_ = {}; loops_ = {}; cue_seen_ = {};
  location_state_ = 0; player_location_ = 0; death_state_ = 0; vessel_shutdown_state_ = 0; active_ = false;
}

OnFootHaptics::Actor* OnFootHaptics::Find(std::uint64_t object) noexcept {
  for (auto& actor : actors_) if (actor.registered && actor.object == object) return &actor;
  return nullptr;
}

void OnFootHaptics::StopHold(std::uint64_t object) noexcept {
  for (auto& value : held_) if (value.object == object) value = {};
}

void OnFootHaptics::ClearOwner(std::uint64_t object, bool keep_ship_loops) noexcept {
  if (auto* actor = Find(object)) {
    actor->speed_known = false;
    actor->locomotion_known = false;
  }
  StopHold(object);
  for (auto& value : pulses_) if (value.object == object) value = {};
  for (auto& value : jetpacks_) if (value.object == object) value = {};
  for (auto& value : loops_) {
    const bool ship_loop = value.kind == LoopKind::CausticBurn || value.kind == LoopKind::EscapePod;
    if (value.object == object && (!keep_ship_loops || !ship_loop)) value = {};
  }
}

bool OnFootHaptics::PlayerDockedInShip() const noexcept {
  const bool on_foot = location_state_ != 0 && location_state_ != odyssey::kStNotOnFoot;
  if (on_foot) return false;
  if (player_location_ == odyssey::kStInsideDockingBay ||
      player_location_ == odyssey::kStInsideDockingBayOutpost ||
      player_location_ == odyssey::kStInsideDockingBayPlanet) {
    return true;
  }
  for (const auto& actor : actors_) {
    if (actor.registered && actor.attached && actor.docked) return true;
  }
  return false;
}

HapticFrame OnFootHaptics::JetpackValue(const Jetpack& jetpack, std::uint64_t now) noexcept {
  if (now < jetpack.start || now >= jetpack.deadline) return {};
  if (jetpack.stopping) {
    if (now < jetpack.cutoff || now - jetpack.cutoff >= 100) return {};
    return HapticScale(jetpack.cutoff_value, static_cast<float>(100 - (now - jetpack.cutoff)) / 100.0f);
  }
  const auto elapsed = now - jetpack.start;
  if (elapsed < 12) return HapticScale({.60f, .40f, 0, 0}, static_cast<float>(elapsed) / 12.0f);
  if (elapsed <= 40) return {.60f, .40f, 0, 0};
  if (elapsed < 90) {
    const float fraction = static_cast<float>(elapsed - 40) / 50.0f;
    return {.60f - .30f * fraction, .40f - .24f * fraction, 0, 0};
  }
  float high = .16f;
  if (const auto* actor = Find(jetpack.object); actor && actor->fuel_known && actor->jetpack_fuel < 0.20f) {
    // Low-fuel sputter: 12 Hz (~83 ms period) +-0.08 on right main motor.
    const float wave = TriangleWave(elapsed, 84) * 2.0f - 1.0f;
    high = HapticUnit(high + 0.08f * wave);
  }
  return {.30f, high, 0, 0};
}

void OnFootHaptics::StartJetpack(std::uint64_t object, std::uint64_t now) noexcept {
  for (auto& value : jetpacks_) if (value.object == object) {
    if (!value.stopping && now < value.deadline) { ++stats_.duplicate_cues; return; }
    value = {object, now, now + 10000, 0, false, {}}; return;
  }
  for (auto& value : jetpacks_) if (!value.object || now >= value.deadline ||
      (value.stopping && now >= value.cutoff && now - value.cutoff >= 100)) {
    value = {object, now, now + 10000, 0, false, {}}; return;
  }
  ++stats_.rejected;
}

void OnFootHaptics::StopJetpack(std::uint64_t object, std::uint64_t now) noexcept {
  for (auto& value : jetpacks_) if (value.object == object && !value.stopping) {
    const auto frame = JetpackValue(value, now);
    if (!HapticNonzero(frame)) { value = {}; return; }
    value.stopping = true; value.cutoff = now; value.cutoff_value = frame; return;
  }
}

HapticFrame OnFootHaptics::LoopValue(const Loop& loop, std::uint64_t now) noexcept {
  if (loop.kind == LoopKind::None || now < loop.start || now >= loop.deadline) return {};
  if (loop.stopping) {
    const std::uint64_t fade = loop.kind == LoopKind::Turbolift ? 250 : 100;
    if (now < loop.cutoff || now - loop.cutoff >= fade) return {};
    return HapticScale(loop.cutoff_value, static_cast<float>(fade - (now - loop.cutoff)) / static_cast<float>(fade));
  }
  const auto elapsed = now - loop.start;
  const Actor* actor = Find(loop.object);
  switch (loop.kind) {
    case LoopKind::ArcCutter: {
      // NiceVibrations Woodsaw1 + bHaptics Drill_R: plasma torch sizzle vs gritty cutting flutter.
      if (actor && actor->repair_cutting) {
        const float flutter = TriangleWave(elapsed, 42) * 2.0f - 1.0f;  // ~24 Hz
        return {.16f, HapticUnit(.34f + .05f * flutter), 0, HapticUnit(.44f + .06f * flutter)};
      }
      return {.06f, .18f, 0, .24f};
    }
    case LoopKind::EnergyLink: {
      // bHaptics Charging_T1_R: rises with PowerLink_Recharge_Progress (0..1).
      const float p = actor ? ClampUnit(actor->powerlink_progress) : 0.0f;
      return {.08f + .14f * p, .10f + .18f * p, 0, .12f + .22f * p};
    }
    case LoopKind::AnalyserScan: {
      // NiceVibrations Beep1 + bHaptics Scan_T1: 5 Hz (200 ms) rising scan pulse.
      const float p = actor ? ClampUnit(actor->analyser_progress) : 0.0f;
      const float gate = (elapsed % 200) < 90 ? 1.0f : 0.25f;
      return HapticScale({.03f + .05f * p, .08f + .10f * p, 0, .12f + .16f * p}, gate);
    }
    case LoopKind::DataTransfer: {
      if (actor && actor->data_out_of_range) {
        return (elapsed % 340) < 120 ? HapticFrame{.10f, .14f, 0, 0} : HapticFrame{};
      }
      return {.02f, .06f, .04f, 0};
    }
    case LoopKind::GeneticSample: {
      const float spd = actor ? ClampRange(actor->fieldsampler_speed, 0.5f, 2.0f) : 1.0f;
      const auto period = static_cast<std::uint64_t>(240.0f / spd);
      const float mod = 0.65f + 0.35f * TriangleWave(elapsed, period > 60 ? period : 60);
      return HapticScale({.05f, .10f, 0, .14f}, mod);
    }
    case LoopKind::EBreach: {
      // 4 Hz rhythmic hacking tick (250 ms period, 55 ms crisp tick).
      return (elapsed % 250) < 55 ? HapticFrame{.03f, .08f, 0, 0} : HapticFrame{};
    }
    case LoopKind::LauncherLockon: {
      const float p = actor ? ClampUnit(actor->lockon_prop) : 0.5f;
      return HapticScale({.02f, .06f, .08f, 0}, 0.5f + 0.5f * p);
    }
    case LoopKind::ShieldRecharge: {
      const float p = actor ? ClampUnit(actor->shield_prop) : 0.5f;
      return HapticScale({.03f, .05f, 0, 0}, 0.6f + 0.4f * p);
    }
    case LoopKind::LowVitalsHeartbeat: {
      // NiceVibrations NVHeartbeats + bHaptics Heartbeat_T1: lub-dub double beat.
      const float health = actor ? ClampUnit(actor->health_level) : 0.15f;
      const std::uint64_t period = static_cast<std::uint64_t>(550.0f + 350.0f * ClampUnit(health * 4.0f));
      const std::uint64_t phase = elapsed % period;
      if (phase < 70) return {.22f, .08f, 0, 0};              // lub
      if (phase >= 170 && phase < 230) return {.14f, .05f, 0, 0};  // dub
      return {};
    }
    case LoopKind::CzCapturing:
      return (elapsed % 1000) < 60 ? HapticFrame{.03f, .06f, 0, 0} : HapticFrame{};
    case LoopKind::CzContested:
      return (elapsed % 700) < 90 ? HapticFrame{.08f, .12f, 0, 0} : HapticFrame{};
    case LoopKind::Turbolift: {
      // bHaptics MovingPlatform: gentle 220 ms acceleration ramp into subtle cabin hum.
      const float ramp = elapsed < 220 ? static_cast<float>(elapsed) / 220.0f : 1.0f;
      return HapticScale({.08f, .03f, 0, 0}, ramp);
    }
    case LoopKind::CausticBurn: {
      // bHaptics Flame_Hit_T1: pulsing hull corrosion sizzle scaled by Strength_CausticDamage.
      const float str = actor ? ClampRange(actor->caustic_strength, 0.35f, 1.0f) : 0.5f;
      const float pulse = 0.45f + 0.55f * TriangleWave(elapsed, 320);
      return HapticScale({.10f, .24f, 0, 0}, str * pulse);
    }
    case LoopKind::EscapePod:
      return {.22f, .14f, 0, 0};
    default:
      return {};
  }
}

void OnFootHaptics::StartLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept {
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind) {
      if (!value.stopping && now < value.deadline) { value.deadline = now + watchdog_ms; return; }
      value = {object, now, now + watchdog_ms, 0, kind, false, {}}; return;
    }
  }
  for (auto& value : loops_) {
    if (value.kind == LoopKind::None || now >= value.deadline ||
        (value.stopping && now >= value.cutoff && now - value.cutoff >= 250)) {
      value = {object, now, now + watchdog_ms, 0, kind, false, {}}; return;
    }
  }
  ++stats_.rejected;
}

void OnFootHaptics::RenewLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept {
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind && !value.stopping && now < value.deadline) {
      value.deadline = now + watchdog_ms; return;
    }
  }
}

void OnFootHaptics::StopLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t fade_ms) noexcept {
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind && !value.stopping) {
      if (!fade_ms) { value = {}; return; }
      const auto frame = LoopValue(value, now);
      if (!HapticNonzero(frame)) { value = {}; return; }
      value.stopping = true; value.cutoff = now; value.cutoff_value = frame; return;
    }
  }
}

void OnFootHaptics::PulseAt(std::uint64_t object, std::uint64_t now, std::uint64_t start, std::uint64_t duration,
                            HapticFrame peak, std::uint64_t attack, std::uint64_t plateau) noexcept {
  if (!duration || !HapticNonzero(peak)) return;
  auto* slot = &pulses_[0];
  for (auto& value : pulses_) {
    if (value.end <= now) { slot = &value; break; }
    if (value.end < slot->end) slot = &value;
  }
  *slot = {object, start, start + duration, peak, attack, plateau};
}

void OnFootHaptics::PulseFor(std::uint64_t object, std::uint64_t now, std::uint64_t duration, HapticFrame peak,
                             std::uint64_t attack, std::uint64_t plateau) noexcept {
  PulseAt(object, now, now, duration, peak, attack, plateau);
}

void OnFootHaptics::DoubleTapFor(std::uint64_t object, std::uint64_t now, HapticFrame first, std::uint64_t first_ms,
                                 std::uint64_t gap_ms, HapticFrame second, std::uint64_t second_ms) noexcept {
  PulseAt(object, now, now, first_ms, first);
  PulseAt(object, now, now + first_ms + gap_ms, second_ms, second);
}

bool OnFootHaptics::Cue(std::uint64_t now, unsigned group, std::uint64_t min_interval_ms) noexcept {
  if (group >= last_cue_.size()) return true;
  if (cue_seen_[group] && (now < last_cue_[group] || now - last_cue_[group] < min_interval_ms)) {
    ++stats_.duplicate_cues; return false;
  }
  cue_seen_[group] = true; last_cue_[group] = now; return true;
}

void OnFootHaptics::HandleState(const OnFootInput& input, bool effects_permitted) noexcept {
  if (input.result != 1) return;
  if (input.id == odyssey::kStPlayerLocation) {
    player_location_ = input.state;
    return;
  }
  if (input.id == odyssey::kStOnFootLocation) {
    location_state_ = input.state;
    if (input.state == odyssey::kStNotOnFoot) {
      // Leaving on-foot clears turbolift & low-vitals loops cleanly.
      for (auto& loop : loops_) {
        if (loop.kind == LoopKind::Turbolift || loop.kind == LoopKind::LowVitalsHeartbeat ||
            loop.kind == LoopKind::CzCapturing || loop.kind == LoopKind::CzContested)
          loop = {};
      }
    }
    return;
  }
  if (input.id == odyssey::kStOnFootDeath || input.id == odyssey::kStOnFootDeathSlow) {
    const bool entering_death = IsDeathStateValue(input.state) && !IsDeathStateValue(death_state_);
    death_state_ = input.state;
    if (IsDeathStateValue(input.state)) {
      held_ = {}; jetpacks_ = {}; loops_ = {};
      if (entering_death && active_ && effects_permitted && Cue(input.milliseconds, 24, 250)) {
        PulseFor(0, input.milliseconds, 340, {.85f, .50f, 0, 0}, 12, 45);
        ++stats_.accepted;
      }
    }
    return;
  }
  if (input.id == odyssey::kStPlayerVesselShutdown) {
    const bool entering_shutdown = input.state == odyssey::kStShutDown && vessel_shutdown_state_ != odyssey::kStShutDown;
    vessel_shutdown_state_ = input.state;
    if (entering_shutdown && active_ && effects_permitted) {
      if (Cue(input.milliseconds, 25, 250)) {
        PulseFor(0, input.milliseconds, 480, {.55f, .75f, .35f, .35f}, 15, 60);
        ++stats_.accepted;
      }
    }
  }
}

bool OnFootHaptics::HandleSpatialPost(const OnFootInput& input, Actor* actor) noexcept {
  if (odyssey::IsExcludedNativeMotionEvent(input.id)) {
    ++stats_.rejected;
    return true;
  }
  const auto now = input.milliseconds;
  const bool local_self = actor && actor->attached && actor->inside;
  const bool explicitly_non_player = actor && actor->attached_known && !actor->attached;
  const bool docked_in_ship = PlayerDockedInShip();
  const float effective_dist = (input.distance >= 0.0f && std::isfinite(input.distance))
      ? input.distance
      : (local_self ? 0.0f : -1.0f);

  // Stop cues always clear active loops cleanly even if state changed.
  if (input.id == odyssey::kEvEbreachStop) {
    StopLoop(input.object, LoopKind::EBreach, now);
    ++stats_.accepted; return true;
  }
  if (odyssey::IsTurboliftStopEvent(input.id)) {
    StopLoop(input.object, LoopKind::Turbolift, now, 250);
    ++stats_.accepted; return true;
  }

  // Grenade detonation (388898315) switched by GrenadeType (1042566077)
  if (input.id == odyssey::kEvGrenadeDetonate) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const std::uint32_t gtype = actor ? actor->grenade_type : 0u;
    if (gtype == odyssey::kSwGrenadeEmp) {
      const auto p1 = SpatialAttenuate({.45f, .95f, .55f, .55f}, effective_dist, 25.0f, input.azimuth, true);
      if (!HapticNonzero(p1)) { ++stats_.rejected; return true; }
      if (Cue(now, 11, 40)) {
        const auto p2 = SpatialAttenuate({.25f, .70f, .35f, .35f}, effective_dist, 25.0f, input.azimuth, true);
        PulseAt(input.object, now, now, 240, p1, 8, 35);
        PulseAt(input.object, now, now + 180, 300, p2, 10, 25);
        ++stats_.accepted;
      }
    } else if (gtype == odyssey::kSwGrenadeShield) {
      const auto peak = SpatialAttenuate({.40f, .25f, .12f, .12f}, effective_dist, 15.0f, input.azimuth, true);
      if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
      if (Cue(now, 11, 40)) { PulseFor(input.object, now, 320, peak, 40, 60); ++stats_.accepted; }
    } else if (gtype == odyssey::kSwGrenadeDistraction) {
      const auto peak = SpatialAttenuate({.12f, .28f, 0, 0}, effective_dist, 12.0f, input.azimuth, true);
      if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
      if (Cue(now, 11, 40)) { PulseFor(input.object, now, 110, peak); ++stats_.accepted; }
    } else {
      // Frag grenade (bHaptics FragGrenadeExplosion + NiceVibrations HeavyImpact)
      const auto peak = SpatialAttenuate({1.0f, .85f, .35f, .35f}, effective_dist, 30.0f, input.azimuth, true);
      if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
      if (Cue(now, 11, 40)) { PulseFor(input.object, now, 560, peak, 12, 55); ++stats_.accepted; }
    }
    return true;
  }

  // Close live grenade fuse tick (< 6 m)
  if (odyssey::IsGrenadeFuseLoop(input.id)) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const auto peak = SpatialAttenuate({.06f, .14f, 0, 0}, effective_dist, 6.0f, input.azimuth, true);
    if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
    if (Cue(now, 13, 180)) { PulseFor(input.object, now, 45, peak); ++stats_.accepted; }
    return true;
  }

  // E-Breach hacking loop (either local on-foot OR detached port emitter within 5 m)
  if (input.id == odyssey::kEvEbreachStart) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship ||
        (!local_self && (effective_dist < 0.0f || effective_dist > 5.0f))) {
      ++stats_.rejected; return true;
    }
    StartLoop(input.object, LoopKind::EBreach, now, 25000);
    ++stats_.accepted; return true;
  }

  // Turbolift verified candidate start/stop pairs (proximity < 3.5 m & SocialSpace/Hangar)
  if (odyssey::IsTurboliftStartEvent(input.id)) {
    const bool in_concourse_or_hangar = (location_state_ == 0 || location_state_ == odyssey::kStSocialSpace ||
                                         location_state_ == odyssey::kStHangar);
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship ||
        !in_concourse_or_hangar || effective_dist < 0.0f || effective_dist > 3.5f) {
      ++stats_.rejected; return true;
    }
    StartLoop(input.object, LoopKind::Turbolift, now, 15000);
    ++stats_.accepted; return true;
  }

  // Generic spatial explosion / debris / bounce / whizzby / port sparks / panel / Titan events
  odyssey::SpatialCueSpec spec{};
  if (odyssey::MatchSpatialExplosionOrWorldEvent(input.id, spec)) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const float pan_depth = (input.id == 1774258569u) ? 0.65f : 0.30f;  // sharper L/R pan on bullet whizzbys
    const auto peak = SpatialAttenuate(spec.peak, effective_dist, spec.max_radius_m, input.azimuth, spec.stereo_pan, pan_depth);
    if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
    if (Cue(now, spec.cue_group, 35)) {
      PulseFor(input.object, now, spec.duration_ms, peak, spec.attack_ms, spec.plateau_ms);
      ++stats_.accepted;
    }
    return true;
  }
  return false;
}

bool OnFootHaptics::HandleSpaceOrGlobalPost(const OnFootInput& input, Actor* actor) noexcept {
  const auto now = input.milliseconds;
  // Caustic cockpit hull burn (ship cockpit emitter: requires attached=1)
  if (input.id == odyssey::kEvCausticStart) {
    if (!input.playing || !active_ || !actor || !actor->attached) { ++stats_.rejected; return true; }
    StartLoop(input.object, LoopKind::CausticBurn, now, 30000);
    ++stats_.accepted; return true;
  }
  if (input.id == odyssey::kEvCausticStop) {
    StopLoop(input.object, LoopKind::CausticBurn, now, 100);
    ++stats_.accepted; return true;
  }
  // Thargoid shutdown field glitch on player vessel
  if (input.id == odyssey::kEvVesselShutdownGlitch) {
    if (!input.playing || !active_ || !actor || !actor->attached) { ++stats_.rejected; return true; }
    if (Cue(now, 25, 250)) {
      PulseFor(input.object, now, 600, {.55f, .75f, .35f, .35f}, 18, 80);
      ++stats_.accepted;
    }
    return true;
  }
  // Titan death explosion stop events (keep cleanly acknowledged)
  if (input.id == odyssey::kEvTitanDeathLargeStop || input.id == odyssey::kEvTitanDeathMedStop) {
    return true;
  }
  // Fleet Carrier / Station Escape Pod launch sequence
  if (input.id == odyssey::kEvEscapePodStart) {
    if (!input.playing || !active_ || !actor || (!actor->attached && !actor->inside)) { ++stats_.rejected; return true; }
    PulseFor(input.object, now, 400, {.75f, .55f, .20f, .20f}, 18, 65);
    StartLoop(input.object, LoopKind::EscapePod, now, 20000);
    ++stats_.accepted; return true;
  }
  if (input.id == odyssey::kEvEscapePodStop) {
    StopLoop(input.object, LoopKind::EscapePod, now, 100);
    ++stats_.accepted; return true;
  }
  return false;
}

void OnFootHaptics::Accept(const OnFootInput& input, bool effects_permitted) noexcept {
  if (input.kind == OnFootInputKind::State) {
    HandleState(input, effects_permitted);
    return;
  }
  if (!ValidObject(input.object)) return;
  if (input.kind == OnFootInputKind::Post && !effects_permitted) { ++stats_.rejected; return; }
  auto* actor = Find(input.object);
  if (input.kind == OnFootInputKind::Register) {
    if (input.result != 1) return;
    if (actor) { ClearOwner(input.object); *actor = {}; }
    else for (auto& candidate : actors_) if (!candidate.registered) { actor = &candidate; break; }
    if (!actor) { ++stats_.actor_overflows; return; }
    *actor = {}; actor->object = input.object; actor->registered = true; return;
  }
  if (input.kind == OnFootInputKind::Unregister) {
    if (input.result == 1 && actor) { ClearOwner(input.object); *actor = {}; }
    return;
  }
  if (!actor) { if (input.kind == OnFootInputKind::Post) ++stats_.rejected; return; }

  if (input.kind == OnFootInputKind::Parameter) {
    if (input.result != 1 || !std::isfinite(input.value)) return;
    if (input.id == kAttached) {
      actor->attached_known = true;
      actor->attached = input.value == 1;
    }
    if (input.id == kInside) actor->inside = input.value == 1;
    if (!actor->attached) ClearOwner(input.object, false);
    else if (!actor->inside && !actor->vehicle_view) ClearOwner(input.object, true);

    if (input.id == kHumanoidSpeed) {
      actor->speed = input.value;
      actor->speed_known = active_ && effects_permitted && input.value >= 0 && actor->attached && actor->inside;
    } else if (input.id == odyssey::kRtpcHumanoidLocomotion) {
      actor->locomotion = input.value;
      actor->locomotion_known = active_ && effects_permitted && input.value >= 0 && actor->attached && actor->inside;
    } else if (input.id == odyssey::kRtpcGravity && input.value >= 0) {
      actor->gravity = input.value;
      actor->gravity_known = true;
    } else if (input.id == odyssey::kRtpcFootstepQuietMod) {
      actor->quiet_footsteps = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcFootplantVelocity && input.value >= 0) {
      actor->footplant_velocity = input.value;
    } else if (input.id == odyssey::kRtpcJetpackFuel) {
      actor->jetpack_fuel = ClampUnit(input.value);
      actor->fuel_known = true;
    } else if (input.id == odyssey::kRtpcPowerLinkProgress) {
      actor->powerlink_progress = ClampUnit(input.value);
      if (actor->attached && actor->inside) RenewLoop(input.object, LoopKind::EnergyLink, input.milliseconds, 8000);
    } else if (input.id == odyssey::kRtpcCompAnalyserScan || input.id == odyssey::kRtpcCompAnalyserSteal) {
      actor->analyser_progress = ClampUnit(input.value);
      if (actor->attached && actor->inside) RenewLoop(input.object, LoopKind::AnalyserScan, input.milliseconds, 12000);
    } else if (input.id == odyssey::kRtpcFieldSamplerSpeed && input.value > 0) {
      actor->fieldsampler_speed = input.value;
    } else if (input.id == odyssey::kRtpcLockonProp) {
      actor->lockon_prop = ClampUnit(input.value);
    } else if (input.id == odyssey::kRtpcWpnSuppressed) {
      actor->wpn_suppressed = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcWpnBoosted) {
      actor->wpn_boosted = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcShieldProp) {
      actor->shield_prop = ClampUnit(input.value);
    } else if (input.id == odyssey::kRtpcHealthLevel) {
      actor->health_level = ClampUnit(input.value);
      if (active_ && effects_permitted && actor->attached && actor->inside) {
        if (actor->health_level > 0.0f && actor->health_level < 0.25f)
          StartLoop(input.object, LoopKind::LowVitalsHeartbeat, input.milliseconds, 30000);
        else if (actor->health_level >= 0.30f && !actor->bleeding_out)
          StopLoop(input.object, LoopKind::LowVitalsHeartbeat, input.milliseconds);
      }
    } else if (input.id == odyssey::kRtpcBleedoutProp) {
      actor->bleedout_prop = ClampUnit(input.value);
      if (active_ && effects_permitted && actor->attached && actor->inside && actor->bleedout_prop > 0.0f)
        StartLoop(input.object, LoopKind::LowVitalsHeartbeat, input.milliseconds, 30000);
    } else if (input.id == odyssey::kRtpcCausticStrength) {
      actor->caustic_strength = input.value > 1.5f ? ClampUnit(input.value / 100.0f) : ClampUnit(input.value);
      if (actor->attached) {
        if (actor->caustic_strength <= 0.001f) StopLoop(input.object, LoopKind::CausticBurn, input.milliseconds, 100);
        else RenewLoop(input.object, LoopKind::CausticBurn, input.milliseconds, 30000);
      }
    } else if (input.id == odyssey::kRtpcCausticBurnProp) {
      if (actor->attached && input.value > 0.0f) RenewLoop(input.object, LoopKind::CausticBurn, input.milliseconds, 30000);
    } else if (input.id == odyssey::kRtpcAgzGlitch && active_ && effects_permitted && actor->attached && input.value > 0.5f) {
      if (Cue(input.milliseconds, 26, 400)) {
        PulseFor(input.object, input.milliseconds, 180, {.16f, .30f, .10f, .10f});
        ++stats_.accepted;
      }
    } else if (input.id == kAmmo && input.value >= 0) {
      if (active_ && effects_permitted && actor->attached && actor->inside && actor->first && actor->ammo_known && actor->fired && input.value > actor->ammo + .5f)
        PulseFor(input.object, input.milliseconds, 90, {.04f, .16f, .18f, 0});
      actor->ammo = input.value; actor->ammo_known = true;
    }
    if (input.id == kTriggerOn && input.value == 0) StopHold(input.object);
    if (effects_permitted && ((input.id == kTriggerOn && input.value > 0) || (input.id == kTriggerDuration && input.value > 0)) && actor->attached && actor->inside)
      for (auto& hold : held_) if (hold.object == input.object) hold.deadline = input.milliseconds + 500;
    return;
  }

  if (input.kind == OnFootInputKind::Switch) {
    if (input.result != 1) return;
    if (input.id == kFirstPerson) {
      const bool first = input.state == kFirst, vehicle = input.state == kThird;
      if (actor->first != first || actor->vehicle_view != vehicle) ClearOwner(input.object, true);
      actor->first = first; actor->vehicle_view = vehicle;
    } else if (input.id == odyssey::kSwDockStatus) {
      if (input.state == odyssey::kSwDocked) actor->docked = true;
      else if (input.state == odyssey::kSwUndocked) actor->docked = false;
    } else if (input.id == odyssey::kSwGrenadeType) {
      actor->grenade_type = input.state;
    } else if (input.id == odyssey::kSwRepairTool) {
      actor->repair_cutting = input.state != odyssey::kSwIdle;
    } else if (input.id == odyssey::kSwPowerLink) {
      if (input.state == odyssey::kSwComplete && active_ && effects_permitted && actor->attached && actor->inside) {
        StopLoop(input.object, LoopKind::EnergyLink, input.milliseconds);
        PulseFor(input.object, input.milliseconds, 95, {.10f, .20f, 0, .24f});
        ++stats_.accepted;
      }
    } else if (input.id == odyssey::kRtpcEbreachProgress) {
      if (input.state == odyssey::kSwComplete && active_ && effects_permitted &&
          !(actor->attached_known && !actor->attached) && !PlayerDockedInShip()) {
        StopLoop(input.object, LoopKind::EBreach, input.milliseconds);
        PulseFor(input.object, input.milliseconds, 110, {.10f, .18f, .06f, .06f});
        ++stats_.accepted;
      }
    } else if (input.id == odyssey::kSwShieldActiveGroup) {
      actor->shield_active_known = true;
      actor->shield_active = (input.state == odyssey::kSwShieldActive || input.state == odyssey::kSwOn ||
                              input.state == odyssey::kSwYes || input.state == odyssey::kSwTrue);
    } else if (input.id == odyssey::kSwShieldStatus) {
      actor->shield_active_known = true;
      actor->shield_active = (input.state != odyssey::kSwNoShield);
    } else if (input.id == odyssey::kSwBleedingOut) {
      actor->bleeding_out = (input.state == odyssey::kSwYes || input.state == odyssey::kSwTrue || input.state == odyssey::kSwOn);
      if (active_ && effects_permitted && actor->attached && actor->inside) {
        if (actor->bleeding_out) StartLoop(input.object, LoopKind::LowVitalsHeartbeat, input.milliseconds, 30000);
        else if (actor->health_level >= 0.30f) StopLoop(input.object, LoopKind::LowVitalsHeartbeat, input.milliseconds);
      }
    }
    return;
  }

  // Mounted Scorpion weapons explicitly use Third and attached=1. The saved
  // gun/rack emitters do not receive an on-foot inside=1 update. Do not relax
  // the on-foot gate, or accept the separate projectile/flyby event stream.
  if (input.kind == OnFootInputKind::Post && (input.id == 476288594 || input.id == 313889439)) {
    if (!input.playing || !active_ || !actor->attached || !actor->vehicle_view) { ++stats_.rejected; return; }
    if (input.id == 476288594) PulseFor(input.object, input.milliseconds, 60, {.04f, .07f, 0, .26f});
    else if (Cue(input.milliseconds, 7)) PulseFor(input.object, input.milliseconds, 220, {.40f, .12f, .60f, 0}, 25, 35);
    ++stats_.accepted; return;
  }

  if (input.kind != OnFootInputKind::Post) return;

  // Detached world emitters (grenades, explosions, whizzbys, turbolifts, Titan) & ship-level space events
  if (HandleSpatialPost(input, actor)) return;
  if (HandleSpaceOrGlobalPost(input, actor)) return;

  // Local on-foot gate (strictly requires playing, active, attached=1, inside=1)
  if (input.kind != OnFootInputKind::Post || !input.playing || !active_ || !actor->attached || !actor->inside) {
    if (input.kind == OnFootInputKind::Post) ++stats_.rejected;
    return;
  }

  const auto now = input.milliseconds;
  // Jetpack
  if (input.id == 3666194424) { StartJetpack(input.object,now); ++stats_.accepted; return; }
  if (input.id == 3666194431) { StopJetpack(input.object,now); ++stats_.accepted; return; }
  if (input.id == odyssey::kEvJetpackBoostFail) {
    if (Cue(now, 8, 120)) {
      DoubleTapFor(input.object, now, {.14f, .20f, 0, 0}, 45, 50, {.14f, .20f, 0, 0}, 45);
      ++stats_.accepted;
    }
    return;
  }

  // 12 handheld weapon banks (51 start/stop firing routes) + suppressed/boosted modifiers
  for (const auto& route : kOnFootWeaponRoutes) if (route.id == input.id) {
    if (!route.start) { StopHold(input.object); ++stats_.accepted; return; }
    if (!actor->first) { ++stats_.rejected; return; }
    if (actor->started && (now < actor->last_start || now - actor->last_start < 20)) { ++stats_.duplicate_cues; return; }
    actor->started = true; actor->last_start = now; actor->fired = true;
    const auto& pattern = kOnFootWeapons[route.pattern];
    HapticFrame onset = pattern.onset;
    HapticFrame sustain = pattern.sustain;
    if (actor->wpn_suppressed) {
      onset.low *= 0.75f; onset.high *= 0.75f;
      sustain.low *= 0.75f; sustain.high *= 0.75f;
    }
    if (actor->wpn_boosted) {
      onset = HapticScale(onset, 1.0f);
      onset.low = HapticUnit(onset.low * 1.10f);
      onset.high = HapticUnit(onset.high * 1.10f);
      onset.right = HapticUnit(onset.right * 1.05f);
    }
    PulseFor(input.object, now, pattern.duration, onset);
    if (pattern.held) for (auto& hold : held_) if (!hold.object || hold.object == input.object) {
      hold = {input.object, now + 1500, sustain}; break;
    }
    ++stats_.accepted; return;
  }

  // Discrete impulses & shaped pulses (including all 68/68 terrain footsteps & landings)
  HapticFrame value{};
  unsigned group = 0;
  std::uint64_t duration = 0, attack = 0, plateau = 0;

  if (const auto surf = odyssey::MatchSurfaceEvent(input.id); surf.material != odyssey::SurfaceMaterial::None) {
    const auto& env = odyssey::kSurfaceEnvelopes[static_cast<std::size_t>(surf.material)];
    if (!surf.is_landing) {
      if (actor->locomotion_known && actor->locomotion <= kMaxWalkingLocomotion) return;
      if (!actor->locomotion_known) {
        if (!actor->speed_known || actor->speed <= kMaxWalkingSpeed) return;
      }
      value = env.step_peak;
      if (actor->quiet_footsteps) value = HapticScale(value, 0.60f);
      if (actor->gravity_known && actor->gravity < 0.10f) {
        // Authored < 0.1G micro-G magnetic-boot lock click.
        value.high = HapticUnit(value.high + 0.04f);
      }
      duration = env.step_ms;
      group = 0;
    } else {
      value = env.land_peak;
      if (actor->gravity_known) {
        const float gscale = ClampRange(0.75f + 0.25f * actor->gravity, 0.75f, 1.35f);
        value = HapticScale(value, gscale);
      }
      duration = env.land_ms;
      group = 2;
    }
    if (Cue(now, group)) { PulseFor(input.object, now, duration, value, attack, plateau); ++stats_.accepted; }
    return;
  }

  // On-foot tool loops & continuous state events
  switch (input.id) {
    // Arc Cutter
    case odyssey::kEvArcCutterStart1: case odyssey::kEvArcCutterStart2:
      StartLoop(input.object, LoopKind::ArcCutter, now, 8000); ++stats_.accepted; return;
    case odyssey::kEvArcCutterStop1: case odyssey::kEvArcCutterStop2:
      StopLoop(input.object, LoopKind::ArcCutter, now, 80); ++stats_.accepted; return;
    case odyssey::kEvArcCutterFailed:
      if (Cue(now, 19, 80)) {
        DoubleTapFor(input.object, now, {.10f, .22f, 0, .18f}, 50, 45, {.10f, .22f, 0, .18f}, 50);
        ++stats_.accepted;
      }
      return;
    // Energy Link
    case odyssey::kEvPowerLinkStart1: case odyssey::kEvPowerLinkStart2:
      StartLoop(input.object, LoopKind::EnergyLink, now, 8000); ++stats_.accepted; return;
    case odyssey::kEvPowerLinkStop1: case odyssey::kEvPowerLinkStop2:
      StopLoop(input.object, LoopKind::EnergyLink, now, 80); ++stats_.accepted; return;
    // Profile Analyser & Suit Data Transfer
    case odyssey::kEvAnalyserStart1: case odyssey::kEvAnalyserScan2:
      StartLoop(input.object, LoopKind::AnalyserScan, now, 12000); ++stats_.accepted; return;
    case odyssey::kEvAnalyserStop1:
      StopLoop(input.object, LoopKind::AnalyserScan, now); ++stats_.accepted; return;
    case odyssey::kEvDataTransferStart:
      actor->data_out_of_range = false;
      StartLoop(input.object, LoopKind::DataTransfer, now, 12000); ++stats_.accepted; return;
    case odyssey::kEvDataTransferStop:
      actor->data_out_of_range = false;
      StopLoop(input.object, LoopKind::DataTransfer, now); ++stats_.accepted; return;
    case odyssey::kEvDataOutOfRangeStart:
      actor->data_out_of_range = true;
      StartLoop(input.object, LoopKind::DataTransfer, now, 12000); ++stats_.accepted; return;
    case odyssey::kEvDataOutOfRangeStop:
      actor->data_out_of_range = false; ++stats_.accepted; return;
    case odyssey::kEvDataTransferFailed:
      actor->data_out_of_range = false;
      StopLoop(input.object, LoopKind::DataTransfer, now);
      if (Cue(now, 6, 80)) {
        DoubleTapFor(input.object, now, {.14f, .18f, 0, 0}, 55, 45, {.10f, .14f, 0, 0}, 70);
        ++stats_.accepted;
      }
      return;
    // Genetic Sampler
    case odyssey::kEvFieldSamplerLoopStart: case odyssey::kEvFieldSamplerRingStart:
      StartLoop(input.object, LoopKind::GeneticSample, now, 8000); ++stats_.accepted; return;
    case odyssey::kEvFieldSamplerLoopStop: case odyssey::kEvFieldSamplerRingStop:
      StopLoop(input.object, LoopKind::GeneticSample, now); ++stats_.accepted; return;
    case odyssey::kEvFieldSamplerRingFail:
      if (Cue(now, 20, 80)) {
        DoubleTapFor(input.object, now, {.16f, .20f, 0, .24f}, 45, 40, {.12f, .16f, 0, .18f}, 65);
        ++stats_.accepted;
      }
      return;
    // Rocket Launcher Lock-on
    case odyssey::kEvLockonStart:
      if (!actor->first) { ++stats_.rejected; return; }
      StartLoop(input.object, LoopKind::LauncherLockon, now, 8000); ++stats_.accepted; return;
    case odyssey::kEvLockonStop:
      StopLoop(input.object, LoopKind::LauncherLockon, now); ++stats_.accepted; return;
    // Shield Recharge loop
    case odyssey::kEvShieldRechargeStart:
      StartLoop(input.object, LoopKind::ShieldRecharge, now, 15000); ++stats_.accepted; return;
    case odyssey::kEvShieldRechargeStop:
      StopLoop(input.object, LoopKind::ShieldRecharge, now); ++stats_.accepted; return;
    // Low Oxygen / Low Energy warnings
    case odyssey::kEvOxygenLowStart:
      StartLoop(input.object, LoopKind::LowVitalsHeartbeat, now, 30000);
      if (Cue(now, 21, 200)) { DoubleTapFor(input.object, now, {.10f, .14f, 0, 0}, 60, 80, {.10f, .14f, 0, 0}, 60); }
      ++stats_.accepted; return;
    case odyssey::kEvOxygenLowStop:
      if (actor->health_level >= 0.30f && !actor->bleeding_out)
        StopLoop(input.object, LoopKind::LowVitalsHeartbeat, now);
      ++stats_.accepted; return;
    case odyssey::kEvEnergyLowStart: case odyssey::kEvAlertBatteryLow:
      if (Cue(now, 21, 200)) {
        DoubleTapFor(input.object, now, {.10f, .14f, 0, 0}, 60, 80, {.10f, .14f, 0, 0}, 60);
        ++stats_.accepted;
      }
      return;
    case odyssey::kEvEnergyLowStop:
      ++stats_.accepted; return;
    // Conflict Zone capture points
    case odyssey::kEvCzCapturingStart:
      StartLoop(input.object, LoopKind::CzCapturing, now, 30000); ++stats_.accepted; return;
    case odyssey::kEvCzCapturingStop:
      StopLoop(input.object, LoopKind::CzCapturing, now); ++stats_.accepted; return;
    case odyssey::kEvCzContestedStart:
      StartLoop(input.object, LoopKind::CzContested, now, 30000); ++stats_.accepted; return;
    case odyssey::kEvCzContestedStop:
      StopLoop(input.object, LoopKind::CzContested, now); ++stats_.accepted; return;
    case odyssey::kEvCzLost:
      StopLoop(input.object, LoopKind::CzCapturing, now);
      StopLoop(input.object, LoopKind::CzContested, now);
      if (Cue(now, 22, 100)) {
        DoubleTapFor(input.object, now, {.18f, .14f, 0, 0}, 65, 50, {.12f, .08f, 0, 0}, 85);
        ++stats_.accepted;
      }
      return;
    default:
      break;
  }

  // Discrete impulses & shaped pulses
  if (odyssey::IsHardLandingEvent(input.id)) {
    value = {.65f, .35f, .10f, .10f}; duration = 240; attack = 10; plateau = 40; group = 2;
  } else if (odyssey::IsCrouchOrBrushEvent(input.id)) {
    value = {.05f, .04f, 0, 0}; duration = 45; group = 9;
  } else if (odyssey::IsGrenadePrimeOrStow(input.id)) {
    value = {.06f, .18f, 0, .22f}; duration = 75; group = 10;
  } else if (odyssey::IsGrenadeThrow(input.id)) {
    value = {.16f, .14f, 0, .18f}; duration = 110; group = 10;
  } else if (odyssey::IsLightFpReload(input.id)) {
    if (!actor->first) { ++stats_.rejected; return; }
    value = {.05f, .16f, .18f, 0}; duration = 95; group = 5;
  } else if (odyssey::IsHeavyFpReload(input.id)) {
    if (!actor->first) { ++stats_.rejected; return; }
    value = {.10f, .20f, .24f, .06f}; duration = 135; group = 5;
  } else if (odyssey::IsWeaponDrawOrHolster(input.id)) {
    value = {.04f, .09f, 0, .06f}; duration = 55; group = 23;
  } else if (odyssey::IsAdsInEvent(input.id)) {
    value = {0, .04f, .06f, 0}; duration = 30; group = 23;
  } else if (odyssey::IsMeleeSwingEvent(input.id)) {
    value = {.10f, .18f, 0, .14f}; duration = 100; group = 3;
  } else if (odyssey::IsStandardPickupEvent(input.id)) {
    value = {.05f, .10f, 0, 0}; duration = 50; group = 27;
  } else if (odyssey::IsReactorCorePickupEvent(input.id)) {
    value = {.24f, .14f, .08f, .08f}; duration = 140; attack = 10; plateau = 30; group = 27;
  } else if (odyssey::IsGearOrTerminalClickEvent(input.id)) {
    value = {0, .06f, 0, .04f}; duration = 28; group = 28;
  } else {
    switch (input.id) {
      case 520481603: case 520481629:  // FOL_HUM_Jump_L/R
        value = {.08f, .12f, 0, 0}; duration = 70; group = 1; break;
      case 2315600837:  // FOL_HUM_FP_Melee_Pistol (preserved exact 0.7 feel)
        value = {.12f, .22f, 0, .18f}; duration = 110; group = 3; break;
      case odyssey::kEvMeleeImpactInflicted:
        value = {.36f, .44f, 0, .48f}; duration = 150; attack = 8; plateau = 25; group = 3; break;
      case odyssey::kEvMeleeImpactSelf:
        value = {.68f, .48f, .18f, .18f}; duration = 220; attack = 8; plateau = 35; group = 29; break;
      case odyssey::kEvShieldActivated:
        actor->shield_active_known = true; actor->shield_active = true;
        value = {.08f, .12f, .06f, .06f}; duration = 150; group = 4; break;
      case odyssey::kEvShieldDeactivated:
        actor->shield_active_known = true; actor->shield_active = false;
        value = {.12f, .04f, 0, 0}; duration = 90; group = 4; break;
      case odyssey::kEvShieldBreakSelf:
        actor->shield_active_known = true; actor->shield_active = false;
        StopLoop(input.object, LoopKind::ShieldRecharge, now);
        value = {.85f, .78f, .40f, .40f}; duration = 420; attack = 8; plateau = 50; group = 4; break;
      case odyssey::kEvShieldOffline:
        actor->shield_active_known = true; actor->shield_active = false;
        value = {.20f, .28f, .10f, .10f}; duration = 140; group = 4; break;
      case odyssey::kEvShieldBlockGained:
        value = {.04f, .08f, 0, 0}; duration = 40; group = 4; break;
      case odyssey::kEvShieldReformed: case odyssey::kEvShieldRecharged:
        actor->shield_active_known = true; actor->shield_active = true;
        StopLoop(input.object, LoopKind::ShieldRecharge, now);
        value = {.12f, .18f, .08f, .08f}; duration = 160; group = 4; break;
      case odyssey::kEvBulletImpactShieldSelf:
        value = {.22f, .46f, .14f, .14f}; duration = 120; group = 29; break;
      case odyssey::kEvHitNotifySelf:
        if (actor->shield_active_known && actor->shield_active) {
          value = {.22f, .46f, .14f, .14f}; duration = 120;
        } else {
          value = {.62f, .42f, .20f, .20f}; duration = 190; attack = 8; plateau = 30;
        }
        group = 29; break;
      case odyssey::kEvHitConfirmOutgoing:
        value = {0, .06f, 0, .10f}; duration = 30; group = 30; break;
      case odyssey::kEvEnemyShieldBreak:
        value = {.06f, .14f, 0, .18f}; duration = 85; group = 30; break;
      case odyssey::kEvKillConfirm:
        value = {.08f, .16f, 0, .20f}; duration = 110; group = 30; break;
      case 3211071105:  // Existing kinetic rifle reload
        if (!actor->first) { ++stats_.rejected; return; }
        value = {.04f, .16f, .18f, 0}; duration = 100; group = 5; break;
      case 3327649352:  // Existing dry-fire / chamber click
        if (!actor->first) { ++stats_.rejected; return; }
        value = {.03f, .10f, .10f, 0}; duration = 70; group = 5; break;
      case odyssey::kEvReloadMagGrab:
        value = {.03f, .10f, .12f, 0}; duration = 50; group = 5; break;
      case odyssey::kEvLockonAcquire:
        StopLoop(input.object, LoopKind::LauncherLockon, now);
        value = {.06f, .14f, .22f, 0}; duration = 80; group = 5; break;
      case odyssey::kEvGrenadeSwitch:
        value = {0, .08f, 0, .06f}; duration = 35; group = 10; break;
      case odyssey::kEvArcCutterDraw: case odyssey::kEvPowerLinkDraw: case odyssey::kEvFieldScannerDraw:
        value = {.04f, .10f, 0, .08f}; duration = 60; group = 23; break;
      case odyssey::kEvPowerLinkButton: case odyssey::kEvAnalyserButton:
        value = {0, .08f, 0, .10f}; duration = 30; group = 19; break;
      case odyssey::kEvPowerLinkOverload:
        value = {.30f, .45f, 0, .72f}; duration = 220; attack = 8; plateau = 40; group = 19; break;
      case odyssey::kEvIllegalToggleOn: case odyssey::kEvIllegalToggleOff:
        value = {.06f, .14f, 0, .14f}; duration = 55; group = 19; break;
      case odyssey::kEvAuthLevel1: case odyssey::kEvAuthLevel2: case odyssey::kEvAuthLevel3:
        StopLoop(input.object, LoopKind::AnalyserScan, now);
        value = {.06f, .16f, .08f, .08f}; duration = 110; group = 6; break;
      case odyssey::kEvDataTransferSucceeded:
        actor->data_out_of_range = false;
        StopLoop(input.object, LoopKind::DataTransfer, now);
        value = {.06f, .14f, .08f, 0}; duration = 120; group = 6; break;
      case odyssey::kEvFieldScannerPulse:
        value = {.22f, .14f, 0, .24f}; duration = 240; attack = 20; plateau = 30; group = 20; break;
      case odyssey::kEvFieldScannerCooldown:
        value = {.04f, .08f, 0, .08f}; duration = 60; group = 20; break;
      case odyssey::kEvFieldSamplerLineUp:
        value = {0, .10f, 0, .14f}; duration = 28; group = 20; break;
      case odyssey::kEvFieldSamplerRingSuccess: case odyssey::kEvFieldSamplerNewOrganic: case odyssey::kEvFieldSamplerNextOrganic:
        value = {.08f, .16f, 0, .22f}; duration = 85; group = 20; break;
      case odyssey::kEvFieldSamplerScanSuccess:
        StopLoop(input.object, LoopKind::GeneticSample, now);
        value = {.14f, .22f, .10f, .14f}; duration = 200; attack = 15; plateau = 35; group = 6; break;
      case odyssey::kEvOxygenTankFull: case odyssey::kEvOxygenBreath:
        value = {.05f, .08f, 0, 0}; duration = 70; group = 21; break;
      case odyssey::kEvSelfRevive:
        actor->bleeding_out = false;
        StopLoop(input.object, LoopKind::LowVitalsHeartbeat, now);
        value = {.14f, .12f, 0, 0}; duration = 500; attack = 150; plateau = 100; group = 21; break;
      case odyssey::kEvVisorDown: case odyssey::kEvVisorUp:
        value = {.06f, .14f, 0, 0}; duration = 70; group = 31; break;
      case odyssey::kEvEnvPressurized: case odyssey::kEvEnvDepressurized:
        value = {.20f, .16f, 0, 0}; duration = 950; attack = 180; plateau = 400; group = 31; break;
      case odyssey::kEvFirstFootfall: case odyssey::kEvObjectiveComplete:
        value = {.16f, .18f, .08f, .08f}; duration = 280; attack = 25; plateau = 60; group = 27; break;
      case odyssey::kEvCzPointActivated:
        value = {.06f, .10f, 0, 0}; duration = 75; group = 22; break;
      case odyssey::kEvCzCaptured: case odyssey::kEvCzWon:
        StopLoop(input.object, LoopKind::CzCapturing, now);
        StopLoop(input.object, LoopKind::CzContested, now);
        value = {.14f, .22f, .08f, .08f}; duration = 160; attack = 15; plateau = 30; group = 22; break;
      default:
        return;
    }
  }
  if (Cue(now, group)) { PulseFor(input.object, now, duration, value, attack, plateau); ++stats_.accepted; }
}

HapticFrame OnFootHaptics::Sample(std::uint64_t now) noexcept {
  if (!active_) return {};
  HapticFrame result{};
  for (auto& pulse : pulses_) {
    if (pulse.end <= now) { pulse = {}; continue; }
    if (now >= pulse.start && pulse.end > pulse.start) {
      const auto elapsed = now - pulse.start, duration = pulse.end - pulse.start;
      float gain = static_cast<float>(pulse.end - now) / static_cast<float>(duration);
      if (pulse.attack && pulse.attack + pulse.plateau < duration) {
        if (elapsed < pulse.attack) gain = static_cast<float>(elapsed) / static_cast<float>(pulse.attack);
        else if (elapsed < pulse.attack + pulse.plateau) gain = 1;
        else gain = static_cast<float>(pulse.end - now) / static_cast<float>(duration - pulse.attack - pulse.plateau);
      }
      result = HapticMaximum(result, HapticScale(pulse.peak, gain));
    }
  }
  for (auto& hold : held_) {
    if (hold.object && now >= hold.deadline) { hold = {}; ++stats_.expired_holds; }
    if (hold.object) result = HapticMaximum(result, hold.value);
  }
  for (auto& jetpack : jetpacks_) if (jetpack.object) {
    if (now >= jetpack.deadline) { jetpack = {}; ++stats_.expired_holds; continue; }
    if (jetpack.stopping && now >= jetpack.cutoff && now - jetpack.cutoff >= 100) { jetpack = {}; continue; }
    result = HapticMaximum(result, JetpackValue(jetpack, now));
  }
  for (auto& loop : loops_) if (loop.kind != LoopKind::None) {
    if (now >= loop.deadline) { loop = {}; ++stats_.expired_holds; continue; }
    const std::uint64_t fade = loop.kind == LoopKind::Turbolift ? 250 : 100;
    if (loop.stopping && now >= loop.cutoff && now - loop.cutoff >= fade) { loop = {}; continue; }
    result = HapticMaximum(result, LoopValue(loop, now));
  }
  return result;
}
}  // namespace edtrace
