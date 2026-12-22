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
// Verified in EliteDangerous64.exe (HumanoidMovementComponent::IsSprinting ->
// GetMovementProfile 0x141a3ca90 -> LocomotionRtpcBlock::Update 0x144134600):
// humanoid_locomotion (1913340400) emits exact discrete floats per profile:
//   0..2  = crouch (profiles 4..6 / default),
//   3..5  = combat walk / normal jog / non-sprint fast run (profiles 1..3),
//   6.0   = active player sprint (profile 11, IsSprinting() == true, both concourse & planet),
//   7..8  = profiles 7..8,
//   9..10 = concourse / casual walk & normal jog (profiles 9..10),
//   11.0  = over-threshold / slide non-sprint (profile 12).
// Footstep haptics trigger strictly on active sprint (6.0) with no speed-only fallback.
constexpr float kSprintLocomotion = 6.0f;
constexpr float kSprintLocomotionTolerance = 0.05f;

bool IsSprintLocomotion(float locomotion) noexcept {
  return std::isfinite(locomotion) &&
         std::fabs(locomotion - kSprintLocomotion) <= kSprintLocomotionTolerance;
}

bool ValidObject(std::uint64_t object) noexcept {
  return object && object != std::numeric_limits<std::uint64_t>::max();
}

std::uint64_t Deadline(std::uint64_t now, std::uint64_t duration) noexcept {
  const auto limit = std::numeric_limits<std::uint64_t>::max();
  return now > limit - duration ? limit : now + duration;
}

float ClampUnit(float value) noexcept {
  return !std::isfinite(value) || value <= 0.0f ? 0.0f : value >= 1.0f ? 1.0f : value;
}

float ClampRange(float value, float lo, float hi) noexcept {
  return !std::isfinite(value) ? lo : value < lo ? lo : value > hi ? hi : value;
}

HapticFrame ScaleGain(HapticFrame value, float gain) noexcept {
  if (!std::isfinite(gain) || gain <= 0.0f) return {};
  return {HapticUnit(value.low * gain), HapticUnit(value.high * gain),
          HapticUnit(value.left * gain), HapticUnit(value.right * gain)};
}

float NormalizeLatchedUnitOrPercent(float value, bool& percent_scale) noexcept {
  if (!std::isfinite(value)) return 0.0f;
  if (value > 1.5f) percent_scale = true;
  return percent_scale ? ClampUnit(value / 100.0f) : ClampUnit(value);
}

enum RtpcScaleIndex : std::size_t {
  kScaleShieldProp = 0,
  kScaleLockonProp,
  kScaleScoopingRate,
  kScaleCodexScan,
  kScaleManifestScan,
  kScaleCzCapture,
  kScaleCausticStrength,
  kScaleOxygenProp,
  kScaleDroneTask,
  kScaleMotherlodeScan,
  kScaleJetpackFuel,
  kScalePowerLink,
  kScaleAnalyser,
  kScaleEbreach,
  kScaleHealthLevel,
  kScaleBleedoutProp,
};

// Init.bnk STMG+24295: TriggerThruster_selfVehicle maps 0..9.96621 -> Off, >= 10 -> On (up to 100).
float NormalizeSrvTriggerThruster(float value) noexcept {
  if (!std::isfinite(value) || value < 10.0f) return 0.0f;
  return ClampRange((value - 10.0f) / 90.0f, 0.05f, 1.0f);
}

// Init.bnk STMG+16954 / +17775: Pitch/RollWheelThruster_selfVehicle maps [-10, +10] -> neutral.
float NormalizeSrvAttitudeThruster(float value) noexcept {
  if (!std::isfinite(value)) return 0.0f;
  const float mag = std::fabs(value);
  if (mag < 10.0f) return 0.0f;
  const float norm = ClampRange((mag - 10.0f) / 90.0f, 0.05f, 1.0f);
  return value < 0.0f ? -norm : norm;
}

float NormalizeFieldSamplerSpeed(float value) noexcept {
  if (!std::isfinite(value) || value <= 0.0f) return 1.0f;
  // Wwise FieldSampler_RingSpeed spans 120..480 deg/s in banks (240 = 1.0x nominal).
  return value > 10.0f ? ClampRange(value / 240.0f, 0.5f, 2.2f) : ClampRange(value, 0.5f, 2.2f);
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

// Steeper inverse-square blast overpressure attenuation (1 / (1 + (d / d_half)^2), smoothly zeroed
// at max_radius_m) with quadratic trigger rolloff so close-range blasts stay visceral while
// mid/far throws taper cleanly into grip thump and silence.
HapticFrame BlastAttenuate(HapticFrame base, float distance, float half_dist_m, float max_radius_m,
                           float azimuth, bool stereo_pan, float pan_depth = 0.30f) noexcept {
  if (!std::isfinite(distance) || distance < 0.0f || half_dist_m <= 0.0f ||
      max_radius_m <= 0.0f || distance >= max_radius_m)
    return {};
  const float ratio = distance / half_dist_m;
  const float edge_ratio = max_radius_m / half_dist_m;
  const float raw = 1.0f / (1.0f + ratio * ratio);
  const float edge = 1.0f / (1.0f + edge_ratio * edge_ratio);
  const float gain = ClampUnit((raw - edge) / (1.0f - edge));
  if (gain <= 0.005f) return {};
  const float trig_gain = gain * gain;
  float wl = 1.0f, wr = 1.0f;
  if (stereo_pan && std::isfinite(azimuth)) {
    const float az = ClampRange(azimuth, -1.0f, 1.0f);
    if (az > 0.0f) wl = 1.0f - pan_depth * az;
    else if (az < 0.0f) wr = 1.0f - pan_depth * (-az);
  }
  return {
    HapticUnit(base.low * gain * wl),
    HapticUnit(base.high * gain * wr),
    HapticUnit(base.left * trig_gain * wl),
    HapticUnit(base.right * trig_gain * wr)
  };
}

bool IsDeathStateValue(std::uint32_t state) noexcept {
  return state == odyssey::kStDeath || state == odyssey::kStAsphyxiationDeath ||
         state == odyssey::kStCzDeath || state == odyssey::kStCzAsphyxiationDeath;
}

// Gentle hull-mass scaling from native Wwise RTPC spaceship_size_self (2581544578).
// Returns 1.0 when ship size is unobserved (<= 0.5) so baseline tests stay unchanged.
float ShipCargoHullScale(float ship_size, float exponent = 0.30f, float min_gain = 0.65f, float max_gain = 1.18f) noexcept {
  if (!std::isfinite(ship_size) || ship_size <= 0.5f) return 1.0f;
  const float hull = ClampRange(ship_size, 8.0f, 110.0f);
  return ClampRange(std::pow(36.0f / hull, exponent), min_gain, max_gain);
}

// Applies hull-mass insulation, shield-strength urgency (stronger as shields weaken,
// mirroring Frontier's shield_strength_self attenuation direction), and optional
// directional azimuth panning for incoming player ship shield impacts.
HapticFrame ScaleShipShieldImpact(HapticFrame base, float ship_size, bool shield_known,
                                  float shield_strength, float azimuth) noexcept {
  const float low_hull = ShipCargoHullScale(ship_size, 0.36f, 0.68f, 1.18f);
  const float high_hull = ShipCargoHullScale(ship_size, 0.18f, 0.82f, 1.10f);
  const float shield_gain = shield_known ? (0.85f + 0.35f * (1.0f - ClampUnit(shield_strength))) : 1.0f;
  float wl = 1.0f, wr = 1.0f;
  if (std::isfinite(azimuth) && azimuth != 0.0f) {
    const float az = ClampRange(azimuth, -1.0f, 1.0f);
    if (az > 0.0f) wl = 1.0f - 0.25f * az;
    else if (az < 0.0f) wr = 1.0f - 0.25f * (-az);
  }
  return {
    HapticUnit(base.low * low_hull * shield_gain * wl),
    HapticUnit(base.high * high_hull * shield_gain * wr),
    HapticUnit(base.left * high_hull * shield_gain * wl),
    HapticUnit(base.right * high_hull * shield_gain * wr)
  };
}

}  // namespace

void OnFootHaptics::ResetSrvThrusters(bool clear_wheels) noexcept {
  srv_trigger_thruster_ = 0.0f;
  srv_pitch_thruster_ = 0.0f;
  srv_roll_thruster_ = 0.0f;
  srv_thruster_active_ = false;
  srv_vertical_until_ = srv_pitch_until_ = srv_roll_until_ = 0;
  if (clear_wheels) {
    srv_wheels_on_ground_ = 0.0f;
    srv_wheels_on_ground_known_ = false;
  }
}

void OnFootHaptics::SetActive(bool active) noexcept {
  if (!active) {
    pulses_ = {}; held_ = {}; jetpacks_ = {}; loops_ = {}; cue_seen_ = {};
    vital_low_health_ = false; vital_low_oxygen_ = false;
    vital_bleeding_out_ = false; vital_health_alarm_ = false;
    ResetSrvThrusters(true);
    rig_deploy_bar_seen_ = false; last_rig_deploy_bar_ms_ = 0;
    manifest_scan_progress_ = 0.0f; manifest_scan_out_of_range_ = false;
    for (auto& actor : actors_) actor.locomotion_known = false;
    for (auto& actor : actors_) {
      actor.analyser_trigger_held = false;
      actor.analyser_analysis_in_progress = false;
      actor.analyser_steal_in_progress = false;
      actor.analyser_progress = 0.0f;
    }
  }
  active_ = active;
}

void OnFootHaptics::Reset() noexcept {
  actors_ = {}; pulses_ = {}; held_ = {}; jetpacks_ = {}; loops_ = {}; cue_seen_ = {};
  location_state_ = 0; player_location_ = 0; death_state_ = 0; vessel_shutdown_state_ = 0;
  player_shield_known_ = false; player_shield_active_ = false;
  vital_low_health_ = false; vital_low_oxygen_ = false;
  vital_bleeding_out_ = false; vital_health_alarm_ = false;
  player_health_level_ = 1.0f; global_shield_prop_ = 0.5f; global_lockon_prop_ = 0.5f;
  caustic_strength_ = 0.5f; cz_capture_progress_ = 0.0f; oxygen_prop_ = 0.5f;
  scooping_rate_ = 0.5f; codex_scan_progress_ = 0.0f;
  manifest_scan_progress_ = 0.0f; manifest_scan_out_of_range_ = false;
  rtpc_percent_scale_.fill(false);
  ship_size_ = 0.0f; ship_shield_known_ = false; ship_shield_percent_scale_ = false;
  ship_shield_strength_ = 1.0f; drone_task_progress_ = 0.0f; motherlode_scan_prop_ = 0.0f;
  ResetSrvThrusters(true);
  rig_deploy_bar_seen_ = false; last_rig_deploy_bar_ms_ = 0;
  ClearTelemetryTransientState(true);
  telemetry_rig_spawned_ms_ = 0; telemetry_rig_spawned_seen_ = false;
  docked_actor_count_ = 0;
  active_ = false;
}

void OnFootHaptics::ClearTelemetryTransientState(bool clear_autorotate) noexcept {
  telemetry_rig_deploy_bar_seen_ = false;
  telemetry_rig_deploy_bar_ms_ = 0;
  telemetry_rig_active_object_ = 0;
  telemetry_rig_active_deadline_ms_ = 0;
  if (clear_autorotate) {
    telemetry_scorpion_autorotate_active_ = false;
    telemetry_scorpion_autorotate_ms_ = 0;
  }
}

void OnFootHaptics::UpdateDockedActorCount(const Actor& actor, bool next_attached, bool next_docked) noexcept {
  const bool was_counted = actor.registered && actor.attached && actor.docked;
  const bool now_counted = actor.registered && next_attached && next_docked;
  if (was_counted && !now_counted && docked_actor_count_ > 0) --docked_actor_count_;
  else if (!was_counted && now_counted) ++docked_actor_count_;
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
    actor->locomotion_known = false;
    actor->analyser_trigger_held = false;
    actor->analyser_analysis_in_progress = false;
    actor->analyser_steal_in_progress = false;
    actor->analyser_progress = 0.0f;
  }
  StopHold(object);
  for (auto& value : pulses_) if (value.object == object) value = {};
  for (auto& value : jetpacks_) if (value.object == object) value = {};
  for (auto& value : loops_) {
    const bool ship_loop = value.kind == LoopKind::CausticBurn || value.kind == LoopKind::EscapePod ||
                           value.kind == LoopKind::FuelScoop || value.kind == LoopKind::FsdSupercharge ||
                           value.kind == LoopKind::CodexScan || value.kind == LoopKind::ManifestScan ||
                           value.kind == LoopKind::LimpetAttach ||
                           value.kind == LoopKind::LimpetHatchBreaker || value.kind == LoopKind::MotherlodeScan ||
                           value.kind == LoopKind::ScorpionWheelsStow || value.kind == LoopKind::ScorpionWheelsDeploy ||
                           value.kind == LoopKind::ScorpionBayAutoRotate || value.kind == LoopKind::ScorpionBayLift;
    if (value.object == object && (!keep_ship_loops || !ship_loop)) {
      if (value.kind == LoopKind::SrvThrusters) {
        ResetSrvThrusters(!keep_ship_loops);
      }
      value = {};
    }
  }
}

void OnFootHaptics::ClearDockedLoops(std::uint64_t now) noexcept {
  StopLoopByKind(LoopKind::CausticBurn, now, 100);
  StopLoopByKind(LoopKind::ShipShieldBeam, now, 60);
  StopLoopByKind(LoopKind::ShipShieldMultiBeam, now, 60);
  StopLoopByKind(LoopKind::FuelScoop, now, 100);
  StopLoopByKind(LoopKind::FsdSupercharge, now, 100);
  StopLoopByKind(LoopKind::CodexScan, now, 80);
  StopLoopByKind(LoopKind::ManifestScan, now, 80);
  manifest_scan_progress_ = 0.0f;
  manifest_scan_out_of_range_ = false;
  StopLoopByKind(LoopKind::LimpetAttach, now, 80);
  StopLoopByKind(LoopKind::LimpetHatchBreaker, now, 80);
  StopLoopByKind(LoopKind::MotherlodeScan, now, 80);
  StopLoopByKind(LoopKind::SrvThrusters, now, 110);
  if (PlayerDockedInOrbitalBay()) {
    StopLoopByKind(LoopKind::ScorpionWheelsStow, now, 90);
    StopLoopByKind(LoopKind::ScorpionWheelsDeploy, now, 90);
    StopLoopByKind(LoopKind::ScorpionBayAutoRotate, now, 60);
    StopLoopByKind(LoopKind::ScorpionBayLift, now, 90);
  }
  StopLoopByKind(LoopKind::MiningRigDeployCharge, now, 60);
  StopLoopByKind(LoopKind::MiningRigMechanism, now, 80);
  ResetSrvThrusters(true);
  rig_deploy_bar_seen_ = false;
  ClearTelemetryTransientState(PlayerDockedInOrbitalBay());
}

bool OnFootHaptics::PlayerDockedInOrbitalBay() const noexcept {
  const bool on_foot = location_state_ != 0 && location_state_ != odyssey::kStNotOnFoot;
  if (on_foot) return false;
  return player_location_ == odyssey::kStInsideDockingBay ||
         player_location_ == odyssey::kStInsideDockingBayOutpost;
}

std::uint64_t OnFootHaptics::LoopFadeMs(LoopKind kind) noexcept {
  switch (kind) {
    case LoopKind::Turbolift: return 280;
    case LoopKind::FsdSupercharge: return 140;
    case LoopKind::FuelScoop: return 120;
    case LoopKind::SrvThrusters: return 110;
    case LoopKind::ScorpionWheelsStow:
    case LoopKind::ScorpionWheelsDeploy:
    case LoopKind::ScorpionBayLift: return 90;
    case LoopKind::MiningRigMechanism:
    case LoopKind::ManifestScan: return 80;
    case LoopKind::ShipShieldBeam:
    case LoopKind::ShipShieldMultiBeam:
    case LoopKind::MiningRigDeployCharge:
    case LoopKind::ScorpionBayAutoRotate: return 60;
    default: return 100;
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
  return docked_actor_count_ > 0;
}

HapticFrame OnFootHaptics::JetpackValue(const Jetpack& jetpack, std::uint64_t now) noexcept {
  if (now < jetpack.start || now >= jetpack.deadline) return {};
  if (jetpack.stopping) {
    if (now < jetpack.cutoff || now - jetpack.cutoff >= 100) return {};
    return HapticScale(jetpack.cutoff_value, static_cast<float>(100 - (now - jetpack.cutoff)) / 100.0f);
  }
  const auto elapsed = now - jetpack.start;
  if (elapsed < 12) return HapticScale({.46f, .30f, 0, 0}, static_cast<float>(elapsed) / 12.0f);
  if (elapsed <= 40) return {.46f, .30f, 0, 0};
  if (elapsed < 90) {
    const float fraction = static_cast<float>(elapsed - 40) / 50.0f;
    return {.46f - .24f * fraction, .30f - .17f * fraction, 0, 0};
  }
  float high = .13f;
  if (const auto* actor = Find(jetpack.object); actor && actor->fuel_known && actor->jetpack_fuel < 0.20f) {
    // Low-fuel sputter: ~10 Hz (100 ms period, clean at 50 Hz cadence) +-0.06 on right main motor.
    const float wave = TriangleWave(elapsed, 100) * 2.0f - 1.0f;
    high = HapticUnit(high + 0.06f * wave);
  }
  return {.22f, high, 0, 0};
}

void OnFootHaptics::StartJetpack(std::uint64_t object, std::uint64_t now) noexcept {
  for (auto& value : jetpacks_) if (value.object == object) {
    if (!value.stopping && now < value.deadline) { ++stats_.duplicate_cues; return; }
    value = {object, now, Deadline(now, 10000), 0, false, {}}; return;
  }
  for (auto& value : jetpacks_) if (!value.object || now >= value.deadline ||
      (value.stopping && now >= value.cutoff && now - value.cutoff >= 100)) {
    value = {object, now, Deadline(now, 10000), 0, false, {}}; return;
  }
  ++stats_.rejected;
}

void OnFootHaptics::StopJetpack(std::uint64_t object, std::uint64_t now) noexcept {
  for (auto& value : jetpacks_) if (value.object == object && !value.stopping) {
    const auto frame = JetpackValue(value, now);
    if (!HapticNonzero(frame)) { value = {}; return; }
    value.stopping = true; value.cutoff = now; value.cutoff_value = frame;
    value.deadline = std::max(value.deadline, Deadline(now, 100));
    return;
  }
}

HapticFrame OnFootHaptics::LoopValue(const Loop& loop, std::uint64_t now) noexcept {
  if (loop.kind == LoopKind::None || now < loop.start || now >= loop.deadline) return {};
  if (loop.stopping) {
    const std::uint64_t fade = loop.fade_ms ? loop.fade_ms : LoopFadeMs(loop.kind);
    if (now < loop.cutoff || now - loop.cutoff >= fade) return {};
    return HapticScale(loop.cutoff_value, static_cast<float>(fade - (now - loop.cutoff)) / static_cast<float>(fade));
  }
  const auto elapsed = now - loop.start;
  const Actor* actor = Find(loop.object);
  switch (loop.kind) {
    case LoopKind::ArcCutter: {
      // NiceVibrations Woodsaw1 + bHaptics Drill_R: plasma torch sizzle vs 10 Hz gritty cutting chatter.
      if (actor && actor->repair_cutting) {
        const float flutter = TriangleWave(elapsed, 100) * 2.0f - 1.0f;  // 10 Hz (unaliased at 50 Hz)
        return {.14f, HapticUnit(.24f + .04f * flutter), 0, HapticUnit(.24f + .04f * flutter)};
      }
      return {.05f, .13f, 0, .15f};
    }
    case LoopKind::EnergyLink: {
      // bHaptics Charging_T1_R: rises with normalized PowerLink_Recharge_Progress (0..100 -> 0..1).
      const float p = actor ? ClampUnit(actor->powerlink_progress) : 0.0f;
      return {.07f + .11f * p, .09f + .13f * p, 0, .10f + .12f * p};
    }
    case LoopKind::AnalyserScan: {
      // NiceVibrations Beep1 + bHaptics Scan_T1: 5 Hz (200 ms) rising scan pulse.
      const float p = actor ? ClampUnit(actor->analyser_progress) : 0.0f;
      const float gate = (elapsed % 200) < 90 ? 1.0f : 0.25f;
      return HapticScale({.04f + .06f * p, .10f + .12f * p, 0, .12f + .16f * p}, gate);
    }
    case LoopKind::DataTransfer: {
      if (actor && actor->data_out_of_range) {
        return (elapsed % 340) < 120 ? HapticFrame{.12f, .16f, 0, 0} : HapticFrame{};
      }
      return {.05f, .09f, .06f, 0};
    }
    case LoopKind::GeneticSample: {
      const float spd = actor ? ClampRange(actor->fieldsampler_speed, 0.5f, 2.2f) : 1.0f;
      const auto period = static_cast<std::uint64_t>(240.0f / spd);
      const float mod = 0.65f + 0.35f * TriangleWave(elapsed, period > 80 ? period : 80);
      return HapticScale({.07f, .12f, 0, .15f}, mod);
    }
    case LoopKind::EBreach: {
      // Accelerating 4..6.6 Hz rhythmic hacking tick with Ebreach_Progress_Status.
      const float p = actor ? ClampUnit(actor->ebreach_progress) : 0.0f;
      const auto period = static_cast<std::uint64_t>(250.0f - 100.0f * p);
      return (elapsed % (period > 120 ? period : 120)) < 60
          ? HapticFrame{.06f + .04f * p, .12f + .06f * p, 0, 0} : HapticFrame{};
    }
    case LoopKind::LauncherLockon: {
      const float p = (actor && actor->lockon_prop > 0.0f) ? ClampUnit(actor->lockon_prop) : ClampUnit(global_lockon_prop_);
      return HapticScale({.04f, .09f, .10f, 0}, 0.55f + 0.45f * p);
    }
    case LoopKind::ShieldRecharge: {
      const float p = ClampUnit(global_shield_prop_);
      return HapticScale({.06f, .10f, 0, 0}, 0.65f + 0.35f * p);
    }
    case LoopKind::LowVitalsHeartbeat: {
      // NiceVibrations NVHeartbeats + bHaptics Heartbeat_T1: lub-dub double beat.
      const float health = ClampUnit(player_health_level_);
      const std::uint64_t period = static_cast<std::uint64_t>(550.0f + 350.0f * ClampUnit(health * 4.0f));
      const std::uint64_t phase = elapsed % period;
      if (phase < 70) return {.24f, .09f, 0, 0};                   // lub
      if (phase >= 170 && phase < 230) return {.15f, .06f, 0, 0};  // dub
      return {};
    }
    case LoopKind::CzCapturing: {
      const float p = ClampUnit(cz_capture_progress_);
      const auto period = static_cast<std::uint64_t>(1000.0f - 300.0f * p);
      return (elapsed % period) < 80 ? HapticFrame{.06f + .04f * p, .10f + .06f * p, 0, 0} : HapticFrame{};
    }
    case LoopKind::CzContested:
      return (elapsed % 700) < 100 ? HapticFrame{.10f, .15f, 0, 0} : HapticFrame{};
    case LoopKind::Turbolift: {
      // bHaptics MovingPlatform: smooth 220 ms launch ramp into gentle cabin floor hum.
      const float ramp = elapsed < 220 ? static_cast<float>(elapsed) / 220.0f : 1.0f;
      return HapticScale({.11f, .05f, 0, 0}, ramp);
    }
    case LoopKind::CausticBurn: {
      // bHaptics Flame_Hit_T1: pulsing hull corrosion sizzle scaled by Strength_CausticDamage.
      const float str = ClampRange(caustic_strength_, 0.35f, 1.0f);
      const float pulse = 0.45f + 0.55f * TriangleWave(elapsed, 320);
      return HapticScale({.10f, .24f, 0, 0}, str * pulse);
    }
    case LoopKind::EscapePod:
      return {.22f, .14f, 0, 0};
    case LoopKind::FuelScoop: {
      // Warm solar corona plasma intake scaled by scooping_rate (0..1).
      const float r = ClampUnit(scooping_rate_);
      const float swell = 0.85f + 0.15f * TriangleWave(elapsed, 420);
      return HapticScale({.07f + .13f * r, .05f + .09f * r, 0, 0}, swell);
    }
    case LoopKind::FsdSupercharge: {
      // Neutron / White Dwarf jet-cone crackling turbulence.
      const float low_w = 0.70f + 0.30f * TriangleWave(elapsed, 150);
      const float high_w = 0.68f + 0.32f * TriangleWave(elapsed, 100);
      return {HapticUnit(.24f * low_w), HapticUnit(.28f * high_w), .08f, .08f};
    }
    case LoopKind::CodexScan: {
      const float p = ClampUnit(codex_scan_progress_);
      const float gate = (elapsed % 200) < 90 ? 1.0f : 0.25f;
      return HapticScale({.05f + .08f * p, .10f + .14f * p, 0, .08f + .12f * p}, gate);
    }
    case LoopKind::ManifestScan: {
      // Incoming cargo manifest scan against player's ship (Law & Disorder 4.5.0.0 MainData HUD):
      // out-of-range drops to a slow standby tick; active scan sweeps faster and stronger with scan_progress.
      if (manifest_scan_out_of_range_) {
        return (elapsed % 420) < 90 ? HapticFrame{.04f, .09f, 0, 0} : HapticFrame{};
      }
      const float p = ClampUnit(manifest_scan_progress_);
      const auto period = static_cast<std::uint64_t>(280.0f - 100.0f * p);
      const float gate = (elapsed % (period > 140 ? period : 140)) < 90 ? 1.0f : 0.20f;
      return HapticScale({.06f + .12f * p, .10f + .16f * p, .04f + .08f * p, .04f + .08f * p}, gate);
    }
    case LoopKind::LimpetAttach: {
      // Friendly/utility hull-attached limpet (Repair/Decontamination/Fuel/Research/Recon):
      // gentle hull-welding / pump hum scaled by Progress_DroneTask and ship hull size.
      const float p = (actor && actor->drone_task_progress > 0.0f)
          ? ClampUnit(actor->drone_task_progress) : ClampUnit(drone_task_progress_);
      const float mod = 0.70f + 0.30f * TriangleWave(elapsed, 240);
      const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f, 0.28f, 0.70f, 1.15f);
      return ScaleGain({.06f + .05f * p, .10f + .08f * p, .04f, .04f}, mod * hull);
    }
    case LoopKind::LimpetHatchBreaker: {
      // Hostile Hatch Breaker drilling into player cargo hatch: unmistakable urgent rhythmic buzz.
      const float p = (actor && actor->drone_task_progress > 0.0f)
          ? ClampUnit(actor->drone_task_progress) : ClampUnit(drone_task_progress_);
      const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f, 0.22f, 0.78f, 1.14f);
      const HapticFrame base = (elapsed % 240) < 130
          ? HapticFrame{.14f + .08f * p, .26f + .12f * p, .12f, .12f}
          : HapticFrame{.05f, .10f, 0, 0};
      return ScaleGain(base, hull);
    }
    case LoopKind::MotherlodeScan: {
      // Prospector deep-core motherlode scanning resonance scaled by Prospector_Motherlode_Scanning_Prop.
      const float p = (actor && actor->motherlode_scan_prop > 0.0f)
          ? ClampUnit(actor->motherlode_scan_prop) : ClampUnit(motherlode_scan_prop_);
      const float gate = (elapsed % 220) < 110 ? 1.0f : 0.35f;
      return HapticScale({.08f + .10f * p, .14f + .14f * p, .06f + .08f * p, .06f + .08f * p}, gate);
    }
    case LoopKind::ShipShieldBeam: {
      // Sustained enemy beam hitting player ship shields (ShipShield_bs_Impact):
      // crisp onset contact tapering into ~9 Hz shield-capacitor shimmer.
      const HapticFrame raw = elapsed < 50
          ? HapticFrame{.20f, .30f, .14f, .14f}
          : HapticFrame{.13f, .18f + .04f * TriangleWave(elapsed, 110), .09f, .09f};
      return ScaleShipShieldImpact(raw, scales_.hull_size_scaling ? ship_size_ : 0.0f,
                                   ship_shield_known_, ship_shield_strength_, loop.azimuth);
    }
    case LoopKind::ShipShieldMultiBeam: {
      // Multiple enemy beams draining player ship shields (ShipShield_bs_Impact_multibeam):
      // heavier overload shimmer across main and trigger motors.
      const HapticFrame raw = elapsed < 60
          ? HapticFrame{.26f, .36f, .18f, .18f}
          : HapticFrame{.18f, .26f + .06f * TriangleWave(elapsed, 90), .12f, .12f};
      return ScaleShipShieldImpact(raw, scales_.hull_size_scaling ? ship_size_ : 0.0f,
                                   ship_shield_known_, ship_shield_strength_, loop.azimuth);
    }
    case LoopKind::SrvThrusters: {
      // All-SRV (Scarab, Scorpion, MEV Rhino) vertical jump-jets + airborne attitude wheel thrusters.
      // Both Scarab and Scorpion already play native Motion195 1029655199 on BoosterLeft/Right_b
      // (~0.355/0.213 fading over 2.2 s), so keep sustain calm and grip-only (zero trigger sustain,
      // matching on-foot jetpack restraint and preventing phantom trigger buzz while driving).
      const float t = ClampUnit(srv_trigger_thruster_);
      const bool sample_grounded = srv_wheels_on_ground_known_ && srv_wheels_on_ground_ > 0.5f;
      const float p = sample_grounded ? 0.0f : ClampRange(srv_pitch_thruster_, -1.0f, 1.0f);
      const float r = sample_grounded ? 0.0f : ClampRange(srv_roll_thruster_, -1.0f, 1.0f);
      const float att = std::fabs(p) > std::fabs(r) ? std::fabs(p) : std::fabs(r);
      if (t <= 0.0f && att <= 0.0f) return {};
      float low = 0.0f, high = 0.0f;
      if (t > 0.0f) {
        const float jet_mod = 0.84f + 0.16f * TriangleWave(elapsed, 84);
        low = 0.14f + 0.12f * t;
        high = (0.08f + 0.08f * t) * jet_mod;
      }
      if (att > 0.0f) {
        const float att_mod = 0.80f + 0.20f * TriangleWave(elapsed, 110);
        const float pan_l = r < 0.0f ? 1.0f : (1.0f - 0.35f * r);
        const float pan_r = r > 0.0f ? 1.0f : (1.0f + 0.35f * r);
        low = HapticUnit(low + 0.13f * att * pan_l);
        high = HapticUnit(high + 0.18f * att * att_mod * pan_r);
      }
      return {HapticUnit(low), HapticUnit(high), 0.0f, 0.0f};
    }
    case LoopKind::ScorpionWheelsStow: {
      // Mirrors Frontier's Scarab Motion195 308898864 (SRV_WheelsLeft_Stow, +500 ms offset, 1.5 s
      // hydraulic wheel fold-in crescendo & stowed lock) for Scorpion, which lacks native Motion195.
      if (elapsed >= 2050) return {};
      const float servo = 0.88f + 0.12f * TriangleWave(elapsed, 110);
      if (elapsed < 350) {
        const float k = static_cast<float>(elapsed) / 350.0f;
        return {HapticUnit(0.10f + 0.06f * k), HapticUnit((0.14f + 0.06f * k) * servo), 0.05f, 0.05f};
      }
      if (elapsed < 1350) {
        const float k = static_cast<float>(elapsed - 350) / 1000.0f;
        return {HapticUnit(0.16f + 0.18f * k), HapticUnit((0.20f + 0.16f * k) * servo),
                HapticUnit(0.05f + 0.04f * k), HapticUnit(0.05f + 0.04f * k)};
      }
      if (elapsed < 1850) {
        const float k = static_cast<float>(elapsed - 1350) / 500.0f;
        return {HapticUnit(0.34f + 0.22f * k), HapticUnit(0.36f + 0.10f * k),
                HapticUnit(0.09f + 0.07f * k), HapticUnit(0.09f + 0.07f * k)};
      }
      const float decay = static_cast<float>(2050 - elapsed) / 200.0f;
      return ScaleGain({.56f, .46f, .16f, .16f}, decay);
    }
    case LoopKind::ScorpionWheelsDeploy: {
      // Mirrors Frontier's Scarab Motion195 604595772 (SRV_WheelsLeft_Deploy, +500 ms offset, 1.2 s
      // unclamp release -> hydraulic leg swing -> heavy stance lock clunk) for Scorpion.
      if (elapsed >= 1800) return {};
      const float servo = 0.88f + 0.12f * TriangleWave(elapsed, 110);
      if (elapsed < 450) {
        return {.28f, HapticUnit(0.18f * servo), .08f, .08f};
      }
      if (elapsed < 1150) {
        const float k = static_cast<float>(elapsed - 450) / 700.0f;
        return {HapticUnit(0.42f - 0.24f * k), HapticUnit((0.24f - 0.10f * k) * servo), .06f, .06f};
      }
      if (elapsed < 1680) {
        const float k = static_cast<float>(elapsed - 1150) / 530.0f;
        return {HapticUnit(0.18f + 0.44f * k), HapticUnit(0.14f + 0.40f * k),
                HapticUnit(0.06f + 0.10f * k), HapticUnit(0.06f + 0.10f * k)};
      }
      const float decay = static_cast<float>(1800 - elapsed) / 120.0f;
      return ScaleGain({.62f, .54f, .16f, .16f}, decay);
    }
    case LoopKind::ScorpionBayAutoRotate: {
      // Mirrors Frontier's Scarab Motion195 590755215 (SRV_Stow_AutoRotate_b): rhythmic
      // hydraulic alignment turn while VehicleStowComponent aligns Scorpion beneath the bay.
      // Gently tapers over the final 400 ms before the 3.5 s watchdog in case _e_ is missed.
      if (elapsed >= 3500) return {};
      const float taper = elapsed < 3100 ? 1.0f : static_cast<float>(3500 - elapsed) / 400.0f;
      const float wave = TriangleWave(elapsed, 380);
      return ScaleGain({HapticUnit(0.20f + 0.18f * wave), HapticUnit(0.22f + 0.20f * wave), 0.06f, 0.06f}, taper);
    }
    case LoopKind::ScorpionBayLift: {
      // Mirrors Frontier's Scarab Motion195 860079277 (SRV_Cockpit_Stow / Deploy) plus delayed
      // settle 516691209 (verified in Scarab_Int_CockpitEngines: SRV_Cockpit_Deploy_b triggers
      // sub-event 166507358 -> Sound 516691209 after 2500 ms) for Scorpion SRV_Origin_Stow / Deploy.
      const bool deploy = loop.azimuth < 0.0f;
      const float servo = 0.86f + 0.14f * TriangleWave(elapsed, 220);
      if (!deploy) {
        if (elapsed >= 2200) return {};
        const float fade_out = elapsed < 1800 ? 1.0f : static_cast<float>(2200 - elapsed) / 400.0f;
        return ScaleGain({.32f, HapticUnit(0.26f * servo), .08f, .08f}, fade_out * loop.gain);
      }
      if (elapsed < 1050) {
        const float fade_out = elapsed < 800 ? 1.0f : static_cast<float>(1050 - elapsed) / 250.0f;
        return ScaleGain({.28f, HapticUnit(0.22f * servo), .08f, .08f}, fade_out * loop.gain);
      }
      if (elapsed >= 2250 && elapsed < 2520) {
        const float env = (elapsed - 2250) < 45 ? 1.0f : static_cast<float>(2520 - elapsed) / 225.0f;
        return ScaleGain({.54f, .44f, .14f, .14f}, env * loop.gain);
      }
      return {};
    }
    case LoopKind::MiningRigDeployCharge: {
      // MEV Rhino HUD deploy-bar hold pressurization ramp before ejecting the Mining Rig.
      const float t = ClampUnit(static_cast<float>(elapsed) / 1500.0f);
      return {.08f + .14f * t, .12f + .16f * t, .10f + .18f * t, .10f + .18f * t};
    }
    case LoopKind::MiningRigMechanism: {
      // MEV Rhino Mining Rig hydraulic leg unpack / retract servo hum (distance-attenuated).
      const float servo = 0.80f + 0.20f * TriangleWave(elapsed, 125);
      return ScaleGain({.14f, HapticUnit(.22f * servo), .10f, .10f}, loop.gain);
    }
    default:
      return {};
  }
}

void OnFootHaptics::StartLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms,
                              float azimuth, float gain) noexcept {
  const float az = std::isfinite(azimuth) ? ClampRange(azimuth, -1.0f, 1.0f) : 0.0f;
  const float g = std::isfinite(gain) ? ClampUnit(gain) : 1.0f;
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind) {
      if (!value.stopping && now < value.deadline) {
        if (kind == LoopKind::ScorpionBayAutoRotate) value.start = now;
        value.deadline = Deadline(now, watchdog_ms); value.azimuth = az; value.gain = g; return;
      }
      value = {object, now, Deadline(now, watchdog_ms), 0, kind, false, {}, az, g, 0}; return;
    }
  }
  for (auto& value : loops_) {
    const std::uint64_t slot_fade = value.fade_ms ? value.fade_ms : LoopFadeMs(value.kind);
    if (value.kind == LoopKind::None || now >= value.deadline ||
        (value.stopping && now >= value.cutoff && now - value.cutoff >= slot_fade)) {
      value = {object, now, Deadline(now, watchdog_ms), 0, kind, false, {}, az, g, 0}; return;
    }
  }
  ++stats_.rejected;
}

void OnFootHaptics::RenewLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept {
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind && !value.stopping && now < value.deadline) {
      value.deadline = Deadline(now, watchdog_ms); return;
    }
  }
}

void OnFootHaptics::RenewLoopByKind(LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept {
  for (auto& value : loops_) {
    if (value.kind == kind && !value.stopping && now < value.deadline) {
      value.deadline = Deadline(now, watchdog_ms);
    }
  }
}

bool OnFootHaptics::StopLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t fade_ms) noexcept {
  for (auto& value : loops_) {
    if (value.object == object && value.kind == kind && !value.stopping) {
      if (!fade_ms) { value = {}; return true; }
      const auto frame = LoopValue(value, now);
      if (!HapticNonzero(frame)) { value = {}; return true; }
      value.stopping = true; value.cutoff = now; value.cutoff_value = frame;
      value.fade_ms = fade_ms;
      value.deadline = std::max(value.deadline, Deadline(now, fade_ms));
      return true;
    }
  }
  return false;
}

void OnFootHaptics::StopLoopByKind(LoopKind kind, std::uint64_t now, std::uint64_t fade_ms) noexcept {
  for (auto& value : loops_) {
    if (value.kind == kind && !value.stopping) {
      if (!fade_ms) { value = {}; continue; }
      const auto frame = LoopValue(value, now);
      if (!HapticNonzero(frame)) { value = {}; continue; }
      value.stopping = true; value.cutoff = now; value.cutoff_value = frame;
      value.fade_ms = fade_ms;
      value.deadline = std::max(value.deadline, Deadline(now, fade_ms));
    }
  }
}

void OnFootHaptics::SyncVitalsHeartbeat(std::uint64_t object, std::uint64_t now, bool effects_permitted) noexcept {
  const bool critical = vital_low_health_ || vital_low_oxygen_ || vital_bleeding_out_ || vital_health_alarm_;
  if (critical) {
    if (active_ && effects_permitted) StartLoop(object, LoopKind::LowVitalsHeartbeat, now, 30000);
  } else {
    StopLoopByKind(LoopKind::LowVitalsHeartbeat, now);
  }
}

void OnFootHaptics::ExpireSrvThrusters(std::uint64_t now) noexcept {
  if (now >= srv_vertical_until_) {
    srv_trigger_thruster_ = 0;
    srv_thruster_active_ = false;
  }
  if (now >= srv_pitch_until_) srv_pitch_thruster_ = 0;
  if (now >= srv_roll_until_) srv_roll_thruster_ = 0;
}

void OnFootHaptics::UpdateSrvThrusters(std::uint64_t object, std::uint32_t rtpc_id, float raw_value,
                                       std::uint64_t now, bool effects_permitted) noexcept {
  if (!active_ || !effects_permitted || PlayerDockedInShip()) {
    StopLoopByKind(LoopKind::SrvThrusters, now, 110);
    ResetSrvThrusters(false);
    return;
  }

  ExpireSrvThrusters(now);
  const std::uint64_t owner = ValidObject(object) ? object : 0;
  if (rtpc_id == odyssey::kRtpcSrvWheelsOnGround) {
    const float next_wheels = std::isfinite(raw_value) && raw_value > 0.0f ? raw_value : 0.0f;
    const bool next_grounded = next_wheels > 0.5f;
    const bool vert_on = srv_trigger_thruster_ > 0.0f;
    const bool att_on = !next_grounded &&
                        (std::fabs(srv_pitch_thruster_) > 0.0f || std::fabs(srv_roll_thruster_) > 0.0f);
    if (!vert_on && !att_on) {
      // Capture pre-touchdown cutoff_value before latching grounded so release fades smoothly.
      StopLoopByKind(LoopKind::SrvThrusters, now, 110);
      srv_wheels_on_ground_ = next_wheels;
      srv_wheels_on_ground_known_ = true;
      srv_thruster_active_ = false;
      return;
    }
    srv_wheels_on_ground_ = next_wheels;
    srv_wheels_on_ground_known_ = true;
    // Wheel telemetry never extends an existing thruster watchdog; it only activates a fresh
    // airborne loop when recent (< 1.2 s) pitch/roll input was held before lifting off.
    for (const auto& value : loops_) {
      if (value.kind == LoopKind::SrvThrusters && !value.stopping && now < value.deadline) return;
    }
    const auto until = next_grounded ? srv_vertical_until_ : SrvThrustersUntil();
    if (until > now) {
      bool updated = false;
      for (auto& value : loops_) {
        if (value.kind == LoopKind::SrvThrusters) {
          value = {owner, now, until, 0, LoopKind::SrvThrusters, false, {}, 0.0f, 1.0f, 0};
          updated = true;
          break;
        }
      }
      if (!updated) StartLoop(owner, LoopKind::SrvThrusters, now, until - now);
    }
    return;
  }

  float next_trig = srv_trigger_thruster_;
  float next_pitch = srv_pitch_thruster_;
  float next_roll = srv_roll_thruster_;
  if (rtpc_id == odyssey::kRtpcSrvTriggerThruster) {
    next_trig = NormalizeSrvTriggerThruster(raw_value);
    srv_vertical_until_ = next_trig ? Deadline(now, 1200) : 0;
  } else if (rtpc_id == odyssey::kRtpcSrvPitchThruster) {
    next_pitch = NormalizeSrvAttitudeThruster(raw_value);
    srv_pitch_until_ = next_pitch ? Deadline(now, 1200) : 0;
  } else if (rtpc_id == odyssey::kRtpcSrvRollThruster) {
    next_roll = NormalizeSrvAttitudeThruster(raw_value);
    srv_roll_until_ = next_roll ? Deadline(now, 1200) : 0;
  }

  const bool grounded = srv_wheels_on_ground_known_ && srv_wheels_on_ground_ > 0.5f;
  const bool vert_on = next_trig > 0.0f;
  const bool raw_att_on = std::fabs(next_pitch) > 0.0f || std::fabs(next_roll) > 0.0f;
  const bool any_on = vert_on || (!grounded && raw_att_on);
  if (!any_on) {
    // Capture cutoff_value from the live thruster state before updating so release fades smoothly.
    StopLoopByKind(LoopKind::SrvThrusters, now, 110);
    srv_trigger_thruster_ = next_trig;
    srv_pitch_thruster_ = next_pitch;
    srv_roll_thruster_ = next_roll;
    srv_thruster_active_ = false;
    return;
  }
  srv_trigger_thruster_ = next_trig;
  srv_pitch_thruster_ = next_pitch;
  srv_roll_thruster_ = next_roll;
  const auto until = grounded ? srv_vertical_until_ : SrvThrustersUntil();
  if (vert_on && !srv_thruster_active_) {
    if (Cue(now, 47, 150)) {
      PulseFor(owner, now, 85, {.32f, .20f, .08f, .08f}, 10, 20, Aspect::SrvThrusters);
      ++stats_.accepted;
    }
  }
  srv_thruster_active_ = vert_on;
  bool updated = false;
  for (auto& value : loops_) {
    if (value.kind == LoopKind::SrvThrusters) {
      if (!value.stopping && now < value.deadline) {
        if (owner) value.object = owner;
        value.deadline = until;
        updated = true;
        break;
      }
      value = {owner, now, until, 0, LoopKind::SrvThrusters, false, {}, 0.0f, 1.0f, 0};
      updated = true;
      break;
    }
  }
  if (!updated && until > now) StartLoop(owner, LoopKind::SrvThrusters, now, until - now);
}

void OnFootHaptics::PulseAt(std::uint64_t object, std::uint64_t now, std::uint64_t start, std::uint64_t duration,
                            HapticFrame peak, std::uint64_t attack, std::uint64_t plateau, Aspect aspect,
                            TriggerSlot trigger_slot) noexcept {
  if (!duration || !HapticNonzero(peak)) return;
  auto* slot = &pulses_[0];
  for (auto& value : pulses_) {
    if (value.end <= now) { slot = &value; break; }
    if (value.end < slot->end) slot = &value;
  }
  *slot = {object, start, Deadline(start, duration), peak, attack, plateau, aspect, trigger_slot};
}

void OnFootHaptics::PulseFor(std::uint64_t object, std::uint64_t now, std::uint64_t duration, HapticFrame peak,
                             std::uint64_t attack, std::uint64_t plateau, Aspect aspect,
                             TriggerSlot trigger_slot) noexcept {
  PulseAt(object, now, now, duration, peak, attack, plateau, aspect, trigger_slot);
}

void OnFootHaptics::DoubleTapFor(std::uint64_t object, std::uint64_t now, HapticFrame first, std::uint64_t first_ms,
                                 std::uint64_t gap_ms, HapticFrame second, std::uint64_t second_ms,
                                 std::uint64_t plateau, Aspect aspect,
                                 TriggerSlot trigger_slot) noexcept {
  PulseAt(object, now, now, first_ms, first, 0, plateau, aspect, trigger_slot);
  PulseAt(object, now, Deadline(Deadline(now, first_ms), gap_ms), second_ms, second, 0, plateau, aspect, trigger_slot);
}

OnFootHaptics::Aspect OnFootHaptics::LoopAspect(LoopKind kind) noexcept {
  switch (kind) {
    case LoopKind::ArcCutter: return Aspect::ArcCutter;
    case LoopKind::EnergyLink: return Aspect::EnergyLink;
    case LoopKind::AnalyserScan:
    case LoopKind::DataTransfer: return Aspect::ProfileAnalyser;
    case LoopKind::GeneticSample: return Aspect::GeneticSampler;
    case LoopKind::EBreach: return Aspect::EBreach;
    case LoopKind::LauncherLockon: return Aspect::Weapons;
    case LoopKind::ShieldRecharge: return Aspect::SuitShields;
    case LoopKind::LowVitalsHeartbeat: return Aspect::VitalsAndHeartbeat;
    case LoopKind::CzCapturing:
    case LoopKind::CzContested: return Aspect::ConflictZones;
    case LoopKind::Turbolift: return Aspect::Turbolift;
    case LoopKind::CausticBurn: return Aspect::CausticAndThargoid;
    case LoopKind::EscapePod: return Aspect::EscapePod;
    case LoopKind::FuelScoop: return Aspect::FuelScooping;
    case LoopKind::FsdSupercharge: return Aspect::FsdSupercharge;
    case LoopKind::CodexScan: return Aspect::CompositionScanner;
    case LoopKind::ManifestScan: return Aspect::ManifestScanner;
    case LoopKind::LimpetAttach:
    case LoopKind::MotherlodeScan: return Aspect::Limpets;
    case LoopKind::LimpetHatchBreaker: return Aspect::HatchBreakerAlarm;
    case LoopKind::ShipShieldBeam:
    case LoopKind::ShipShieldMultiBeam: return Aspect::ShipShieldImpacts;
    case LoopKind::SrvThrusters: return Aspect::SrvThrusters;
    case LoopKind::ScorpionWheelsStow:
    case LoopKind::ScorpionWheelsDeploy:
    case LoopKind::ScorpionBayAutoRotate:
    case LoopKind::ScorpionBayLift: return Aspect::ScorpionBoarding;
    case LoopKind::MiningRigDeployCharge:
    case LoopKind::MiningRigMechanism: return Aspect::RhinoMiningRig;
    default: return Aspect::None;
  }
}

TriggerSlot OnFootHaptics::LoopTriggerSlot(LoopKind kind) noexcept {
  switch (kind) {
    case LoopKind::ArcCutter:
    case LoopKind::EnergyLink:
    case LoopKind::AnalyserScan:
    case LoopKind::GeneticSample:
      return TriggerSlot::OnFootPrimary;
    case LoopKind::DataTransfer:
      return TriggerSlot::OnFootReload;
    case LoopKind::LauncherLockon:
      return TriggerSlot::OnFootAds;
    case LoopKind::CodexScan:
      return TriggerSlot::DssProbe;
    default:
      return TriggerSlot::None;
  }
}

float OnFootHaptics::EffectiveScale(Aspect aspect) const noexcept {
  const auto bound_aspect = [](float v) noexcept {
    return !std::isfinite(v) ? 1.0f : v <= 0.0f ? 0.0f : v >= 2.0f ? 2.0f : v;
  };
  const auto bound_group = [](float v) noexcept {
    return !std::isfinite(v) ? 1.0f : v <= 0.0f ? 0.0f : v >= 1.0f ? 1.0f : v;
  };
  const float onfoot = bound_group(scales_.onfoot_group_scale);
  const float space = bound_group(scales_.space_group_scale);
  const float srv = bound_group(scales_.srv_group_scale);
  const float shield = bound_group(scales_.ship_shield_group_scale);
  switch (aspect) {
    case Aspect::Footsteps: return onfoot * bound_aspect(scales_.footsteps);
    case Aspect::JumpTakeoff: return onfoot * bound_aspect(scales_.jump_takeoff);
    case Aspect::Landings: return onfoot * bound_aspect(scales_.landings);
    case Aspect::HardLandings: return onfoot * bound_aspect(scales_.hard_landings);
    case Aspect::CrouchAndFlora: return onfoot * bound_aspect(scales_.crouch_and_flora);
    case Aspect::Jetpack: return onfoot * bound_aspect(scales_.jetpack);
    case Aspect::Turbolift: return onfoot * bound_aspect(scales_.turbolift);
    case Aspect::Weapons: return onfoot * bound_aspect(scales_.weapons);
    case Aspect::WeaponHandling: return onfoot * bound_aspect(scales_.weapon_handling);
    case Aspect::Melee: return onfoot * bound_aspect(scales_.melee);
    case Aspect::Grenades: return onfoot * bound_aspect(scales_.grenades);
    case Aspect::NearbyExplosions: return onfoot * bound_aspect(scales_.nearby_explosions);
    case Aspect::BulletWhizzbys: return onfoot * bound_aspect(scales_.bullet_whizzbys);
    case Aspect::IncomingDamage: return onfoot * bound_aspect(scales_.incoming_damage);
    case Aspect::SuitShields: return onfoot * bound_aspect(scales_.suit_shields);
    case Aspect::HitConfirmations: return onfoot * bound_aspect(scales_.hit_confirmations);
    case Aspect::ArcCutter: return onfoot * bound_aspect(scales_.arc_cutter);
    case Aspect::EnergyLink: return onfoot * bound_aspect(scales_.energy_link);
    case Aspect::ProfileAnalyser: return onfoot * bound_aspect(scales_.profile_analyser);
    case Aspect::GeneticSampler: return onfoot * bound_aspect(scales_.genetic_sampler);
    case Aspect::EBreach: return onfoot * bound_aspect(scales_.ebreach);
    case Aspect::VitalsAndHeartbeat: return onfoot * bound_aspect(scales_.vitals_and_heartbeat);
    case Aspect::VisorAndAirlock: return onfoot * bound_aspect(scales_.visor_and_airlock);
    case Aspect::PickupsAndUI: return onfoot * bound_aspect(scales_.pickups_and_ui);
    case Aspect::ConflictZones: return onfoot * bound_aspect(scales_.conflict_zones);
    case Aspect::ShipShieldImpacts: return shield * bound_aspect(scales_.ship_shield_impacts);
    case Aspect::FuelScooping: return space * bound_aspect(scales_.fuel_scooping);
    case Aspect::FsdSupercharge: return space * bound_aspect(scales_.fsd_supercharge);
    case Aspect::SurfaceScannerDSS: return space * bound_aspect(scales_.surface_scanner_dss);
    case Aspect::SystemScannerFSS: return space * bound_aspect(scales_.system_scanner_fss);
    case Aspect::CompositionScanner: return space * bound_aspect(scales_.composition_scanner);
    case Aspect::ManifestScanner: return space * bound_aspect(scales_.manifest_scanner);
    case Aspect::LimpetContact:
    case Aspect::Limpets: return space * bound_aspect(scales_.limpets);
    case Aspect::HatchBreakerAlarm: return space * bound_aspect(scales_.hatch_breaker_alarm);
    case Aspect::Interdiction: return space * bound_aspect(scales_.interdiction);
    case Aspect::CausticAndThargoid: return space * bound_aspect(scales_.caustic_and_thargoid);
    case Aspect::EscapePod: return space * bound_aspect(scales_.escape_pod);
    case Aspect::ScarabTurret: return srv * bound_aspect(scales_.scarab_turret);
    case Aspect::ScorpionTurret: return srv * bound_aspect(scales_.scorpion_turret);
    case Aspect::ScorpionMissile: return srv * bound_aspect(scales_.scorpion_missile);
    case Aspect::SrvThrusters: return srv * bound_aspect(scales_.srv_thrusters);
    case Aspect::SrvCargoScoop: return srv * bound_aspect(scales_.srv_cargo_scoop);
    case Aspect::SrvShields: return srv * bound_aspect(scales_.srv_shields);
    case Aspect::ScorpionBoarding: return srv * bound_aspect(scales_.scorpion_boarding);
    case Aspect::RhinoMiningRig: return srv * bound_aspect(scales_.rhino_mining_rig);
    case Aspect::None:
    default:
      return onfoot;
  }
}

bool OnFootHaptics::Cue(std::uint64_t now, unsigned group, std::uint64_t min_interval_ms) noexcept {
  if (group >= last_cue_.size()) return true;
  if (cue_seen_[group] && (now < last_cue_[group] || now - last_cue_[group] < min_interval_ms)) {
    ++stats_.duplicate_cues; return false;
  }
  cue_seen_[group] = true; last_cue_[group] = now; return true;
}

void OnFootHaptics::HandleGlobalParameter(const OnFootInput& input, bool effects_permitted) noexcept {
  const auto now = input.milliseconds;
  if (input.id == odyssey::kRtpcShieldProp) {
    global_shield_prop_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleShieldProp]);
  } else if (input.id == odyssey::kRtpcLockonProp) {
    global_lockon_prop_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleLockonProp]);
  } else if (input.id == odyssey::kRtpcAgzGlitch) {
    if (active_ && effects_permitted && !PlayerDockedInShip() && input.value > 0.5f && Cue(now, 26, 400)) {
      PulseFor(0, now, 180, {.16f, .30f, .10f, .10f}, 0, 20, Aspect::CausticAndThargoid);
      ++stats_.accepted;
    }
  } else if (input.id == odyssey::kRtpcScoopingRate) {
    scooping_rate_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleScoopingRate]);
    if (scooping_rate_ > 0.01f) RenewLoopByKind(LoopKind::FuelScoop, now, 60000);
  } else if (input.id == odyssey::kRtpcCodexScanProgress) {
    codex_scan_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCodexScan]);
    if (codex_scan_progress_ > 0.0f) RenewLoopByKind(LoopKind::CodexScan, now, 12000);
  } else if (input.id == odyssey::kRtpcManifestScanProgress) {
    manifest_scan_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleManifestScan]);
    if (manifest_scan_progress_ > 0.0f || (manifest_scan_out_of_range_ && input.value >= 0.0f))
      RenewLoopByKind(LoopKind::ManifestScan, now, 30000);
  } else if (input.id == odyssey::kRtpcCzCaptureProgress) {
    cz_capture_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCzCapture]);
  } else if (input.id == odyssey::kRtpcCausticStrength) {
    caustic_strength_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCausticStrength]);
    if (caustic_strength_ <= 0.001f) StopLoopByKind(LoopKind::CausticBurn, now, 100);
    else RenewLoopByKind(LoopKind::CausticBurn, now, 30000);
  } else if (input.id == odyssey::kRtpcHumanoidOxygenProp) {
    oxygen_prop_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleOxygenProp]);
  } else if (input.id == odyssey::kRtpcSpaceshipSizeSelf) {
    ship_size_ = input.value > 0.5f ? input.value : 0.0f;
    if (ship_size_ == 0.0f) {
      ship_shield_known_ = false;
      ship_shield_percent_scale_ = false;
      ship_shield_strength_ = 1.0f;
    }
  } else if (input.id == odyssey::kRtpcShieldStrengthSelf) {
    if (input.value > 1.5f) ship_shield_percent_scale_ = true;
    ship_shield_strength_ = ship_shield_percent_scale_
        ? ClampUnit(input.value / 100.0f) : ClampUnit(input.value);
    ship_shield_known_ = true;
  } else if (input.id == odyssey::kRtpcProgressDroneTask) {
    drone_task_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleDroneTask]);
    if (drone_task_progress_ > 0.0f) {
      RenewLoopByKind(LoopKind::LimpetAttach, now, 60000);
      RenewLoopByKind(LoopKind::LimpetHatchBreaker, now, 60000);
    }
  } else if (input.id == odyssey::kRtpcProspectorMotherlodeProp) {
    motherlode_scan_prop_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleMotherlodeScan]);
    if (motherlode_scan_prop_ > 0.0f) RenewLoopByKind(LoopKind::MotherlodeScan, now, 12000);
  } else if (input.id == odyssey::kRtpcSrvTriggerThruster ||
             input.id == odyssey::kRtpcSrvPitchThruster ||
             input.id == odyssey::kRtpcSrvRollThruster ||
             input.id == odyssey::kRtpcSrvWheelsOnGround) {
    UpdateSrvThrusters(0, input.id, input.value, now, effects_permitted);
  }
}

void OnFootHaptics::HandleState(const OnFootInput& input, bool effects_permitted) noexcept {
  if (input.result != 1) return;
  if (input.id == odyssey::kStPlayerLocation) {
    player_location_ = input.state;
    if (PlayerDockedInShip()) ClearDockedLoops(input.milliseconds);
    return;
  }
  if (input.id == odyssey::kStOnFootLocation) {
    location_state_ = input.state;
    if (input.state == odyssey::kStNotOnFoot) {
      vital_low_health_ = false; vital_low_oxygen_ = false;
      vital_bleeding_out_ = false; vital_health_alarm_ = false;
      held_ = {}; jetpacks_ = {};
      for (auto& actor : actors_) {
        actor.locomotion_known = false;
        actor.locomotion = 0.0f;
        actor.analyser_trigger_held = false;
        actor.analyser_analysis_in_progress = false;
        actor.analyser_steal_in_progress = false;
        actor.analyser_progress = 0.0f;
      }
      for (auto& loop : loops_) {
        if (loop.kind == LoopKind::Turbolift || loop.kind == LoopKind::LowVitalsHeartbeat ||
            loop.kind == LoopKind::CzCapturing || loop.kind == LoopKind::CzContested ||
            loop.kind == LoopKind::ShieldRecharge ||
            loop.kind == LoopKind::DataTransfer || loop.kind == LoopKind::AnalyserScan ||
            loop.kind == LoopKind::EBreach || loop.kind == LoopKind::LauncherLockon ||
            loop.kind == LoopKind::ArcCutter || loop.kind == LoopKind::EnergyLink ||
            loop.kind == LoopKind::GeneticSample)
          loop = {};
      }
    } else if (input.state != 0) {
      StopLoopByKind(LoopKind::CausticBurn, input.milliseconds, 100);
      StopLoopByKind(LoopKind::FuelScoop, input.milliseconds, 100);
      StopLoopByKind(LoopKind::FsdSupercharge, input.milliseconds, 100);
      StopLoopByKind(LoopKind::CodexScan, input.milliseconds, 80);
      StopLoopByKind(LoopKind::LimpetAttach, input.milliseconds, 80);
      StopLoopByKind(LoopKind::LimpetHatchBreaker, input.milliseconds, 80);
      StopLoopByKind(LoopKind::MotherlodeScan, input.milliseconds, 80);
      StopLoopByKind(LoopKind::ShipShieldBeam, input.milliseconds, 60);
      StopLoopByKind(LoopKind::ShipShieldMultiBeam, input.milliseconds, 60);
      StopLoopByKind(LoopKind::SrvThrusters, input.milliseconds, 110);
      StopLoopByKind(LoopKind::ScorpionWheelsStow, input.milliseconds, 90);
      StopLoopByKind(LoopKind::ScorpionWheelsDeploy, input.milliseconds, 90);
      StopLoopByKind(LoopKind::ScorpionBayAutoRotate, input.milliseconds, 60);
      StopLoopByKind(LoopKind::ScorpionBayLift, input.milliseconds, 90);
      StopLoopByKind(LoopKind::MiningRigDeployCharge, input.milliseconds, 60);
      StopLoopByKind(LoopKind::MiningRigMechanism, input.milliseconds, 80);
      StopLoopByKind(LoopKind::ManifestScan, input.milliseconds, 80);
      manifest_scan_progress_ = 0.0f; manifest_scan_out_of_range_ = false;
      ResetSrvThrusters(true);
      rig_deploy_bar_seen_ = false;
      ClearTelemetryTransientState(true);
    }
    return;
  }
  if (input.id == odyssey::kStOnFootDeath || input.id == odyssey::kStOnFootDeathSlow) {
    const bool entering_death = IsDeathStateValue(input.state) && !IsDeathStateValue(death_state_);
    death_state_ = input.state;
    if (IsDeathStateValue(input.state)) {
      held_ = {}; jetpacks_ = {}; loops_ = {};
      if (entering_death) pulses_ = {};
      for (auto& actor : actors_) {
        actor.locomotion_known = false;
        actor.locomotion = 0.0f;
        actor.analyser_trigger_held = false;
        actor.analyser_analysis_in_progress = false;
        actor.analyser_steal_in_progress = false;
        actor.analyser_progress = 0.0f;
      }
      vital_low_health_ = false; vital_low_oxygen_ = false;
      vital_bleeding_out_ = false; vital_health_alarm_ = false;
      ResetSrvThrusters(true);
      rig_deploy_bar_seen_ = false;
      manifest_scan_progress_ = 0.0f; manifest_scan_out_of_range_ = false;
      ClearTelemetryTransientState(true);
      if (entering_death && active_ && effects_permitted && Cue(input.milliseconds, 24, 250)) {
        PulseFor(0, input.milliseconds, 340, {.85f, .50f, 0, 0}, 12, 45, Aspect::VitalsAndHeartbeat);
        ++stats_.accepted;
      }
    }
    return;
  }
  if (input.id == odyssey::kStPlayerVesselShutdown) {
    const bool entering_shutdown = input.state == odyssey::kStShutDown && vessel_shutdown_state_ != odyssey::kStShutDown;
    vessel_shutdown_state_ = input.state;
    if (input.state == odyssey::kStShutDown) {
      StopLoopByKind(LoopKind::FuelScoop, input.milliseconds, 100);
      StopLoopByKind(LoopKind::FsdSupercharge, input.milliseconds, 100);
      StopLoopByKind(LoopKind::CodexScan, input.milliseconds, 80);
      StopLoopByKind(LoopKind::ManifestScan, input.milliseconds, 80);
      manifest_scan_progress_ = 0.0f; manifest_scan_out_of_range_ = false;
      StopLoopByKind(LoopKind::LimpetAttach, input.milliseconds, 80);
      StopLoopByKind(LoopKind::LimpetHatchBreaker, input.milliseconds, 80);
      StopLoopByKind(LoopKind::MotherlodeScan, input.milliseconds, 80);
      StopLoopByKind(LoopKind::ShipShieldBeam, input.milliseconds, 60);
      StopLoopByKind(LoopKind::ShipShieldMultiBeam, input.milliseconds, 60);
      StopLoopByKind(LoopKind::SrvThrusters, input.milliseconds, 110);
      StopLoopByKind(LoopKind::ScorpionWheelsStow, input.milliseconds, 90);
      StopLoopByKind(LoopKind::ScorpionWheelsDeploy, input.milliseconds, 90);
      StopLoopByKind(LoopKind::ScorpionBayAutoRotate, input.milliseconds, 60);
      StopLoopByKind(LoopKind::ScorpionBayLift, input.milliseconds, 90);
      StopLoopByKind(LoopKind::MiningRigDeployCharge, input.milliseconds, 60);
      StopLoopByKind(LoopKind::MiningRigMechanism, input.milliseconds, 80);
      ResetSrvThrusters(true);
      rig_deploy_bar_seen_ = false;
      ClearTelemetryTransientState(true);
    }
    if (entering_shutdown && active_ && effects_permitted) {
      if (Cue(input.milliseconds, 25, 250)) {
        PulseFor(0, input.milliseconds, 440, {.50f, .66f, .28f, .28f}, 15, 50, Aspect::CausticAndThargoid);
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

  // Proximity stop cues require a valid playing instance and either an exact
  // active owner match or verified close sibling proximity (<= 8 m), so
  // failed posts or unrelated distant elevators/ports cannot cancel player loops.
  if (input.id == odyssey::kEvEbreachStop) {
    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
    if (!StopLoop(input.object, LoopKind::EBreach, now)) {
      if (!local_self && (effective_dist < 0.0f || effective_dist > 8.0f)) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::EBreach, now);
    }
    ++stats_.accepted; return true;
  }
  if (odyssey::IsTurboliftStopEvent(input.id)) {
    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
    if (!StopLoop(input.object, LoopKind::Turbolift, now, 280)) {
      if (effective_dist < 0.0f || effective_dist > 8.0f) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::Turbolift, now, 280);
    }
    ++stats_.accepted; return true;
  }

  // Frag grenade detonation (4286220660, live-verified) — inverse-square blast (d_half=6 m, R_max=25 m)
  if (input.id == odyssey::kEvGrenadeFragDetonate) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const auto peak = BlastAttenuate({.85f, .72f, .34f, .34f}, effective_dist, 6.0f, 25.0f, input.azimuth, true);
    if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
    if (Cue(now, 11, 40)) {
      PulseFor(input.object, now, 520, peak, 12, 50, Aspect::Grenades);
      ++stats_.accepted;
    }
    return true;
  }

  // Shield Disruptor (EMP) grenade detonation (3509321062, live-verified) — inverse-square dual-wave (d_half=4.5 m, R_max=18 m)
  if (input.id == odyssey::kEvGrenadeEmpDetonate) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const auto p1 = BlastAttenuate({.38f, .72f, .34f, .34f}, effective_dist, 4.5f, 18.0f, input.azimuth, true);
    if (!HapticNonzero(p1)) { ++stats_.rejected; return true; }
    if (Cue(now, 11, 40)) {
      const auto p2 = BlastAttenuate({.22f, .52f, .22f, .22f}, effective_dist, 4.5f, 18.0f, input.azimuth, true);
      PulseAt(input.object, now, now, 240, p1, 8, 35, Aspect::Grenades);
      PulseAt(input.object, now, now + 180, 300, p2, 10, 25, Aspect::Grenades);
      ++stats_.accepted;
    }
    return true;
  }

  // Close live grenade fuse tick (< 6 m)
  if (odyssey::IsGrenadeFuseLoop(input.id)) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const auto peak = SpatialAttenuate({.08f, .16f, 0, 0}, effective_dist, 6.0f, input.azimuth, true);
    if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
    if (Cue(now, 13, 180)) { PulseFor(input.object, now, 50, peak, 0, 20, Aspect::Grenades); ++stats_.accepted; }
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

  // Turbolift cabin travel verified via live concourse->hangar trace (1615066377 only;
  // proximity <= 4.5 m & SocialSpace/Hangar, 7.5 s watchdog, stopped on chime/door open).
  if (odyssey::IsTurboliftStartEvent(input.id)) {
    const bool in_concourse_or_hangar = (location_state_ == 0 || location_state_ == odyssey::kStSocialSpace ||
                                         location_state_ == odyssey::kStHangar);
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship ||
        !in_concourse_or_hangar || effective_dist < 0.0f || effective_dist > 4.5f) {
      ++stats_.rejected; return true;
    }
    StartLoop(input.object, LoopKind::Turbolift, now, 7500);
    ++stats_.accepted; return true;
  }

  // MEV Rhino Mining Rig deploy/eject, unpack & retract/pack (3D-positioned scarab_self/other)
  if (input.id == odyssey::kEvMiningRigSpawned ||
      input.id == odyssey::kEvMiningRigUnpackStart || input.id == odyssey::kEvMiningRigUnpackStop ||
      input.id == odyssey::kEvMiningRigPackStart || input.id == odyssey::kEvMiningRigPackStop) {
    const auto rig_gain = [&]() noexcept -> float {
      if (actor && actor->attached) return 1.0f;
      if (input.distance >= 0.0f && std::isfinite(input.distance)) {
        if (input.distance > 30.0f) return 0.0f;
        if (input.distance <= 10.0f) return 1.0f;
        return std::pow((30.0f - input.distance) / 20.0f, 1.4f);
      }
      return 0.0f;
    };
    if (input.id == odyssey::kEvMiningRigSpawned) {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      float gain = rig_gain();
      if (gain <= 0.0f && input.distance < 0.0f && rig_deploy_bar_seen_ &&
          now >= last_rig_deploy_bar_ms_ && (now - last_rig_deploy_bar_ms_) <= 2500) {
        gain = 1.0f;
      }
      if (gain <= 0.005f) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::MiningRigDeployCharge, now);
      if (Cue(now, 48, 500)) {
        // 3-stage signature "eject & plop down quickly" feel:
        // 1) Crisp pneumatic clamp release / eject snap (0..55 ms)
        // 2) Brief 50 ms free-fall gap -> heavy ground plop / thud (105..285 ms)
        // 3) Damped chassis/rig settle (285..365 ms)
        PulseAt(input.object, now, now, 55, ScaleGain({.26f, .40f, .28f, .28f}, gain), 0, 20, Aspect::RhinoMiningRig);
        PulseAt(input.object, now, now + 105, 180, ScaleGain({.56f, .28f, .18f, .18f}, gain), 8, 45, Aspect::RhinoMiningRig);
        PulseAt(input.object, now, now + 285, 80, ScaleGain({.20f, .09f, .05f, .05f}, gain), 0, 15, Aspect::RhinoMiningRig);
        ++stats_.accepted;
      }
      return true;
    }
    if (input.id == odyssey::kEvMiningRigUnpackStart) {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      const float gain = rig_gain();
      if (gain <= 0.005f) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::MiningRigMechanism, now, 4000, 0.0f, gain);
      ++stats_.accepted;
      return true;
    }
    if (input.id == odyssey::kEvMiningRigUnpackStop) {
      if (explicitly_non_player || !input.playing) { ++stats_.rejected; return true; }
      const float gain = rig_gain();
      const bool stopped_owner = StopLoop(input.object, LoopKind::MiningRigMechanism, now, 80);
      if (!stopped_owner && gain > 0.005f) StopLoopByKind(LoopKind::MiningRigMechanism, now, 80);
      if (active_ && !docked_in_ship && gain > 0.005f && Cue(now, 49, 150)) {
        PulseFor(input.object, now, 150, ScaleGain({.42f, .26f, .18f, .18f}, gain), 0, 30, Aspect::RhinoMiningRig);
        ++stats_.accepted;
      } else if (stopped_owner) {
        ++stats_.accepted;
      } else {
        ++stats_.rejected;
      }
      return true;
    }
    if (input.id == odyssey::kEvMiningRigPackStart) {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      const float gain = rig_gain();
      if (gain <= 0.005f) { ++stats_.rejected; return true; }
      if (Cue(now, 50, 150)) {
        PulseFor(input.object, now, 110, ScaleGain({.26f, .34f, .24f, .24f}, gain), 0, 25, Aspect::RhinoMiningRig);
      }
      StartLoop(input.object, LoopKind::MiningRigMechanism, now, 4000, 0.0f, gain);
      ++stats_.accepted;
      return true;
    }
    // kEvMiningRigPackStop
    if (explicitly_non_player || !input.playing) { ++stats_.rejected; return true; }
    const float gain = rig_gain();
    const bool stopped_owner = StopLoop(input.object, LoopKind::MiningRigMechanism, now, 80);
    if (!stopped_owner && gain > 0.005f) StopLoopByKind(LoopKind::MiningRigMechanism, now, 80);
    if (active_ && !docked_in_ship && gain > 0.005f && Cue(now, 51, 150)) {
      PulseFor(input.object, now, 170, ScaleGain({.48f, .36f, .28f, .28f}, gain), 8, 35, Aspect::RhinoMiningRig);
      ++stats_.accepted;
    } else if (stopped_owner) {
      ++stats_.accepted;
    } else {
      ++stats_.rejected;
    }
    return true;
  }

  // Generic spatial explosion / debris / bounce / whizzby / port sparks / panel / Titan / Limpet events
  odyssey::SpatialCueSpec spec{};
  if (odyssey::MatchSpatialExplosionOrWorldEvent(input.id, spec)) {
    if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || effective_dist < 0.0f) {
      ++stats_.rejected; return true;
    }
    const float pan_depth = (input.id == 1774258569u) ? 0.65f : 0.30f;  // sharper L/R pan on bullet whizzbys
    auto peak = (spec.half_dist_m > 0.0f)
        ? BlastAttenuate(spec.peak, effective_dist, spec.half_dist_m, spec.max_radius_m, input.azimuth, spec.stereo_pan, pan_depth)
        : SpatialAttenuate(spec.peak, effective_dist, spec.max_radius_m, input.azimuth, spec.stereo_pan, pan_depth);
    if (input.id == 2595013081u) {
      // Scale LaunchLimpet gently by hull mass so small ships feel a tighter bay kick than huge ships.
      peak = ScaleGain(peak, ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f, 0.25f, 0.72f, 1.12f));
    }
    if (!HapticNonzero(peak)) { ++stats_.rejected; return true; }
    Aspect spatial_aspect = Aspect::NearbyExplosions;
    if (spec.cue_group == 12 || spec.cue_group == 13) spatial_aspect = Aspect::Grenades;
    else if (spec.cue_group == 15) spatial_aspect = Aspect::EnergyLink;
    else if (spec.cue_group == 16) spatial_aspect = Aspect::ArcCutter;
    else if (spec.cue_group == 17) spatial_aspect = Aspect::BulletWhizzbys;
    else if (spec.cue_group == 18) spatial_aspect = Aspect::CausticAndThargoid;
    else if (spec.cue_group == 33) spatial_aspect = Aspect::Limpets;
    if (Cue(now, spec.cue_group, 35)) {
      PulseFor(input.object, now, spec.duration_ms, peak, spec.attack_ms, spec.plateau_ms, spatial_aspect);
      ++stats_.accepted;
    }
    return true;
  }
  return false;
}

bool OnFootHaptics::HandleSpaceOrGlobalPost(const OnFootInput& input, Actor* actor) noexcept {
  const auto now = input.milliseconds;
  const bool explicitly_non_player = actor && actor->attached_known && !actor->attached;
  const bool docked_in_ship = PlayerDockedInShip();
  const bool docked_in_orbital_bay = PlayerDockedInOrbitalBay();

  // Supercruise exit / hyperspace jump cleans up space supercruise & limpet loops.
  if (input.id == odyssey::kEvHyperdriveJump || input.id == odyssey::kEvSupercruiseManualExit) {
    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
    StopLoopByKind(LoopKind::FuelScoop, now, 120);
    StopLoopByKind(LoopKind::FsdSupercharge, now, 140);
    StopLoopByKind(LoopKind::ManifestScan, now, 80);
    manifest_scan_progress_ = 0.0f;
    manifest_scan_out_of_range_ = false;
    if (input.id == odyssey::kEvHyperdriveJump) {
      StopLoopByKind(LoopKind::LimpetAttach, now, 80);
      StopLoopByKind(LoopKind::LimpetHatchBreaker, now, 80);
      StopLoopByKind(LoopKind::MotherlodeScan, now, 80);
      StopLoopByKind(LoopKind::ShipShieldBeam, now, 60);
      StopLoopByKind(LoopKind::ShipShieldMultiBeam, now, 60);
    }
    return true;
  }

  // Caustic cockpit hull burn (ship cockpit emitter: attached=1 or local cockpit inside=1)
  if (input.id == odyssey::kEvCausticStart) {
    const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
    if (!input.playing || !active_ || !cockpit_local) { ++stats_.rejected; return true; }
    StartLoop(input.object, LoopKind::CausticBurn, now, 30000);
    ++stats_.accepted; return true;
  }
  if (input.id == odyssey::kEvCausticStop) {
    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
    if (!StopLoop(input.object, LoopKind::CausticBurn, now, 100)) {
      const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
      if (!cockpit_local) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CausticBurn, now, 100);
    }
    ++stats_.accepted; return true;
  }

  // Thargoid shutdown field glitch on player vessel
  if (input.id == odyssey::kEvVesselShutdownGlitch) {
    const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
    if (!input.playing || !active_ || !cockpit_local) { ++stats_.rejected; return true; }
    if (Cue(now, 25, 250)) {
      PulseFor(input.object, now, 520, {.50f, .66f, .28f, .28f}, 18, 60, Aspect::CausticAndThargoid);
      ++stats_.accepted;
    }
    return true;
  }

  // Titan death explosion stop events (keep cleanly acknowledged)
  if (input.id == odyssey::kEvTitanDeathLargeStop || input.id == odyssey::kEvTitanDeathMedStop) {
    return true;
  }

  // Fleet Carrier / Station Escape Pod launch sequence (dedicated player sequence emitter)
  if (input.id == odyssey::kEvEscapePodStart) {
    if (!input.playing || !active_ || explicitly_non_player) { ++stats_.rejected; return true; }
    PulseFor(input.object, now, 380, {.68f, .50f, .18f, .18f}, 18, 55, Aspect::EscapePod);
    StartLoop(input.object, LoopKind::EscapePod, now, 20000);
    ++stats_.accepted; return true;
  }
  if (input.id == odyssey::kEvEscapePodStop) {
    if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
    StopLoopByKind(LoopKind::EscapePod, now, 100);
    ++stats_.accepted; return true;
  }

  // Detailed Surface Scanner (DSS / gui_saa — strictly local player UI)
  switch (input.id) {
    case odyssey::kEvSaaFireProbe:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 34, 40)) { PulseFor(input.object, now, 110, {.14f, .24f, 0, .30f}, 0, 20, Aspect::SurfaceScannerDSS, TriggerSlot::DssProbe); ++stats_.accepted; }
      return true;
    case odyssey::kEvSaaRingScanImpact:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 34, 40)) { PulseFor(input.object, now, 260, {.22f, .18f, .10f, .10f}, 30, 50, Aspect::SurfaceScannerDSS); ++stats_.accepted; }
      return true;
    case odyssey::kEvSaaReload:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 34, 40)) { PulseFor(input.object, now, 55, {.05f, .12f, .14f, 0}, 0, 20, Aspect::SurfaceScannerDSS, TriggerSlot::DssProbe); ++stats_.accepted; }
      return true;
    case odyssey::kEvDssComplete:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 34, 100)) {
        PulseAt(input.object, now, now, 110, {.16f, .20f, .10f, .10f}, 12, 25, Aspect::SurfaceScannerDSS);
        PulseAt(input.object, now, now + 160, 180, {.24f, .28f, .14f, .14f}, 18, 40, Aspect::SurfaceScannerDSS);
        ++stats_.accepted;
      }
      return true;

    // Full Spectrum System Scanner (FSS / supercruise — strictly local player UI)
    case odyssey::kEvFssZoomInFull:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 35, 40)) { PulseFor(input.object, now, 110, {.14f, .18f, .08f, .08f}, 15, 25, Aspect::SystemScannerFSS); ++stats_.accepted; }
      return true;
    case odyssey::kEvFssZoomInFractional:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 35, 35)) { PulseFor(input.object, now, 70, {.08f, .12f, 0, 0}, 0, 20, Aspect::SystemScannerFSS); ++stats_.accepted; }
      return true;
    case odyssey::kEvFssZoomOutFull:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 35, 40)) { PulseFor(input.object, now, 85, {.12f, .08f, 0, 0}, 0, 20, Aspect::SystemScannerFSS); ++stats_.accepted; }
      return true;
    case odyssey::kEvFssTunedReticule:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 35, 40)) { PulseFor(input.object, now, 45, {0, .12f, .06f, .06f}, 0, 20, Aspect::SystemScannerFSS); ++stats_.accepted; }
      return true;

    // Fuel Scooping (SupercruiseAudioSelf)
    case odyssey::kEvFuelScoopStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 36, 120)) { PulseFor(input.object, now, 180, {.16f, .10f, 0, 0}, 40, 30, Aspect::FuelScooping); ++stats_.accepted; }
      return true;
    case odyssey::kEvFuelReplenishStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::FuelScoop, now, 60000);
      ++stats_.accepted; return true;
    case odyssey::kEvFuelReplenishStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::FuelScoop, now, 120);
      ++stats_.accepted; return true;
    case odyssey::kEvFuelTankFull:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::FuelScoop, now);
      if (active_ && !docked_in_ship && Cue(now, 36, 120)) {
        PulseFor(input.object, now, 120, {.12f, .18f, .08f, .08f}, 0, 25, Aspect::FuelScooping);
        ++stats_.accepted;
      }
      return true;

    // Neutron / White Dwarf FSD Supercharge (SupercruiseAudioSelf)
    case odyssey::kEvFsdSuperchargeStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::FsdSupercharge, now, 30000);
      ++stats_.accepted; return true;
    case odyssey::kEvFsdSuperchargeStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::FsdSupercharge, now, 140);
      ++stats_.accepted; return true;

    // Composition Scanner (ship & SRV interior)
    case odyssey::kEvCodexScanStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::CodexScan, now, 12000);
      ++stats_.accepted; return true;
    case odyssey::kEvCodexScanStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CodexScan, now, 80);
      ++stats_.accepted; return true;
    case odyssey::kEvCodexScanSuccess:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CodexScan, now);
      if (active_ && !docked_in_ship && Cue(now, 37, 80)) {
        PulseFor(input.object, now, 140, {.12f, .20f, .10f, .10f}, 0, 25, Aspect::CompositionScanner);
        ++stats_.accepted;
      }
      return true;

    // Incoming Cargo Manifest Scan & Manifest Scan Neutraliser Jam-Success
    // (Law & Disorder 4.5.0.0 / 337337 MainData cockpit HUD emitter: 0x4225260 / 0x4231de0)
    case odyssey::kEvManifestScanLoop:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      manifest_scan_out_of_range_ = false;
      manifest_scan_progress_ = 0.0f;
      StartLoop(input.object, LoopKind::ManifestScan, now, 30000);
      ++stats_.accepted;
      return true;
    case odyssey::kEvManifestScanOutOfRangeStart:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      manifest_scan_out_of_range_ = true;
      RenewLoopByKind(LoopKind::ManifestScan, now, 30000);
      if (active_ && !docked_in_ship && Cue(now, 56, 80)) {
        PulseFor(input.object, now, 65, {.06f, .14f, 0, 0}, 0, 20, Aspect::ManifestScanner);
      }
      ++stats_.accepted;
      return true;
    case odyssey::kEvManifestScanOutOfRangeStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      manifest_scan_out_of_range_ = false;
      RenewLoopByKind(LoopKind::ManifestScan, now, 30000);
      if (active_ && !docked_in_ship && Cue(now, 56, 80)) {
        PulseFor(input.object, now, 55, {.08f, .12f, 0, 0}, 0, 20, Aspect::ManifestScanner);
      }
      ++stats_.accepted;
      return true;
    case odyssey::kEvManifestScanComplete:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::ManifestScan, now);
      manifest_scan_out_of_range_ = false;
      manifest_scan_progress_ = 0.0f;
      if (active_ && !docked_in_ship && Cue(now, 57, 80)) {
        DoubleTapFor(input.object, now, {.22f, .28f, .12f, .12f}, 75, 55,
                     {.26f, .32f, .14f, .14f}, 110, 25, Aspect::ManifestScanner);
      }
      ++stats_.accepted;
      return true;
    case odyssey::kEvManifestScanEvaded:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::ManifestScan, now, 80);
      manifest_scan_out_of_range_ = false;
      manifest_scan_progress_ = 0.0f;
      if (active_ && !docked_in_ship && Cue(now, 57, 80)) {
        PulseFor(input.object, now, 110, {.10f, .14f, .04f, .04f}, 0, 20, Aspect::ManifestScanner);
      }
      ++stats_.accepted;
      return true;
    case odyssey::kEvManifestJamSuccess:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::ManifestScan, now);
      manifest_scan_out_of_range_ = false;
      manifest_scan_progress_ = 0.0f;
      if (active_ && !docked_in_ship && Cue(now, 57, 80)) {
        DoubleTapFor(input.object, now, {.16f, .34f, .14f, .14f}, 70, 50,
                     {.14f, .24f, .10f, .10f}, 120, 25, Aspect::ManifestScanner);
      }
      ++stats_.accepted;
      return true;

    // Interdiction Resolution (SupercruiseAudioSelf)
    case odyssey::kEvInterdictionCapture:
    case odyssey::kEvInterdictionFail:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::FuelScoop, now, 80);
      StopLoopByKind(LoopKind::FsdSupercharge, now, 80);
      if (!active_ || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 38, 150)) { PulseFor(input.object, now, 380, {.70f, .56f, .26f, .26f}, 15, 50, Aspect::Interdiction); ++stats_.accepted; }
      return true;
    case odyssey::kEvInterdictionSuccess:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 38, 150)) { PulseFor(input.object, now, 220, {.32f, .28f, .14f, .14f}, 12, 35, Aspect::Interdiction); ++stats_.accepted; }
      return true;

    // Crime / Bounty HUD popup notification (`bounty_incured`) stays intentionally silent.

    // Collector Limpet cargo delivery into player's own cargo bay (ShipAudio, hull-size scaled)
    case odyssey::kEvLimpetDeliverCanister: {
      const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
      if (!input.playing || !active_ || !cockpit_local || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 40, 60)) {
        const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f);
        PulseFor(input.object, now, 130, ScaleGain({.26f, .18f, .10f, .10f}, hull), 0, 25, Aspect::LimpetContact);
        ++stats_.accepted;
      }
      return true;
    }
    case odyssey::kEvLimpetDeliverChunk: {
      const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
      if (!input.playing || !active_ || !cockpit_local || docked_in_ship) { ++stats_.rejected; return true; }
      if (Cue(now, 40, 60)) {
        const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f);
        PulseFor(input.object, now, 105, ScaleGain({.20f, .16f, .08f, .08f}, hull), 0, 20, Aspect::LimpetContact);
        ++stats_.accepted;
      }
      return true;
    }

    // Self-scoped (_s) limpet attachments on player ship (Repair, Decon, Fuel, Research, Recon)
    case odyssey::kEvLimpetAttachRepairStart:
    case odyssey::kEvLimpetAttachDeconStart:
    case odyssey::kEvLimpetAttachFuelStart:
    case odyssey::kEvLimpetAttachResearchStart:
    case odyssey::kEvLimpetAttachReconStart: {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f);
      const HapticFrame latch = (input.id == odyssey::kEvLimpetAttachRepairStart)
          ? HapticFrame{.24f, .28f, .12f, .12f}
          : (input.id == odyssey::kEvLimpetAttachFuelStart)
              ? HapticFrame{.22f, .24f, .10f, .10f}
              : HapticFrame{.22f, .26f, .12f, .12f};
      if (Cue(now, 42, 80)) {
        PulseFor(input.object, now, 115, ScaleGain(latch, hull), 0, 20, Aspect::LimpetContact);
      }
      StartLoop(input.object, LoopKind::LimpetAttach, now, 60000);
      ++stats_.accepted;
      return true;
    }
    case odyssey::kEvLimpetAttachRepairStop:
    case odyssey::kEvLimpetAttachDeconStop:
    case odyssey::kEvLimpetAttachFuelStop:
    case odyssey::kEvLimpetAttachResearchStop:
    case odyssey::kEvLimpetAttachReconStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (!StopLoop(input.object, LoopKind::LimpetAttach, now, 80)) {
        const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
        if (cockpit_local) StopLoopByKind(LoopKind::LimpetAttach, now, 80);
      }
      ++stats_.accepted;
      return true;

    // Hostile Hatch Breaker limpet latching onto & drilling player's cargo hatch (_s)
    case odyssey::kEvLimpetAttachHatchStart: {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) { ++stats_.rejected; return true; }
      const float hull = ShipCargoHullScale(scales_.hull_size_scaling ? ship_size_ : 0.0f, 0.24f, 0.76f, 1.15f);
      if (Cue(now, 43, 80)) {
        PulseFor(input.object, now, 150, ScaleGain({.36f, .46f, .22f, .22f}, hull), 8, 30, Aspect::HatchBreakerAlarm);
      }
      StartLoop(input.object, LoopKind::LimpetHatchBreaker, now, 60000);
      ++stats_.accepted;
      return true;
    }
    case odyssey::kEvLimpetAttachHatchStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (!StopLoop(input.object, LoopKind::LimpetHatchBreaker, now, 80)) {
        const bool cockpit_local = actor && (actor->attached_known ? actor->attached : actor->inside);
        if (cockpit_local) StopLoopByKind(LoopKind::LimpetHatchBreaker, now, 80);
      }
      ++stats_.accepted;
      return true;

    // Prospector asteroid latch telemetry ping & deep-core motherlode scanning
    case odyssey::kEvLimpetProspectorDataStart: {
      const bool in_range = input.distance < 0.0f || input.distance <= 4500.0f;
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || !in_range) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 41, 400)) {
        PulseFor(input.object, now, 95, {.08f, .16f, .06f, .06f}, 0, 20, Aspect::Limpets);
        ++stats_.accepted;
      }
      return true;
    }
    case odyssey::kEvLimpetProspectorDataStop:
      return true;
    case odyssey::kEvLimpetMotherlodeScanStart: {
      const bool in_range = input.distance < 0.0f || input.distance <= 4500.0f;
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship || !in_range) {
        ++stats_.rejected; return true;
      }
      StartLoop(input.object, LoopKind::MotherlodeScan, now, 12000);
      ++stats_.accepted;
      return true;
    }
    case odyssey::kEvLimpetMotherlodeScanStop: {
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (!StopLoop(input.object, LoopKind::MotherlodeScan, now, 80)) {
        const bool in_range = input.distance >= 0.0f && input.distance <= 4500.0f;
        if (in_range) StopLoopByKind(LoopKind::MotherlodeScan, now, 80);
      }
      ++stats_.accepted;
      return true;
    }

    // Incoming Player Ship Shield Impacts (self-scoped _s / _bs / _es verified in
    // FUN_1440ce980 + FUN_1440aa120 + FUN_144234e80; transient registered emitters
    // never carry AttachedToPlayer=1, so ownership is enforced by the engine's _s
    // event selection plus !explicitly_non_player and !docked_in_ship).
    case odyssey::kEvShipShieldImpactSelf: {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 44, 35)) {
        const float az = (input.distance >= 0.0f && std::isfinite(input.azimuth)) ? input.azimuth : 0.0f;
        const auto peak = ScaleShipShieldImpact({.32f, .44f, .22f, .22f},
                                                scales_.hull_size_scaling ? ship_size_ : 0.0f,
                                                ship_shield_known_, ship_shield_strength_, az);
        PulseFor(input.object, now, 115, peak, 0, 20, Aspect::ShipShieldImpacts);
        ++stats_.accepted;
      }
      return true;
    }
    case odyssey::kEvShipShieldBeamStart: {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      const float az = (input.distance >= 0.0f && std::isfinite(input.azimuth)) ? input.azimuth : 0.0f;
      StartLoop(input.object, LoopKind::ShipShieldBeam, now, 6000, az);
      ++stats_.accepted;
      return true;
    }
    case odyssey::kEvShipShieldBeamStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoop(input.object, LoopKind::ShipShieldBeam, now, 60);
      ++stats_.accepted;
      return true;
    case odyssey::kEvShipShieldMultiBeamStart: {
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      const float az = (input.distance >= 0.0f && std::isfinite(input.azimuth)) ? input.azimuth : 0.0f;
      StartLoop(input.object, LoopKind::ShipShieldMultiBeam, now, 6000, az);
      ++stats_.accepted;
      return true;
    }
    case odyssey::kEvShipShieldMultiBeamStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoop(input.object, LoopKind::ShipShieldMultiBeam, now, 60);
      ++stats_.accepted;
      return true;

    // All-SRV Cargo Scoop deploy & retract (Scarab, Scorpion, MEV Rhino — gui_shared_ship_and_srv,
    // zero native Motion195; faint vehicle-side 3689381450u / 1822880502u are excluded).
    case odyssey::kEvSrvCargoScoopDeployed:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 46, 150)) {
        PulseAt(input.object, now, now, 65, {.14f, .22f, .18f, .18f}, 0, 20, Aspect::SrvCargoScoop);
        PulseAt(input.object, now, now + 110, 150, {.28f, .16f, .10f, .10f}, 15, 30, Aspect::SrvCargoScoop);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvSrvCargoScoopRetracted:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 46, 150)) {
        PulseAt(input.object, now, now, 85, {.18f, .16f, .12f, .12f}, 15, 20, Aspect::SrvCargoScoop);
        PulseAt(input.object, now, now + 125, 110, {.22f, .28f, .20f, .20f}, 0, 25, Aspect::SrvCargoScoop);
        ++stats_.accepted;
      }
      return true;

    // Scorpion SRV Boarding/Stow & Deploy (Scorpion_Int_CockpitEngines + AudioVehicleReporter;
    // strictly _scorpion_internal IDs — Scarab & MEV Rhino already play native Motion195).
    // Allowed at planetary ports (kStInsideDockingBayPlanet) and landed ships (dock_status=Docked),
    // suppressed only inside orbital station/outpost bays (PlayerDockedInOrbitalBay()).
    // In both Scarab and Scorpion banks, the 4 Wheels/Origin _e_ events carry 0 Wwise actions
    // (empty animation markers that never interrupt the self-terminating one-shot Motion curves).
    case odyssey::kEvScorpionWheelsLeftStowStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_orbital_bay) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 54, 200)) {
        StopLoopByKind(LoopKind::ScorpionWheelsStow, now, 0);
        StopLoopByKind(LoopKind::ScorpionWheelsDeploy, now, 0);
        StartLoop(input.object, LoopKind::ScorpionWheelsStow, now, 2050);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvScorpionWheelsLeftDeployStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_orbital_bay) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 54, 200)) {
        StopLoopByKind(LoopKind::ScorpionWheelsDeploy, now, 0);
        StopLoopByKind(LoopKind::ScorpionWheelsStow, now, 0);
        StartLoop(input.object, LoopKind::ScorpionWheelsDeploy, now, 1800);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvScorpionOriginStowStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_orbital_bay) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 55, 250)) {
        StopLoopByKind(LoopKind::ScorpionBayLift, now, 0);
        StartLoop(input.object, LoopKind::ScorpionBayLift, now, 2200, 1.0f, 1.0f);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvScorpionOriginDeployStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_orbital_bay) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 55, 250)) {
        StopLoopByKind(LoopKind::ScorpionBayLift, now, 0);
        StartLoop(input.object, LoopKind::ScorpionBayLift, now, 2520, -1.0f, 1.0f);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvScorpionWheelsLeftStowStop:
    case odyssey::kEvScorpionWheelsLeftDeployStop:
    case odyssey::kEvScorpionOriginStowStop:
    case odyssey::kEvScorpionOriginDeployStop:
      // 0-action Wwise markers in Scorpion_Int_CockpitEngines: accept cleanly without cutting off
      // the finite fold/unfold lock clunks or delayed bay deploy touchdown settle.
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      ++stats_.accepted;
      return true;
    case odyssey::kEvScorpionAutoRotateStart:
      // Frontier omitted SRV_Stow_AutoRotate_*_scorpion_internal from Scorpion_Int_CockpitEngines,
      // so Wwise QueuePostEvent returns playing=0 even though AudioVehicleReporter posts it.
      if (!active_ || explicitly_non_player || docked_in_orbital_bay) {
        ++stats_.rejected; return true;
      }
      StartLoop(input.object, LoopKind::ScorpionBayAutoRotate, now, 3500);
      ++stats_.accepted;
      return true;
    case odyssey::kEvScorpionAutoRotateStop: {
      if (explicitly_non_player) { ++stats_.rejected; return true; }
      bool was_rotating = false;
      for (const auto& loop : loops_) {
        if (loop.kind == LoopKind::ScorpionBayAutoRotate && !loop.stopping && now < loop.deadline) {
          was_rotating = true;
          break;
        }
      }
      StopLoopByKind(LoopKind::ScorpionBayAutoRotate, now, 60);
      if (was_rotating && active_ && !docked_in_orbital_bay && Cue(now, 53, 250)) {
        // Scarab Motion195 516691209 double lock-in settle thump (sub-event 166507358).
        PulseAt(input.object, now, now, 190, {.58f, .48f, .14f, .14f}, 8, 35, Aspect::ScorpionBoarding);
        PulseAt(input.object, now, now + 260, 220, {.50f, .54f, .12f, .12f}, 8, 35, Aspect::ScorpionBoarding);
      }
      ++stats_.accepted;
      return true;
    }

    // MEV Rhino Mining Rig HUD deploy-bar hold & release (gui_shared_ship_and_srv)
    case odyssey::kEvMiningRigDeployBarStart:
      if (!input.playing || !active_ || explicitly_non_player || docked_in_ship) {
        ++stats_.rejected; return true;
      }
      rig_deploy_bar_seen_ = true;
      last_rig_deploy_bar_ms_ = now;
      StartLoop(input.object, LoopKind::MiningRigDeployCharge, now, 5000);
      ++stats_.accepted;
      return true;
    case odyssey::kEvMiningRigDeployBarStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (rig_deploy_bar_seen_) last_rig_deploy_bar_ms_ = now;
      StopLoopByKind(LoopKind::MiningRigDeployCharge, now, 60);
      ++stats_.accepted;
      return true;

    default:
      return false;
  }
}

bool OnFootHaptics::HandlePlayerFpOrHudPost(const OnFootInput& input, Actor* actor) noexcept {
  const auto now = input.milliseconds;
  const bool explicitly_non_player = actor && actor->attached_known && !actor->attached;
  const bool docked_in_ship = PlayerDockedInShip();
  // Strictly player-only 1P Foley & HUD emitters receive PlayerInsideAndEmitterAttached=1
  // WITHOUT AttachedToPlayer (verified in humanoid_audio_setup.c & 40 live traces).
  const bool fp_or_hud = actor && actor->inside && !explicitly_non_player;
  // Handheld tools can fire Fire_b on the tick before inside=1 arrives (verified in live trace).
  const bool tool_local = actor && actor->attached && (actor->inside || actor->first);
  // Dedicated 2D GUI / Lockon / DataPort / CapturePoint on-foot emitters have neither attached nor inside.
  const bool onfoot_ui = !explicitly_non_player && !docked_in_ship && location_state_ != odyssey::kStNotOnFoot;

  // --- Loop stops execute cleanly across player/HUD emitters, rejecting NPC/failed posts ---
  switch (input.id) {
    case odyssey::kEvArcCutterStop1: case odyssey::kEvArcCutterStop2:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::ArcCutter, now, 80); ++stats_.accepted; return true;
    case odyssey::kEvPowerLinkStop1: case odyssey::kEvPowerLinkStop2:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::EnergyLink, now, 80); ++stats_.accepted; return true;
    case odyssey::kEvAnalyserStop1:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (actor) {
        actor->analyser_trigger_held = false;
        actor->analyser_analysis_in_progress = false;
        actor->analyser_steal_in_progress = false;
        actor->analyser_progress = 0.0f;
      }
      StopLoopByKind(LoopKind::AnalyserScan, now); ++stats_.accepted; return true;
    case odyssey::kEvDataTransferStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (actor) actor->data_out_of_range = false;
      StopLoopByKind(LoopKind::DataTransfer, now); ++stats_.accepted; return true;
    case odyssey::kEvDataOutOfRangeStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      if (actor) actor->data_out_of_range = false;
      ++stats_.accepted; return true;
    case odyssey::kEvFieldSamplerLoopStop: case odyssey::kEvFieldSamplerRingStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::GeneticSample, now); ++stats_.accepted; return true;
    case odyssey::kEvLockonStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::LauncherLockon, now); ++stats_.accepted; return true;
    case odyssey::kEvShieldRechargeStop: case odyssey::kEvShieldRechargeStopAlt:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::ShieldRecharge, now); ++stats_.accepted; return true;
    case odyssey::kEvOxygenRechargingStart:
      // Passive suit oxygen refill after restoring energy/pressurizing stays silent;
      // also clear any active low-oxygen heartbeat once oxygen is actively refilling.
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      vital_low_oxygen_ = false;
      SyncVitalsHeartbeat(input.object, now, true);
      ++stats_.accepted; return true;
    case odyssey::kEvOxygenRechargingStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      ++stats_.accepted; return true;
    case odyssey::kEvOxygenLowStop: case odyssey::kEvOxygenLowStopAlt:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      vital_low_oxygen_ = false;
      SyncVitalsHeartbeat(input.object, now, true);
      ++stats_.accepted; return true;
    case odyssey::kEvAlertHealthLowStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      vital_health_alarm_ = false;
      SyncVitalsHeartbeat(input.object, now, true);
      ++stats_.accepted; return true;
    case odyssey::kEvEnergyLowStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      ++stats_.accepted; return true;
    case odyssey::kEvCzCapturingStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CzCapturing, now); ++stats_.accepted; return true;
    case odyssey::kEvCzContestedStop:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CzContested, now); ++stats_.accepted; return true;
    case odyssey::kEvCzPause: case odyssey::kEvCzReset:
      if (!input.playing || explicitly_non_player) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CzCapturing, now);
      StopLoopByKind(LoopKind::CzContested, now);
      ++stats_.accepted; return true;
    default:
      break;
  }

  // --- Handheld On-Foot Tool Loops & Failures (tool_local) ---
  switch (input.id) {
    case odyssey::kEvArcCutterStart1: case odyssey::kEvArcCutterStart2:
      if (!input.playing || !active_ || !tool_local) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::ArcCutter, now, 8000); ++stats_.accepted; return true;
    case odyssey::kEvArcCutterFailed:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 19, 80)) {
        DoubleTapFor(input.object, now, {.10f, .22f, 0, .18f}, 50, 45, {.10f, .22f, 0, .18f}, 50, 20, Aspect::ArcCutter, TriggerSlot::OnFootPrimary);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvPowerLinkStart1: case odyssey::kEvPowerLinkStart2:
      if (!input.playing || !active_ || !tool_local) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::EnergyLink, now, 8000); ++stats_.accepted; return true;
    case odyssey::kEvAnalyserStart1: case odyssey::kEvAnalyserScan2:
      if (!input.playing || !active_ || !tool_local) { ++stats_.rejected; return true; }
      actor->analyser_trigger_held = true;
      // Elite posts Fire_b_Humanoid_CompAnalyser_lod0 on trigger pull even without a valid target
      // (verified live + in HumanoidCompactAnalyserTool::Update); gate AnalyserScan haptics on
      // CompactAnalyserAnalysisInProgress / CompactAnalyserStealInProgress or positive progress.
      if (actor->analyser_analysis_in_progress || actor->analyser_steal_in_progress ||
          actor->analyser_progress > 0.001f) {
        StartLoop(input.object, LoopKind::AnalyserScan, now, 12000);
        ++stats_.accepted;
      } else {
        ++stats_.rejected;
      }
      return true;
    case odyssey::kEvFieldSamplerLoopStart: case odyssey::kEvFieldSamplerRingStart:
      if (!input.playing || !active_ || !tool_local) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::GeneticSample, now, 8000); ++stats_.accepted; return true;
    case odyssey::kEvFieldSamplerRingFail:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 20, 80)) {
        DoubleTapFor(input.object, now, {.16f, .20f, 0, .24f}, 45, 40, {.12f, .16f, 0, .18f}, 65, 15, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvPowerLinkOverload:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 19)) { PulseFor(input.object, now, 220, {.26f, .38f, 0, .52f}, 8, 35, Aspect::EnergyLink, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    case odyssey::kEvFieldScannerPulse:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 20)) { PulseFor(input.object, now, 240, {.22f, .14f, 0, .24f}, 20, 30, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    case odyssey::kEvFieldScannerCooldown:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 20)) { PulseFor(input.object, now, 60, {.06f, .10f, 0, .10f}, 0, 20, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    case odyssey::kEvFieldSamplerLineUp:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 20)) { PulseFor(input.object, now, 45, {0, .12f, 0, .16f}, 0, 20, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    case odyssey::kEvFieldSamplerRingSuccess: case odyssey::kEvFieldSamplerNewOrganic: case odyssey::kEvFieldSamplerNextOrganic:
      if (!input.playing || !active_ || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      if (Cue(now, 20)) { PulseFor(input.object, now, 85, {.08f, .16f, 0, .22f}, 0, 20, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    case odyssey::kEvFieldSamplerScanSuccess:
      if (!input.playing || (!tool_local && !fp_or_hud)) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::GeneticSample, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 6)) { PulseFor(input.object, now, 200, {.14f, .22f, .10f, .14f}, 15, 35, Aspect::GeneticSampler, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
      return true;
    default:
      break;
  }

  // --- Detached 2D GUI / Lockon / DataPort / CapturePoint On-Foot Emitters (onfoot_ui) ---
  switch (input.id) {
    case odyssey::kEvLockonStart:
      if (!input.playing || !active_ || !onfoot_ui) { ++stats_.rejected; return true; }
      StartLoop(input.object, LoopKind::LauncherLockon, now, 8000); ++stats_.accepted; return true;
    case odyssey::kEvLockonAcquire:
      if (!input.playing || !onfoot_ui) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::LauncherLockon, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 5)) { PulseFor(input.object, now, 80, {.08f, .16f, .24f, 0}, 0, 20, Aspect::Weapons, TriggerSlot::OnFootAds); ++stats_.accepted; }
      return true;
    case odyssey::kEvDataTransferStart:
      if (!input.playing || !active_ || !onfoot_ui || (input.distance >= 0.0f && input.distance > 12.0f)) {
        ++stats_.rejected; return true;
      }
      if (actor) actor->data_out_of_range = false;
      StartLoop(input.object, LoopKind::DataTransfer, now, 12000); ++stats_.accepted; return true;
    case odyssey::kEvDataOutOfRangeStart:
      if (!input.playing || !active_ || !onfoot_ui || (input.distance >= 0.0f && input.distance > 20.0f)) {
        ++stats_.rejected; return true;
      }
      if (actor) actor->data_out_of_range = true;
      StartLoop(input.object, LoopKind::DataTransfer, now, 12000); ++stats_.accepted; return true;
    case odyssey::kEvDataTransferSucceeded:
      if (!input.playing || !onfoot_ui) { ++stats_.rejected; return true; }
      if (actor) actor->data_out_of_range = false;
      StopLoopByKind(LoopKind::DataTransfer, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 6)) { PulseFor(input.object, now, 120, {.08f, .16f, .10f, 0}, 0, 20, Aspect::ProfileAnalyser, TriggerSlot::OnFootReload); ++stats_.accepted; }
      return true;
    case odyssey::kEvDataTransferFailed:
      if (!input.playing || !onfoot_ui) { ++stats_.rejected; return true; }
      if (actor) actor->data_out_of_range = false;
      StopLoopByKind(LoopKind::DataTransfer, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 6, 80)) {
        DoubleTapFor(input.object, now, {.14f, .18f, 0, 0}, 55, 45, {.10f, .14f, 0, 0}, 70, 15, Aspect::ProfileAnalyser);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvCzPointActivated:
      if (!input.playing || !active_ || !onfoot_ui || (input.distance >= 0.0f && input.distance > 35.0f)) {
        ++stats_.rejected; return true;
      }
      if (Cue(now, 22)) { PulseFor(input.object, now, 80, {.08f, .12f, 0, 0}, 0, 20, Aspect::ConflictZones); ++stats_.accepted; }
      return true;
    case odyssey::kEvCzCapturingStart:
      if (!input.playing || !active_ || !onfoot_ui || (input.distance >= 0.0f && input.distance > 35.0f)) {
        ++stats_.rejected; return true;
      }
      StartLoop(input.object, LoopKind::CzCapturing, now, 30000); ++stats_.accepted; return true;
    case odyssey::kEvCzContestedStart:
      if (!input.playing || !active_ || !onfoot_ui || (input.distance >= 0.0f && input.distance > 35.0f)) {
        ++stats_.rejected; return true;
      }
      StartLoop(input.object, LoopKind::CzContested, now, 30000); ++stats_.accepted; return true;
    case odyssey::kEvCzCaptured: case odyssey::kEvCzWon:
      if (!input.playing || !onfoot_ui) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CzCapturing, now);
      StopLoopByKind(LoopKind::CzContested, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 22)) { PulseFor(input.object, now, 160, {.14f, .22f, .08f, .08f}, 15, 30, Aspect::ConflictZones); ++stats_.accepted; }
      return true;
    case odyssey::kEvCzLost:
      if (!input.playing || !onfoot_ui) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::CzCapturing, now);
      StopLoopByKind(LoopKind::CzContested, now);
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 22, 100)) {
        DoubleTapFor(input.object, now, {.18f, .14f, 0, 0}, 65, 50, {.12f, .08f, 0, 0}, 85, 15, Aspect::ConflictZones);
        ++stats_.accepted;
      }
      return true;
    case odyssey::kEvAuthLevel1: case odyssey::kEvAuthLevel2: case odyssey::kEvAuthLevel3:
      if (!input.playing || (!fp_or_hud && !onfoot_ui)) { ++stats_.rejected; return true; }
      StopLoopByKind(LoopKind::AnalyserScan, now);
      for (auto& candidate : actors_) {
        candidate.analyser_analysis_in_progress = false;
        candidate.analyser_steal_in_progress = false;
        candidate.analyser_progress = 0.0f;
      }
      if (!active_) { ++stats_.rejected; return true; }
      if (Cue(now, 6)) { PulseFor(input.object, now, 110, {.08f, .18f, .10f, .10f}, 0, 20, Aspect::ProfileAnalyser); ++stats_.accepted; }
      return true;
    // HUD popup banners (ui_firstFootFallIdent, Alert_ObjectiveComplete) stay intentionally silent.
    default:
      break;
  }

  if (odyssey::IsGearOrTerminalClickEvent(input.id)) {
    if (!input.playing || !active_ || (!fp_or_hud && !onfoot_ui)) { ++stats_.rejected; return true; }
    if (Cue(now, 28)) { PulseFor(input.object, now, 45, {0, .10f, 0, .08f}, 0, 20, Aspect::PickupsAndUI, TriggerSlot::OnFootPrimary); ++stats_.accepted; }
    return true;
  }

  // --- Strictly Player-Only 1P Foley & HUD/Vitals Emitters (inside == 1, attached optional) ---
  HapticFrame value{};
  unsigned group = 0;
  std::uint64_t duration = 0, attack = 0, plateau = 0;
  Aspect aspect = Aspect::None;
  TriggerSlot trigger_slot = TriggerSlot::None;
  bool matched = true;

  if (odyssey::IsLightFpReload(input.id)) {
    value = {.06f, .16f, .18f, 0}; duration = 95; plateau = 20; group = 5; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootReload;
  } else if (odyssey::IsHeavyFpReload(input.id)) {
    value = {.10f, .20f, .24f, .06f}; duration = 135; plateau = 25; group = 5; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootReload;
  } else if (odyssey::IsWeaponDrawOrHolster(input.id)) {
    value = {.06f, .12f, 0, .08f}; duration = 60; plateau = 20; group = 23; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootPrimary;
  } else if (odyssey::IsAdsInEvent(input.id)) {
    value = {0, .09f, .10f, 0}; duration = 45; plateau = 20; group = 23; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootAds;
  } else if (odyssey::IsMeleeSwingEvent(input.id)) {
    value = {.10f, .18f, 0, .14f}; duration = 100; plateau = 20; group = 3; aspect = Aspect::Melee; trigger_slot = TriggerSlot::OnFootMelee;
  } else if (odyssey::IsGrenadePrimeOrStow(input.id)) {
    if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
    // Dedupe 388898315u (in-hand prime arm, ~100 ms after FOL_HUM_FP_Grenade_Primed_L/R)
    // so priming fires a single crisp click instead of double-triggering.
    if (Cue(now, 10, 180)) {
      PulseFor(input.object, now, 75, {.08f, .18f, 0, .22f}, 0, 20, Aspect::Grenades, TriggerSlot::OnFootGrenade);
      ++stats_.accepted;
    }
    return true;
  } else if (odyssey::IsGrenadeThrow(input.id)) {
    value = {.16f, .14f, 0, .18f}; duration = 110; plateau = 20; group = 10; aspect = Aspect::Grenades; trigger_slot = TriggerSlot::OnFootGrenade;
  } else if (odyssey::IsStandardPickupEvent(input.id)) {
    value = {.06f, .12f, 0, 0}; duration = 55; plateau = 20; group = 27; aspect = Aspect::PickupsAndUI;
  } else if (odyssey::IsReactorCorePickupEvent(input.id)) {
    value = {.24f, .14f, .08f, .08f}; duration = 140; attack = 10; plateau = 30; group = 27; aspect = Aspect::PickupsAndUI;
  } else {
    switch (input.id) {
      case odyssey::kEvShieldRechargeStart: case odyssey::kEvShieldRechargeStartAlt:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        StartLoop(input.object, LoopKind::ShieldRecharge, now, 15000); ++stats_.accepted; return true;
      case odyssey::kEvOxygenRechargingFailed:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        if (Cue(now, 21, 150)) {
          DoubleTapFor(input.object, now, {.12f, .16f, 0, 0}, 55, 55, {.12f, .16f, 0, 0}, 55, 20, Aspect::VitalsAndHeartbeat);
          ++stats_.accepted;
        }
        return true;
      case odyssey::kEvOxygenLowStart: case odyssey::kEvOxygenLowStartAlt:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        vital_low_oxygen_ = true;
        SyncVitalsHeartbeat(input.object, now, true);
        if (Cue(now, 21, 200)) { DoubleTapFor(input.object, now, {.12f, .16f, 0, 0}, 60, 80, {.12f, .16f, 0, 0}, 60, 20, Aspect::VitalsAndHeartbeat); }
        ++stats_.accepted; return true;
      case odyssey::kEvAlertHealthLowStart:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        vital_health_alarm_ = true;
        if (player_health_level_ > 0.20f) player_health_level_ = 0.15f;
        SyncVitalsHeartbeat(input.object, now, true);
        ++stats_.accepted; return true;
      case odyssey::kEvEnergyLowStart: case odyssey::kEvAlertBatteryLow:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        if (Cue(now, 21, 200)) {
          DoubleTapFor(input.object, now, {.12f, .16f, 0, 0}, 60, 80, {.12f, .16f, 0, 0}, 60, 20, Aspect::VitalsAndHeartbeat);
          ++stats_.accepted;
        }
        return true;
      case 2315600837u:  // FOL_HUM_FP_Melee_Pistol (preserved exact 0.7 feel)
        value = {.12f, .22f, 0, .18f}; duration = 110; group = 3; aspect = Aspect::Melee; trigger_slot = TriggerSlot::OnFootMelee; break;
      case odyssey::kEvMeleeImpactInflicted:
        value = {.36f, .44f, 0, .48f}; duration = 150; attack = 8; plateau = 25; group = 3; aspect = Aspect::Melee; trigger_slot = TriggerSlot::OnFootMelee; break;
      case odyssey::kEvMeleeImpactSelf:
        value = {.58f, .42f, .16f, .16f}; duration = 210; attack = 8; plateau = 30; group = 29; aspect = Aspect::Melee; break;
      case odyssey::kEvShieldOffline:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        player_shield_known_ = true; player_shield_active_ = false;
        actor->shield_active_known = true; actor->shield_active = false;
        value = {.20f, .28f, .10f, .10f}; duration = 140; plateau = 20; group = 4; aspect = Aspect::SuitShields; break;
      case odyssey::kEvShieldBlockGained:
        value = {.06f, .12f, 0, 0}; duration = 50; plateau = 20; group = 4; aspect = Aspect::SuitShields; break;
      case odyssey::kEvShieldReformed: case odyssey::kEvShieldRecharged:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        player_shield_known_ = true; player_shield_active_ = true;
        actor->shield_active_known = true; actor->shield_active = true;
        StopLoopByKind(LoopKind::ShieldRecharge, now);
        value = {.12f, .18f, .08f, .08f}; duration = 160; plateau = 25; group = 4; aspect = Aspect::SuitShields; break;
      case odyssey::kEvHitNotifySelf: {
        const bool shielded = (actor && actor->shield_active_known) ? actor->shield_active
                                                                    : (player_shield_known_ && player_shield_active_);
        if (shielded) {
          value = {.22f, .46f, .14f, .14f}; duration = 120;
        } else {
          value = {.52f, .36f, .16f, .16f}; duration = 185; attack = 8; plateau = 28;
        }
        group = 29; aspect = Aspect::IncomingDamage; break;
      }
      case odyssey::kEvHitConfirmOutgoing:
        // Distinguish enemy shield spark vs unshielded flesh hit using Humanoid_IsShieldActive.
        if (actor && actor->shield_active_known && actor->shield_active) {
          value = {0, .10f, 0, .14f}; duration = 45; plateau = 20;
        } else {
          value = {.08f, .10f, 0, .16f}; duration = 50; plateau = 20;
        }
        group = 30; aspect = Aspect::HitConfirmations; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvEnemyShieldBreak:
        value = {.08f, .16f, 0, .20f}; duration = 85; plateau = 20; group = 30; aspect = Aspect::HitConfirmations; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvKillConfirm:
        value = {.10f, .18f, 0, .22f}; duration = 110; plateau = 20; group = 30; aspect = Aspect::HitConfirmations; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case 3211071105u:  // Kinetic rifle reload
        value = {.06f, .16f, .18f, 0}; duration = 100; plateau = 20; group = 5; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootReload; break;
      case 3327649352u:  // Dry-fire / chamber click
        value = {.04f, .12f, .12f, 0}; duration = 70; plateau = 20; group = 5; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootReload; break;
      case odyssey::kEvReloadMagGrab:
        value = {.05f, .12f, .14f, 0}; duration = 55; plateau = 20; group = 5; aspect = Aspect::WeaponHandling; trigger_slot = TriggerSlot::OnFootReload; break;
      case odyssey::kEvGrenadeSwitch:
        value = {0, .10f, 0, .08f}; duration = 45; plateau = 20; group = 10; aspect = Aspect::Grenades; trigger_slot = TriggerSlot::OnFootGrenade; break;
      case odyssey::kEvJetpackRecharged:
        value = {.05f, .12f, 0, 0}; duration = 55; plateau = 20; group = 8; aspect = Aspect::Jetpack; break;
      case odyssey::kEvArcCutterDraw:
        value = {.06f, .12f, 0, .10f}; duration = 60; plateau = 20; group = 23; aspect = Aspect::ArcCutter; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvPowerLinkDraw:
        value = {.06f, .12f, 0, .10f}; duration = 60; plateau = 20; group = 23; aspect = Aspect::EnergyLink; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvFieldScannerDraw:
        value = {.06f, .12f, 0, .10f}; duration = 60; plateau = 20; group = 23; aspect = Aspect::GeneticSampler; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvPowerLinkButton:
        value = {0, .10f, 0, .12f}; duration = 45; plateau = 20; group = 19; aspect = Aspect::EnergyLink; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvAnalyserButton:
        value = {0, .10f, 0, .12f}; duration = 45; plateau = 20; group = 19; aspect = Aspect::ProfileAnalyser; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvIllegalToggleOn: case odyssey::kEvIllegalToggleOff:
        value = {.08f, .16f, 0, .16f}; duration = 60; plateau = 20; group = 19; aspect = Aspect::ProfileAnalyser; trigger_slot = TriggerSlot::OnFootPrimary; break;
      case odyssey::kEvOxygenTankFull:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        vital_low_oxygen_ = false;
        SyncVitalsHeartbeat(input.object, now, true);
        value = {.07f, .12f, 0, 0}; duration = 80; plateau = 20; group = 21; aspect = Aspect::VitalsAndHeartbeat; break;
      case odyssey::kEvOxygenBreath:
        value = {.07f, .10f, 0, 0}; duration = 75; plateau = 20; group = 21; aspect = Aspect::VitalsAndHeartbeat; break;
      case odyssey::kEvSelfRevive:
        if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
        actor->bleeding_out = false;
        vital_bleeding_out_ = false; vital_low_health_ = false; vital_health_alarm_ = false;
        player_health_level_ = 0.5f;
        SyncVitalsHeartbeat(input.object, now, true);
        value = {.14f, .12f, 0, 0}; duration = 500; attack = 150; plateau = 100; group = 21; aspect = Aspect::VitalsAndHeartbeat; break;
      case odyssey::kEvVisorDown:
        value = {.10f, .18f, .06f, .06f}; duration = 80; plateau = 20; group = 31; aspect = Aspect::VisorAndAirlock; break;
      case odyssey::kEvVisorUp:
        value = {.06f, .12f, 0, 0}; duration = 60; plateau = 15; group = 31; aspect = Aspect::VisorAndAirlock; break;
      case odyssey::kEvEnvPressurized:
        value = {.24f, .14f, 0, 0}; duration = 950; attack = 220; plateau = 380; group = 31; aspect = Aspect::VisorAndAirlock; break;
      case odyssey::kEvEnvDepressurized:
        value = {.14f, .24f, 0, 0}; duration = 850; attack = 40; plateau = 180; group = 31; aspect = Aspect::VisorAndAirlock; break;
      // SRV shields (Scarab, Scorpion, MEV Rhino — BreakShield_srv 2559411847u is native Motion195 & excluded)
      case odyssey::kEvSrvShieldReform:
        if (!input.playing || !active_ || !fp_or_hud || docked_in_ship) { ++stats_.rejected; return true; }
        value = {.14f, .22f, .08f, .08f}; duration = 180; attack = 18; plateau = 35; group = 39; aspect = Aspect::SrvShields; break;
      case odyssey::kEvSrvShieldTurnOff:
        if (!input.playing || !active_ || !fp_or_hud || docked_in_ship) { ++stats_.rejected; return true; }
        value = {.18f, .10f, .06f, .06f}; duration = 130; plateau = 20; group = 39; aspect = Aspect::SrvShields; break;
      default:
        matched = false;
        break;
    }
  }
  if (!matched) return false;
  if (!input.playing || !active_ || !fp_or_hud) { ++stats_.rejected; return true; }
  if (Cue(now, group)) { PulseFor(input.object, now, duration, value, attack, plateau, aspect, trigger_slot); ++stats_.accepted; }
  return true;
}

void OnFootHaptics::Accept(const OnFootInput& input, bool effects_permitted) noexcept {
  if (input.kind == OnFootInputKind::State) {
    HandleState(input, effects_permitted);
    return;
  }
  if (input.kind == OnFootInputKind::Parameter &&
      input.object == std::numeric_limits<std::uint64_t>::max()) {
    if (input.result == 1 && std::isfinite(input.value)) HandleGlobalParameter(input, effects_permitted);
    return;
  }
  if (!ValidObject(input.object)) return;
  if (input.kind == OnFootInputKind::Post && !effects_permitted) { ++stats_.rejected; return; }
  auto* actor = Find(input.object);
  if (input.kind == OnFootInputKind::Register) {
    if (input.result != 1) return;
    if (actor) {
      if (actor->registered && actor->attached && actor->docked && docked_actor_count_ > 0) --docked_actor_count_;
      if (telemetry_rig_active_object_ == input.object) {
        telemetry_rig_active_object_ = 0;
        telemetry_rig_active_deadline_ms_ = 0;
      }
      ClearOwner(input.object); *actor = {};
    }
    else for (auto& candidate : actors_) if (!candidate.registered) { actor = &candidate; break; }
    if (!actor) { ++stats_.actor_overflows; return; }
    *actor = {}; actor->object = input.object; actor->registered = true; return;
  }
  if (input.kind == OnFootInputKind::Unregister) {
    if (input.result == 1 && actor && actor->attached && actor->docked && docked_actor_count_ > 0) --docked_actor_count_;
    if (input.result == 1 && telemetry_rig_active_object_ == input.object) {
      telemetry_rig_active_object_ = 0;
      telemetry_rig_active_deadline_ms_ = 0;
    }
    if (input.result == 1 && actor) { ClearOwner(input.object); *actor = {}; }
    return;
  }
  if (!actor) { if (input.kind == OnFootInputKind::Post) ++stats_.rejected; return; }

  if (input.kind == OnFootInputKind::Parameter) {
    if (input.result != 1 || !std::isfinite(input.value)) return;
    if (input.id == kAttached) {
      const bool next_attached = input.value == 1;
      UpdateDockedActorCount(*actor, next_attached, actor->docked);
      actor->attached_known = true;
      actor->attached = next_attached;
      if (!actor->attached) ClearOwner(input.object, false);
    }
    if (input.id == kInside) {
      actor->inside = input.value == 1;
      if (!actor->inside && !actor->vehicle_view) ClearOwner(input.object, true);
    }
    const bool explicitly_non_player = actor->attached_known && !actor->attached;
    const bool fp_or_hud = actor->inside && !explicitly_non_player;

    if (input.id == odyssey::kRtpcHumanoidLocomotion) {
      actor->locomotion = input.value;
      actor->locomotion_known = active_ && effects_permitted && input.value >= 0 && actor->attached && actor->inside;
    } else if (input.id == odyssey::kRtpcGravity && input.value >= 0) {
      actor->gravity = input.value;
      actor->gravity_known = true;
    } else if (input.id == odyssey::kRtpcFootstepQuietMod) {
      actor->quiet_footsteps = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcFootplantVelocity && input.value >= 0) {
      actor->footplant_velocity = input.value;
      actor->footplant_velocity_known = true;
    } else if (input.id == odyssey::kRtpcJetpackFuel) {
      actor->jetpack_fuel = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleJetpackFuel]);
      actor->fuel_known = true;
    } else if (input.id == odyssey::kRtpcPowerLinkProgress) {
      actor->powerlink_progress = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScalePowerLink]);
      if (actor->attached && (actor->inside || actor->first)) RenewLoop(input.object, LoopKind::EnergyLink, input.milliseconds, 8000);
    } else if (input.id == odyssey::kRtpcCompAnalyserAnalysisInProgress ||
               input.id == odyssey::kRtpcCompAnalyserStealInProgress) {
      const bool in_progress = input.value > 0.5f;
      if (input.id == odyssey::kRtpcCompAnalyserAnalysisInProgress) {
        actor->analyser_analysis_in_progress = in_progress;
      } else {
        actor->analyser_steal_in_progress = in_progress;
      }
      const bool any_in_progress = actor->analyser_analysis_in_progress || actor->analyser_steal_in_progress;
      if (any_in_progress) {
        if (active_ && effects_permitted && actor->attached && (actor->inside || actor->first)) {
          StartLoop(input.object, LoopKind::AnalyserScan, input.milliseconds, 12000);
          ++stats_.accepted;
        }
      } else {
        actor->analyser_progress = 0.0f;
        StopLoop(input.object, LoopKind::AnalyserScan, input.milliseconds);
      }
    } else if (input.id == odyssey::kRtpcCompAnalyserScan || input.id == odyssey::kRtpcCompAnalyserSteal) {
      actor->analyser_progress = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleAnalyser]);
      const bool tool_local = actor->attached && (actor->inside || actor->first);
      if (actor->analyser_progress > 0.001f) {
        if (active_ && effects_permitted && tool_local) {
          if (actor->analyser_analysis_in_progress || actor->analyser_steal_in_progress || actor->analyser_trigger_held) {
            StartLoop(input.object, LoopKind::AnalyserScan, input.milliseconds, 12000);
          } else {
            RenewLoop(input.object, LoopKind::AnalyserScan, input.milliseconds, 12000);
          }
        }
      } else if (!actor->analyser_analysis_in_progress && !actor->analyser_steal_in_progress) {
        StopLoop(input.object, LoopKind::AnalyserScan, input.milliseconds);
      }
    } else if (input.id == odyssey::kRtpcFieldSamplerSpeed && input.value > 0) {
      actor->fieldsampler_speed = NormalizeFieldSamplerSpeed(input.value);
    } else if (input.id == odyssey::kRtpcEbreachProgress) {
      actor->ebreach_progress = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleEbreach]);
      if (!explicitly_non_player) RenewLoop(input.object, LoopKind::EBreach, input.milliseconds, 25000);
    } else if (input.id == odyssey::kRtpcLockonProp) {
      actor->lockon_prop = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleLockonProp]);
      if (!explicitly_non_player) global_lockon_prop_ = actor->lockon_prop;
    } else if (input.id == odyssey::kRtpcWpnSuppressed) {
      actor->wpn_suppressed = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcWpnBoosted) {
      actor->wpn_boosted = input.value > 0.5f;
    } else if (input.id == odyssey::kRtpcShieldProp) {
      actor->shield_prop = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleShieldProp]);
      if (!explicitly_non_player) global_shield_prop_ = actor->shield_prop;
    } else if (input.id == odyssey::kRtpcHumanoidOxygenProp) {
      if (!explicitly_non_player) oxygen_prop_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleOxygenProp]);
    } else if (input.id == odyssey::kRtpcCzCaptureProgress) {
      if (!explicitly_non_player) cz_capture_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCzCapture]);
    } else if (input.id == odyssey::kRtpcScoopingRate) {
      if (!explicitly_non_player) {
        scooping_rate_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleScoopingRate]);
        if (scooping_rate_ > 0.01f) RenewLoopByKind(LoopKind::FuelScoop, input.milliseconds, 60000);
      }
    } else if (input.id == odyssey::kRtpcCodexScanProgress) {
      if (!explicitly_non_player) {
        codex_scan_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCodexScan]);
        if (codex_scan_progress_ > 0.0f) RenewLoopByKind(LoopKind::CodexScan, input.milliseconds, 12000);
      }
    } else if (input.id == odyssey::kRtpcManifestScanProgress) {
      if (!explicitly_non_player) {
        manifest_scan_progress_ = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleManifestScan]);
        if (manifest_scan_progress_ > 0.0f || (manifest_scan_out_of_range_ && input.value >= 0.0f))
          RenewLoopByKind(LoopKind::ManifestScan, input.milliseconds, 30000);
      }
    } else if (input.id == odyssey::kRtpcProgressDroneTask) {
      if (!explicitly_non_player) {
        actor->drone_task_progress = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleDroneTask]);
        drone_task_progress_ = actor->drone_task_progress;
        if (actor->drone_task_progress > 0.0f) {
          RenewLoop(input.object, LoopKind::LimpetAttach, input.milliseconds, 60000);
          RenewLoop(input.object, LoopKind::LimpetHatchBreaker, input.milliseconds, 60000);
        }
      }
    } else if (input.id == odyssey::kRtpcProspectorMotherlodeProp) {
      if (!explicitly_non_player) {
        actor->motherlode_scan_prop = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleMotherlodeScan]);
        motherlode_scan_prop_ = actor->motherlode_scan_prop;
        if (actor->motherlode_scan_prop > 0.0f) {
          RenewLoop(input.object, LoopKind::MotherlodeScan, input.milliseconds, 12000);
        }
      }
    } else if (input.id == odyssey::kRtpcShieldStrengthSelf) {
      if (!explicitly_non_player) {
        if (input.value > 1.5f) ship_shield_percent_scale_ = true;
        ship_shield_strength_ = ship_shield_percent_scale_
            ? ClampUnit(input.value / 100.0f) : ClampUnit(input.value);
        ship_shield_known_ = true;
      }
    } else if (input.id == odyssey::kRtpcSrvTriggerThruster ||
               input.id == odyssey::kRtpcSrvPitchThruster ||
               input.id == odyssey::kRtpcSrvRollThruster ||
               input.id == odyssey::kRtpcSrvWheelsOnGround) {
      if (!explicitly_non_player) {
        UpdateSrvThrusters(input.object, input.id, input.value, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kRtpcHealthLevel) {
      actor->health_level = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleHealthLevel]);
      if (fp_or_hud) {
        player_health_level_ = actor->health_level;
        if (actor->health_level > 0.0f && actor->health_level < 0.25f) vital_low_health_ = true;
        else if (actor->health_level >= 0.30f) { vital_low_health_ = false; vital_health_alarm_ = false; }
        SyncVitalsHeartbeat(input.object, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kSwBleedingOut) {
      // Humanoid_IsBleedingOut (3657355633) is driven as a 0/1 RTPC on HUD_Vitals.
      actor->bleeding_out = input.value > 0.5f;
      if (fp_or_hud) {
        vital_bleeding_out_ = actor->bleeding_out;
        SyncVitalsHeartbeat(input.object, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kRtpcBleedoutProp) {
      actor->bleedout_prop = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleBleedoutProp]);
      if (fp_or_hud) {
        vital_bleeding_out_ = actor->bleedout_prop > 0.0f;
        SyncVitalsHeartbeat(input.object, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kRtpcCausticStrength) {
      actor->caustic_strength = NormalizeLatchedUnitOrPercent(input.value, rtpc_percent_scale_[kScaleCausticStrength]);
      if (!explicitly_non_player) {
        caustic_strength_ = actor->caustic_strength;
        if (caustic_strength_ <= 0.001f) StopLoopByKind(LoopKind::CausticBurn, input.milliseconds, 100);
        else RenewLoopByKind(LoopKind::CausticBurn, input.milliseconds, 30000);
      }
    } else if (input.id == odyssey::kRtpcCausticBurnProp) {
      if (!explicitly_non_player && input.value > 0.0f) RenewLoopByKind(LoopKind::CausticBurn, input.milliseconds, 30000);
    } else if (input.id == odyssey::kRtpcAgzGlitch && active_ && effects_permitted && !explicitly_non_player && !PlayerDockedInShip() && input.value > 0.5f) {
      if (Cue(input.milliseconds, 26, 400)) {
        PulseFor(input.object, input.milliseconds, 180, {.16f, .30f, .10f, .10f}, 0, 20, Aspect::CausticAndThargoid);
        ++stats_.accepted;
      }
    } else if (input.id == kAmmo && input.value >= 0) {
      if (active_ && effects_permitted && actor->attached && actor->inside && actor->first && actor->ammo_known && actor->fired && input.value > actor->ammo + .5f)
        PulseFor(input.object, input.milliseconds, 90, {.06f, .16f, .18f, 0}, 0, 20, Aspect::WeaponHandling, TriggerSlot::OnFootReload);
      actor->ammo = input.value; actor->ammo_known = true;
    }
    if (input.id == kTriggerOn && input.value == 0) StopHold(input.object);
    if (effects_permitted && ((input.id == kTriggerOn && input.value > 0) || (input.id == kTriggerDuration && input.value > 0)) && actor->attached && actor->inside)
      for (auto& hold : held_) if (hold.object == input.object) hold.deadline = input.milliseconds + 500;
    return;
  }

  if (input.kind == OnFootInputKind::Switch) {
    if (input.result != 1) return;
    const bool explicitly_non_player = actor->attached_known && !actor->attached;
    const bool fp_or_hud = actor->inside && !explicitly_non_player;
    if (input.id == kFirstPerson) {
      const bool first = input.state == kFirst, vehicle = input.state == kThird;
      if (actor->first != first || actor->vehicle_view != vehicle) ClearOwner(input.object, true);
      actor->first = first; actor->vehicle_view = vehicle;
    } else if (input.id == odyssey::kSwDockStatus) {
      if (input.state == odyssey::kSwDocked) {
        UpdateDockedActorCount(*actor, actor->attached, true);
        actor->docked = true;
        if (PlayerDockedInShip()) ClearDockedLoops(input.milliseconds);
      } else if (input.state == odyssey::kSwUndocked) {
        UpdateDockedActorCount(*actor, actor->attached, false);
        actor->docked = false;
      }
    } else if (input.id == odyssey::kSwGrenadeType) {
      actor->grenade_type = input.state;
    } else if (input.id == odyssey::kSwRepairTool) {
      actor->repair_cutting = input.state != odyssey::kSwIdle;
    } else if (input.id == odyssey::kSwPowerLink) {
      if (input.state == odyssey::kSwComplete && active_ && effects_permitted && actor->attached && (actor->inside || actor->first)) {
        StopLoopByKind(LoopKind::EnergyLink, input.milliseconds);
        PulseFor(input.object, input.milliseconds, 95, {.10f, .20f, 0, .24f}, 0, 20, Aspect::EnergyLink, TriggerSlot::OnFootPrimary);
        ++stats_.accepted;
      }
    } else if (input.id == odyssey::kRtpcEbreachProgress) {
      if (input.state == odyssey::kSwComplete && active_ && effects_permitted &&
          !explicitly_non_player && !PlayerDockedInShip()) {
        StopLoopByKind(LoopKind::EBreach, input.milliseconds);
        PulseFor(input.object, input.milliseconds, 110, {.10f, .18f, .06f, .06f}, 0, 20, Aspect::EBreach);
        ++stats_.accepted;
      }
    } else if (input.id == odyssey::kSwShieldActiveGroup) {
      // Used per-emitter: enemy shield state before HitNotify_i_Projectile, player shield state on HitNotify_s_projectile.
      actor->shield_active_known = true;
      actor->shield_active = (input.state == odyssey::kSwShieldActive || input.state == odyssey::kSwOn ||
                              input.state == odyssey::kSwYes || input.state == odyssey::kSwTrue);
    } else if (input.id == odyssey::kSwShieldStatus) {
      // Player suit shield_Status (Reformed = active; NoShield / pre_reformed / Timeout = inactive).
      const bool reformed = (input.state == odyssey::kSwShieldReformed);
      actor->shield_active_known = true;
      actor->shield_active = reformed;
      if (!explicitly_non_player) {
        player_shield_known_ = true;
        player_shield_active_ = reformed;
      }
    } else if (input.id == odyssey::kSwHealthLevel) {
      // Health_Level Switch on HUD_Vitals: Low (545371365) vs OK (1651971899).
      if (fp_or_hud) {
        if (input.state == odyssey::kSwHealthLow) {
          vital_low_health_ = true;
          player_health_level_ = 0.12f;
        } else if (input.state == odyssey::kSwHealthOk) {
          vital_low_health_ = false;
          vital_health_alarm_ = false;
          player_health_level_ = 1.0f;
        }
        SyncVitalsHeartbeat(input.object, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kSwBleedingOut) {
      actor->bleeding_out = (input.state == odyssey::kSwYes || input.state == odyssey::kSwTrue || input.state == odyssey::kSwOn);
      if (fp_or_hud) {
        vital_bleeding_out_ = actor->bleeding_out;
        SyncVitalsHeartbeat(input.object, input.milliseconds, effects_permitted);
      }
    } else if (input.id == odyssey::kSwCausticCockpit) {
      if (!explicitly_non_player) {
        if (input.state == odyssey::kSwCausticNoDamage) {
          StopLoopByKind(LoopKind::CausticBurn, input.milliseconds, 100);
        } else if (input.state == odyssey::kSwCausticDamaging && active_ && effects_permitted && !PlayerDockedInShip()) {
          StartLoop(input.object, LoopKind::CausticBurn, input.milliseconds, 30000);
        }
      }
    }
    return;
  }

  // Mounted Scorpion weapons explicitly use Third and attached=1. The saved
  // gun/rack emitters do not receive an on-foot inside=1 update. Do not relax
  // the on-foot gate, or accept the separate projectile/flyby event stream.
  if (input.kind == OnFootInputKind::Post && (input.id == 476288594 || input.id == 313889439)) {
    if (!input.playing || !active_ || !actor->attached || !actor->vehicle_view) { ++stats_.rejected; return; }
    if (input.id == 476288594) PulseFor(input.object, input.milliseconds, 60, {.04f, .07f, 0, .26f}, 0, 0, Aspect::ScorpionTurret, TriggerSlot::SrvPrimary);
    else if (Cue(input.milliseconds, 7)) PulseFor(input.object, input.milliseconds, 220, {.40f, .12f, .60f, 0}, 25, 35, Aspect::ScorpionMissile, TriggerSlot::SrvSecondary);
    ++stats_.accepted; return;
  }

  // Mounted Scarab dual plasma repeater turret (hpt_vehicle_plasmagun_lod0/lod1 — zero native
  // Motion195; large settlement turret 682275130u is excluded). Works in cockpit & turret view
  // for local player only (AudioHardpointWeapon sets AttachedToPlayer=1 and Third, never First).
  if (input.kind == OnFootInputKind::Post &&
      (input.id == odyssey::kEvScarabTurretFireLod0 || input.id == odyssey::kEvScarabTurretFireLod1)) {
    if (!input.playing || !active_ || !actor->attached || actor->first || PlayerDockedInShip()) {
      ++stats_.rejected; return;
    }
    if (Cue(input.milliseconds, 45, 45)) {
      PulseFor(input.object, input.milliseconds, 70, {.08f, .13f, .04f, .30f}, 0, 15, Aspect::ScarabTurret, TriggerSlot::SrvPrimary);
      ++stats_.accepted;
    }
    return;
  }

  if (input.kind != OnFootInputKind::Post) return;

  // Detached world emitters (grenades, explosions, whizzbys, turbolifts, Titan, limpets),
  // space/exploration events, and strictly player-only 1P Foley / HUD / GUI events.
  if (HandleSpatialPost(input, actor)) return;
  if (HandleSpaceOrGlobalPost(input, actor)) return;
  if (HandlePlayerFpOrHudPost(input, actor)) return;

  // Dual-use local on-foot gate (weapons, footsteps, landings, jetpack, 3P suit shield bubble):
  // strictly requires playing, active, attached=1, inside=1.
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
      DoubleTapFor(input.object, now, {.14f, .20f, 0, 0}, 45, 50, {.14f, .20f, 0, 0}, 45, 15, Aspect::Jetpack);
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
    PulseFor(input.object, now, pattern.duration, onset, 0, 0, Aspect::Weapons, TriggerSlot::OnFootPrimary);
    if (pattern.held) for (auto& hold : held_) if (!hold.object || hold.object == input.object) {
      hold = {input.object, now + 1500, sustain, Aspect::Weapons, TriggerSlot::OnFootPrimary}; break;
    }
    ++stats_.accepted; return;
  }

  // Discrete impulses & shaped pulses (including all 68/68 terrain footsteps & landings)
  HapticFrame value{};
  unsigned group = 0;
  std::uint64_t duration = 0, attack = 0, plateau = 0;
  Aspect aspect = Aspect::None;

  if (const auto surf = odyssey::MatchSurfaceEvent(input.id); surf.material != odyssey::SurfaceMaterial::None) {
    const auto& env = odyssey::kSurfaceEnvelopes[static_cast<std::size_t>(surf.material)];
    if (!surf.is_landing) {
      if (!actor->locomotion_known || !IsSprintLocomotion(actor->locomotion)) {
        ++stats_.rejected;
        return;
      }
      value = env.step_peak;
      if (actor->quiet_footsteps) value = HapticScale(value, 0.60f);
      if (actor->gravity_known && actor->gravity < 0.10f) {
        // Authored < 0.1G micro-G magnetic-boot lock click.
        value.high = HapticUnit(value.high + 0.04f);
      }
      duration = env.step_ms;
      plateau = 20;
      group = 0;
      aspect = Aspect::Footsteps;
    } else {
      value = env.land_peak;
      float scale = 1.0f;
      if (actor->gravity_known) {
        scale *= ClampRange(0.86f + 0.14f * actor->gravity, 0.86f, 1.28f);
      }
      if (actor->footplant_velocity_known) {
        scale *= ClampRange(0.86f + 0.06f * actor->footplant_velocity, 0.86f, 1.30f);
      }
      if (scale != 1.0f) value = ScaleGain(value, ClampRange(scale, 0.82f, 1.45f));
      duration = env.land_ms;
      plateau = 28;
      group = 2;
      aspect = Aspect::Landings;
    }
    if (Cue(now, group)) { PulseFor(input.object, now, duration, value, attack, plateau, aspect); ++stats_.accepted; }
    return;
  }

  if (odyssey::IsHardLandingEvent(input.id)) {
    value = {.64f, .50f, .14f, .14f}; duration = 230; attack = 10; plateau = 38; group = 52; aspect = Aspect::HardLandings;
  } else if (odyssey::IsCrouchOrBrushEvent(input.id)) {
    value = {.07f, .06f, 0, 0}; duration = 50; plateau = 20; group = 9; aspect = Aspect::CrouchAndFlora;
  } else {
    switch (input.id) {
      case 520481603u: case 520481629u:  // FOL_HUM_Jump_L/R (crisp takeoff push-off)
        value = {.18f, .22f, 0, 0}; duration = 95; plateau = 20; group = 1; aspect = Aspect::JumpTakeoff; break;
      case odyssey::kEvShieldActivated:
        player_shield_known_ = true; player_shield_active_ = true;
        actor->shield_active_known = true; actor->shield_active = true;
        value = {.10f, .15f, .08f, .08f}; duration = 150; plateau = 25; group = 4; aspect = Aspect::SuitShields; break;
      case odyssey::kEvShieldDeactivated:
        player_shield_known_ = true; player_shield_active_ = false;
        actor->shield_active_known = true; actor->shield_active = false;
        value = {.12f, .06f, 0, 0}; duration = 90; plateau = 20; group = 4; aspect = Aspect::SuitShields; break;
      case odyssey::kEvShieldBreakSelf:
        player_shield_known_ = true; player_shield_active_ = false;
        actor->shield_active_known = true; actor->shield_active = false;
        StopLoopByKind(LoopKind::ShieldRecharge, now);
        value = {.74f, .66f, .32f, .32f}; duration = 380; attack = 8; plateau = 45; group = 4; aspect = Aspect::SuitShields; break;
      default:
        return;
    }
  }
  if (Cue(now, group)) { PulseFor(input.object, now, duration, value, attack, plateau, aspect); ++stats_.accepted; }
}

HapticFrame OnFootHaptics::Sample(std::uint64_t now, HapticFrame* categories, SeatEffects* seat, fx::Sources* sources) noexcept {
  if (!active_) return {};
  // The loop deadline retires the final axis. Only expire individual axes while others are live.
  if (now < ActiveSrvThrustersUntil()) ExpireSrvThrusters(now);
  HapticFrame result{};
  const auto add = [&](Aspect aspect, HapticFrame frame, HapticFrame raw) {
    result = HapticMaximum(result, frame);
    if (!categories && !sources) return;
    unsigned group = 3;
    if ((aspect >= Aspect::Footsteps && aspect <= Aspect::Turbolift) || aspect == Aspect::SrvThrusters ||
        aspect == Aspect::FsdSupercharge) group = 0;
    if ((aspect >= Aspect::Weapons && aspect <= Aspect::Grenades) ||
        (aspect >= Aspect::ScarabTurret && aspect <= Aspect::ScorpionMissile)) group = 1;
    if ((aspect >= Aspect::NearbyExplosions && aspect <= Aspect::HitConfirmations) ||
        aspect == Aspect::SrvShields || aspect == Aspect::ShipShieldImpacts) group = 2;
    if (categories) categories[group] = HapticMaximum(categories[group], frame);
    if (!sources || (aspect==Aspect::ManifestScanner && scales_.manifest_scanner==0.0f)) return;
    auto kind = group==0 ? fx::Movement : group==1 ? fx::Weapons : fx::Other;
    if (aspect==Aspect::Landings || aspect==Aspect::HardLandings) kind=fx::Landing;
    else if (aspect==Aspect::FsdSupercharge) kind=fx::Travel;
    else if (aspect==Aspect::ShipShieldImpacts || aspect==Aspect::SrvShields || aspect==Aspect::SuitShields) kind=fx::Shields;
    else if (aspect==Aspect::IncomingDamage) kind=fx::Damage;
    else if ((aspect>=Aspect::ArcCutter && aspect<=Aspect::EBreach) ||
             (aspect>=Aspect::SurfaceScannerDSS && aspect<=Aspect::LimpetContact) ||
             aspect==Aspect::FuelScooping || aspect==Aspect::SrvCargoScoop || aspect==Aspect::RhinoMiningRig) kind=fx::Equipment;
    sources->Add(group+1,kind,frame,raw);
  };
  for (auto& pulse : pulses_) {
    if (pulse.end <= now) { pulse = {}; continue; }
    if (now >= pulse.start && pulse.end > pulse.start) {
      const auto elapsed = now - pulse.start, duration = pulse.end - pulse.start;
      float gain = static_cast<float>(pulse.end - now) / static_cast<float>(duration);
      if ((pulse.attack || pulse.plateau) && pulse.attack + pulse.plateau < duration) {
        if (pulse.attack && elapsed < pulse.attack)
          gain = static_cast<float>(elapsed) / static_cast<float>(pulse.attack);
        else if (elapsed < pulse.attack + pulse.plateau)
          gain = 1.0f;
        else
          gain = static_cast<float>(pulse.end - now) / static_cast<float>(duration - pulse.attack - pulse.plateau);
      }
      if (seat && pulse.start >= seat->since) {
        const auto level = HapticUnit(std::max(pulse.peak.low, pulse.peak.high) * gain);
        if (pulse.aspect == Aspect::Landings || pulse.aspect == Aspect::HardLandings)
          seat->landing = std::max(seat->landing, level);
        if (pulse.aspect == Aspect::IncomingDamage && pulse.start >= seat->hit_start) {
          seat->hit = elapsed < 80 ? level : 0;
          seat->hit_start = pulse.start;
        }
        if (pulse.aspect == Aspect::ShipShieldImpacts)
          seat->impacts = std::max(seat->impacts, level);
        if (pulse.aspect == Aspect::ScarabTurret || pulse.aspect == Aspect::ScorpionTurret ||
            pulse.aspect == Aspect::ScorpionMissile)
          seat->turret = std::max(seat->turret, HapticUnit(level * 2.5f));
        if (pulse.aspect == Aspect::SrvShields) seat->srv_shields=std::max(seat->srv_shields,level);
        if (pulse.aspect == Aspect::RhinoMiningRig || pulse.aspect == Aspect::SrvCargoScoop)
          seat->rig=std::max(seat->rig,level);
        if (pulse.aspect == Aspect::SrvThrusters ||
            pulse.aspect == Aspect::ScorpionBoarding)
          seat->srv = std::max(seat->srv, level);
        if (pulse.aspect == Aspect::LimpetContact || pulse.aspect == Aspect::FuelScooping)
          seat->equipment = std::max(seat->equipment, level);
      }
      const float eff = EffectiveScale(pulse.aspect);
      if (eff > 0.0f || sources) {
        const auto frame = SwapTriggersIf(ScaleGain(pulse.peak, gain * eff),
                                          trigger_routing_.Swaps(pulse.trigger_slot));
        add(pulse.aspect, frame, SwapTriggersIf(ScaleGain(pulse.peak,gain),trigger_routing_.Swaps(pulse.trigger_slot)));
      }
    }
  }
  for (auto& hold : held_) {
    if (hold.object && now >= hold.deadline) { hold = {}; ++stats_.expired_holds; }
    if (hold.object) {
      const float eff = EffectiveScale(hold.aspect);
      if (eff > 0.0f || sources) {
        const auto frame = SwapTriggersIf(ScaleGain(hold.value, eff),
                                          trigger_routing_.Swaps(hold.trigger_slot));
        add(hold.aspect, frame, SwapTriggersIf(hold.value,trigger_routing_.Swaps(hold.trigger_slot)));
      }
    }
  }
  const float jetpack_eff = EffectiveScale(Aspect::Jetpack);
  for (auto& jetpack : jetpacks_) if (jetpack.object) {
    if (jetpack.stopping && now >= jetpack.cutoff && now - jetpack.cutoff >= 100) { jetpack = {}; continue; }
    if (now >= jetpack.deadline) { jetpack = {}; ++stats_.expired_holds; continue; }
    if (jetpack_eff > 0.0f || sources) {
      const auto raw=JetpackValue(jetpack,now);
      add(Aspect::Jetpack,ScaleGain(raw,jetpack_eff),raw);
    }
  }
  for (auto& loop : loops_) if (loop.kind != LoopKind::None) {
    const std::uint64_t fade = loop.fade_ms ? loop.fade_ms : LoopFadeMs(loop.kind);
    if (loop.stopping && now >= loop.cutoff && now - loop.cutoff >= fade) { loop = {}; continue; }
    if (now >= loop.deadline) {
      if (loop.kind == LoopKind::SrvThrusters) {
        ResetSrvThrusters(false);
      }
      loop = {}; ++stats_.expired_holds; continue;
    }
    const auto aspect = LoopAspect(loop.kind);
    const float eff = EffectiveScale(aspect);
    float* destination = nullptr;
    if (seat && loop.start >= seat->since) {
      switch (aspect) {
        case Aspect::RhinoMiningRig: destination = &seat->rig; break;
        case Aspect::SrvThrusters: case Aspect::ScorpionBoarding: destination = &seat->srv; break;
        case Aspect::FuelScooping: destination = &seat->equipment; break;
        case Aspect::FsdSupercharge: destination = &seat->travel; break;
        case Aspect::ShipShieldImpacts: destination = &seat->impacts; break;
        default: break;
      }
    }
    if (eff > 0.0f || destination || sources) {
      const auto value = LoopValue(loop, now);
      if (destination) *destination = std::max(*destination,HapticUnit(std::max(value.low,value.high)));
      if (eff <= 0.0f && !sources) continue;
      const auto frame = SwapTriggersIf(ScaleGain(value, eff),
                                        trigger_routing_.Swaps(LoopTriggerSlot(loop.kind)));
      add(aspect, frame, SwapTriggersIf(value,trigger_routing_.Swaps(LoopTriggerSlot(loop.kind))));
    }
  }
  if (seat) {
    seat->srv_motion=seat->srv;
    seat->srv=std::max({seat->srv,seat->rig,seat->srv_shields});
  }
  return result;
}

void OnFootHaptics::AcceptTelemetryMetadata(const OnFootInput& input) noexcept {
  if (input.kind == OnFootInputKind::State) {
    if (input.result != 1) return;
    if (input.id == odyssey::kStPlayerLocation) {
      player_location_ = input.state;
      if (PlayerDockedInShip()) ClearTelemetryTransientState(PlayerDockedInOrbitalBay());
    } else if (input.id == odyssey::kStOnFootLocation) {
      location_state_ = input.state;
      if (input.state == odyssey::kStSocialSpace || input.state == odyssey::kStHangar) {
        ClearTelemetryTransientState(true);
      }
    } else if (input.id == odyssey::kStOnFootDeath || input.id == odyssey::kStOnFootDeathSlow) {
      death_state_ = input.state;
      if (IsDeathStateValue(input.state)) ClearTelemetryTransientState(true);
    } else if (input.id == odyssey::kStPlayerVesselShutdown) {
      vessel_shutdown_state_ = input.state;
      if (input.state == odyssey::kStShutDown) ClearTelemetryTransientState(true);
    }
    return;
  }
  if (!ValidObject(input.object)) return;
  auto* actor = Find(input.object);
  if (input.kind == OnFootInputKind::Register) {
    if (input.result != 1) return;
    if (actor) {
      if (actor->registered && actor->attached && actor->docked && docked_actor_count_ > 0) --docked_actor_count_;
      if (telemetry_rig_active_object_ == input.object) {
        telemetry_rig_active_object_ = 0;
        telemetry_rig_active_deadline_ms_ = 0;
      }
      *actor = {};
    } else {
      for (auto& candidate : actors_) {
        if (!candidate.registered) { actor = &candidate; break; }
      }
      if (!actor) {
        // Evict an unattached/non-docked slot first so telemetry-only mode never
        // overflows or drops the player's own docked/attached emitters.
        actor = &actors_[0];
        for (auto& candidate : actors_) {
          if (!candidate.attached && !candidate.docked) { actor = &candidate; break; }
        }
        if (actor->registered && actor->attached && actor->docked && docked_actor_count_ > 0) --docked_actor_count_;
      }
    }
    *actor = {};
    actor->object = input.object;
    actor->registered = true;
    return;
  }
  if (input.kind == OnFootInputKind::Unregister) {
    if (input.result != 1) return;
    if (telemetry_rig_active_object_ == input.object) {
      telemetry_rig_active_object_ = 0;
      telemetry_rig_active_deadline_ms_ = 0;
    }
    if (actor) {
      if (actor->attached && actor->docked && docked_actor_count_ > 0) --docked_actor_count_;
      *actor = {};
    }
    return;
  }
  if (!actor) return;
  if (input.kind == OnFootInputKind::Parameter) {
    if (input.result != 1 || !std::isfinite(input.value)) return;
    if (input.id == kAttached) {
      const bool next_attached = input.value == 1;
      UpdateDockedActorCount(*actor, next_attached, actor->docked);
      actor->attached_known = true;
      actor->attached = next_attached;
    } else if (input.id == kInside) {
      actor->inside = input.value == 1;
    }
    return;
  }
  if (input.kind == OnFootInputKind::Switch) {
    if (input.result != 1) return;
    if (input.id == odyssey::kSwDockStatus) {
      if (input.state == odyssey::kSwDocked) {
        UpdateDockedActorCount(*actor, actor->attached, true);
        actor->docked = true;
        if (PlayerDockedInShip()) ClearTelemetryTransientState(PlayerDockedInOrbitalBay());
      } else if (input.state == odyssey::kSwUndocked) {
        UpdateDockedActorCount(*actor, actor->attached, false);
        actor->docked = false;
      }
    }
  }
}

TelemetryEvent OnFootHaptics::ClassifyPostForTelemetry(const OnFootInput& input) noexcept {
  TelemetryEvent out{};
  out.tick_ms = input.milliseconds;
  out.game_object = input.object;
  out.event_id = input.id;
  out.kind = PublishedEventKind::Post;
  const bool has_spatial = input.distance >= 0.0f && std::isfinite(input.distance);
  out.distance_m = has_spatial ? input.distance : -1.0f;
  out.azimuth = (has_spatial && std::isfinite(input.azimuth)) ? ClampRange(input.azimuth, -1.0f, 1.0f) : 0.0f;

  const Actor* actor = ValidObject(input.object) ? Find(input.object) : nullptr;
  const bool attached = actor && actor->attached;
  const bool inside = actor && actor->inside;
  const bool explicitly_non_player = actor && actor->attached_known && !actor->attached;
  const bool docked_in_ship = PlayerDockedInShip();
  const bool docked_in_orbital_bay = PlayerDockedInOrbitalBay();

  if (input.playing != 0) out.flags |= kEventFlagPlaying;
  if (attached) out.flags |= kEventFlagAttachedToPlayer;
  if (inside) out.flags |= kEventFlagInsidePlayer;
  if (docked_in_ship) out.flags |= kEventFlagDockedInShip;
  if (has_spatial) out.flags |= kEventFlagHasSpatial;

  const auto now = input.milliseconds;
  const bool rig_in_range = attached || (has_spatial && out.distance_m <= 30.0f);

  switch (input.id) {
    case odyssey::kEvMiningRigDeployBarStart:
      out.semantic_id = SemanticEventId::MiningRigDeployBarStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship) {
        telemetry_rig_deploy_bar_seen_ = true;
        telemetry_rig_deploy_bar_ms_ = now;
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvMiningRigDeployBarStop:
      out.semantic_id = SemanticEventId::MiningRigDeployBarStop;
      if (input.playing && !explicitly_non_player) {
        if (telemetry_rig_deploy_bar_seen_) telemetry_rig_deploy_bar_ms_ = now;
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvMiningRigSpawned: {
      out.semantic_id = SemanticEventId::MiningRigSpawned;
      const bool recent_deploy_bar = !has_spatial && telemetry_rig_deploy_bar_seen_ &&
                                     now >= telemetry_rig_deploy_bar_ms_ &&
                                     (now - telemetry_rig_deploy_bar_ms_) <= 2500;
      if (input.playing && !explicitly_non_player && !docked_in_ship && (rig_in_range || recent_deploy_bar)) {
        const bool is_dup = telemetry_rig_spawned_seen_ &&
                            now >= telemetry_rig_spawned_ms_ &&
                            (now - telemetry_rig_spawned_ms_) < 500;
        if (is_dup) {
          out.flags |= kEventFlagDuplicate;
        } else {
          telemetry_rig_spawned_seen_ = true;
          telemetry_rig_spawned_ms_ = now;
          out.flags |= kEventFlagLocalVerified;
        }
      }
      break;
    }
    case odyssey::kEvMiningRigUnpackStart:
      out.semantic_id = SemanticEventId::MiningRigUnpackStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship && rig_in_range) {
        if (ValidObject(input.object)) {
          telemetry_rig_active_object_ = input.object;
          telemetry_rig_active_deadline_ms_ = now + 4000;
        }
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvMiningRigUnpackStop: {
      out.semantic_id = SemanticEventId::MiningRigUnpacked;
      const bool owned_active_rig = ValidObject(input.object) &&
                                    telemetry_rig_active_object_ == input.object &&
                                    now < telemetry_rig_active_deadline_ms_;
      if (input.playing && !explicitly_non_player && (owned_active_rig || (!docked_in_ship && rig_in_range))) {
        if (owned_active_rig) {
          telemetry_rig_active_object_ = 0;
          telemetry_rig_active_deadline_ms_ = 0;
        }
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    }
    case odyssey::kEvMiningRigPackStart:
      out.semantic_id = SemanticEventId::MiningRigPackStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship && rig_in_range) {
        if (ValidObject(input.object)) {
          telemetry_rig_active_object_ = input.object;
          telemetry_rig_active_deadline_ms_ = now + 4000;
        }
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvMiningRigPackStop: {
      out.semantic_id = SemanticEventId::MiningRigPacked;
      const bool owned_active_rig = ValidObject(input.object) &&
                                    telemetry_rig_active_object_ == input.object &&
                                    now < telemetry_rig_active_deadline_ms_;
      if (input.playing && !explicitly_non_player && (owned_active_rig || (!docked_in_ship && rig_in_range))) {
        if (owned_active_rig) {
          telemetry_rig_active_object_ = 0;
          telemetry_rig_active_deadline_ms_ = 0;
        }
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    }
    case odyssey::kEvSrvCargoScoopDeployed:
      out.semantic_id = SemanticEventId::SrvCargoScoopDeployed;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvSrvCargoScoopRetracted:
      out.semantic_id = SemanticEventId::SrvCargoScoopRetracted;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvScorpionWheelsLeftStowStart:
      out.semantic_id = SemanticEventId::ScorpionWheelsStowStart;
      if (input.playing && !explicitly_non_player && !docked_in_orbital_bay) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvScorpionWheelsLeftDeployStart:
      out.semantic_id = SemanticEventId::ScorpionWheelsDeployStart;
      if (input.playing && !explicitly_non_player && !docked_in_orbital_bay) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvScorpionOriginStowStart:
      out.semantic_id = SemanticEventId::ScorpionBayStowStart;
      if (input.playing && !explicitly_non_player && !docked_in_orbital_bay) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvScorpionOriginDeployStart:
      out.semantic_id = SemanticEventId::ScorpionBayDeployStart;
      if (input.playing && !explicitly_non_player && !docked_in_orbital_bay) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvScorpionAutoRotateStart:
      out.semantic_id = SemanticEventId::ScorpionAutoRotateStart;
      if (!explicitly_non_player && !docked_in_orbital_bay) {
        telemetry_scorpion_autorotate_active_ = true;
        telemetry_scorpion_autorotate_ms_ = now;
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvScorpionAutoRotateStop: {
      out.semantic_id = SemanticEventId::ScorpionAutoRotateStop;
      const bool autorotate_live = telemetry_scorpion_autorotate_active_ &&
                                   now >= telemetry_scorpion_autorotate_ms_ &&
                                   (now - telemetry_scorpion_autorotate_ms_) <= 3500;
      if (!autorotate_live) telemetry_scorpion_autorotate_active_ = false;
      if (!explicitly_non_player && autorotate_live && !docked_in_orbital_bay) {
        telemetry_scorpion_autorotate_active_ = false;
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    }
    case odyssey::kEvFuelReplenishStart:
      out.semantic_id = SemanticEventId::FuelScoopStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvFuelReplenishStop:
      out.semantic_id = SemanticEventId::FuelScoopStop;
      if (input.playing && !explicitly_non_player) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvFuelTankFull:
      out.semantic_id = SemanticEventId::FuelTankFull;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvFsdSuperchargeStart:
      out.semantic_id = SemanticEventId::FsdSuperchargeStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvFsdSuperchargeStop:
      out.semantic_id = SemanticEventId::FsdSuperchargeStop;
      if (input.playing && !explicitly_non_player) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvSaaFireProbe:
      out.semantic_id = SemanticEventId::DssProbeLaunched;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvDssComplete:
      out.semantic_id = SemanticEventId::DssPlanetMapped;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvCodexScanSuccess:
      out.semantic_id = SemanticEventId::CodexScanComplete;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvLimpetProspectorDataStart:
      out.semantic_id = SemanticEventId::LimpetProspectorLatch;
      if (input.playing && !explicitly_non_player && !docked_in_ship && (!has_spatial || out.distance_m <= 4500.0f)) {
        out.flags |= kEventFlagLocalVerified;
      }
      break;
    case odyssey::kEvLimpetAttachHatchStart:
      out.semantic_id = SemanticEventId::LimpetHatchBreakerStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvLimpetAttachHatchStop:
      out.semantic_id = SemanticEventId::LimpetHatchBreakerStop;
      if (input.playing && !explicitly_non_player) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvEscapePodStart:
      out.semantic_id = SemanticEventId::EscapePodLaunch;
      if (input.playing && !explicitly_non_player) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvManifestScanLoop:
      out.semantic_id = SemanticEventId::ManifestScanStart;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvManifestScanComplete:
      out.semantic_id = SemanticEventId::ManifestScanComplete;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvManifestScanEvaded:
      out.semantic_id = SemanticEventId::ManifestScanEvaded;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    case odyssey::kEvManifestJamSuccess:
      out.semantic_id = SemanticEventId::ManifestJamSuccess;
      if (input.playing && !explicitly_non_player && !docked_in_ship) out.flags |= kEventFlagLocalVerified;
      break;
    default:
      break;
  }
  return out;
}
}  // namespace edtrace
