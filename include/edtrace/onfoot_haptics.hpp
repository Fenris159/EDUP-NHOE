#pragma once
#include "edtrace/bindings_triggers.hpp"
#include "edtrace/event_bridge.hpp"
#include "edtrace/haptic_frame.hpp"
#include "edtrace/haptics_config.hpp"
#include <array>
#include <cstdint>

namespace edtrace {
enum class OnFootInputKind : std::uint32_t {
  Post,
  Parameter,
  Switch,
  Register,
  Unregister,
  StopPlayedEvent,
  State
};
struct ShipWeaponAdmission {
  std::uint64_t activity = 0;
  std::uint32_t generation = 0;
  bool tracked = false, overlapping = false, owns_gate = false;
};
struct OnFootInput {
  OnFootInputKind kind = OnFootInputKind::Post;
  std::uint64_t object = 0, milliseconds = 0;
  std::uint32_t id = 0, state = 0, playing = 0;
  std::int32_t result = 0;
  float value = 0;
  ShipWeaponAdmission ship{};
  float distance = -1.0f, azimuth = 0.0f;
};
struct OnFootHapticsStats {
  std::uint64_t accepted = 0, rejected = 0, duplicate_cues = 0, expired_holds = 0, actor_overflows = 0;
};

// Pure event/clock policy. Call from one worker; callbacks enqueue records.
// Marker requests never establish ownership from an authored default.
class OnFootHaptics {
 public:
  void SetActive(bool active) noexcept;
  bool LocalShipEmitter(std::uint64_t object) noexcept {
    const auto* actor = Find(object);
    return actor && (actor->attached_known ? actor->attached : actor->inside) && !PlayerDockedInShip();
  }
  bool AllowVehicleCue(std::uint64_t object) noexcept {
    const auto* actor = Find(object);
    return !(actor && actor->attached_known && !actor->attached) && !PlayerDockedInShip();
  }
  void SetScales(const OnFootCategoryScales& scales) noexcept { scales_ = scales; }
  void SetTriggerRouting(const TriggerRouting& routing) noexcept { trigger_routing_ = routing; }
  TriggerRouting GetTriggerRouting() const noexcept { return trigger_routing_; }
  void Accept(const OnFootInput& input, bool effects_permitted = true) noexcept;
  // Metadata-only tracker for telemetry-only sessions (!onfoot_configured):
  // tracks actor registration/attachment/docking and global states without
  // mutating haptic statistics or faulting on actor table overflow.
  void AcceptTelemetryMetadata(const OnFootInput& input) noexcept;
  TelemetryEvent ClassifyPostForTelemetry(const OnFootInput& input) noexcept;
  HapticFrame Sample(std::uint64_t milliseconds, HapticFrame* categories = nullptr, SeatEffects* seat = nullptr, fx::Sources* sources = nullptr) noexcept;
  void Reset() noexcept;
  std::uint64_t SrvThrustersUntil() const noexcept {
    return std::max({srv_vertical_until_, srv_pitch_until_, srv_roll_until_});
  }
  std::uint64_t ActiveSrvThrustersUntil() const noexcept {
    return srv_wheels_on_ground_known_ && srv_wheels_on_ground_ > 0.5f
        ? srv_vertical_until_
        : SrvThrustersUntil();
  }
  OnFootHapticsStats Stats() const noexcept { return stats_; }
 private:
  enum class Aspect : std::uint8_t {
    None = 0,
    Footsteps,
    JumpTakeoff,
    Landings,
    HardLandings,
    CrouchAndFlora,
    Jetpack,
    Turbolift,
    Weapons,
    WeaponHandling,
    Melee,
    Grenades,
    NearbyExplosions,
    BulletWhizzbys,
    IncomingDamage,
    SuitShields,
    HitConfirmations,
    ArcCutter,
    EnergyLink,
    ProfileAnalyser,
    GeneticSampler,
    EBreach,
    VitalsAndHeartbeat,
    VisorAndAirlock,
    PickupsAndUI,
    ConflictZones,
    ShipShieldImpacts,
    FuelScooping,
    FsdSupercharge,
    SurfaceScannerDSS,
    SystemScannerFSS,
    CompositionScanner,
    ManifestScanner,
    Limpets,
    LimpetContact,
    HatchBreakerAlarm,
    Interdiction,
    CausticAndThargoid,
    EscapePod,
    ScarabTurret,
    ScorpionTurret,
    ScorpionMissile,
    SrvThrusters,
    SrvCargoScoop,
    SrvShields,
    ScorpionBoarding,
    RhinoMiningRig
  };
  enum class LoopKind : std::uint8_t {
    None = 0,
    ArcCutter,
    EnergyLink,
    AnalyserScan,
    DataTransfer,
    GeneticSample,
    EBreach,
    LauncherLockon,
    ShieldRecharge,
    LowVitalsHeartbeat,
    CzCapturing,
    CzContested,
    Turbolift,
    CausticBurn,
    EscapePod,
    FuelScoop,
    FsdSupercharge,
    CodexScan,
    ManifestScan,
    LimpetAttach,
    LimpetHatchBreaker,
    MotherlodeScan,
    ShipShieldBeam,
    ShipShieldMultiBeam,
    SrvThrusters,
    ScorpionWheelsStow,
    ScorpionWheelsDeploy,
    ScorpionBayAutoRotate,
    ScorpionBayLift,
    MiningRigDeployCharge,
    MiningRigMechanism
  };
  struct Actor {
    std::uint64_t object = 0;
    bool registered = false, attached_known = false, attached = false, inside = false, first = false, vehicle_view = false;
    bool docked = false;
    bool ammo_known = false, fired = false, locomotion_known = false;
    bool gravity_known = false, footplant_velocity_known = false, quiet_footsteps = false, fuel_known = false;
    bool wpn_suppressed = false, wpn_boosted = false;
    bool repair_cutting = false, shield_active_known = false, shield_active = true;
    bool bleeding_out = false, data_out_of_range = false;
    bool analyser_trigger_held = false, analyser_analysis_in_progress = false, analyser_steal_in_progress = false;
    float ammo = 0, locomotion = 0, gravity = 1.0f, footplant_velocity = 0;
    float jetpack_fuel = 1.0f, powerlink_progress = 0, analyser_progress = 0;
    float fieldsampler_speed = 1.0f, ebreach_progress = 0, lockon_prop = 0, shield_prop = 1.0f;
    float health_level = 1.0f, bleedout_prop = 0, caustic_strength = 0.5f;
    float drone_task_progress = 0.0f, motherlode_scan_prop = 0.0f;
    std::uint32_t grenade_type = 0;
    std::uint64_t last_start = 0;
    bool started = false;
  };
  struct Pulse {
    std::uint64_t object = 0, start = 0, end = 0;
    HapticFrame peak{};
    std::uint64_t attack = 0, plateau = 0;
    Aspect aspect = Aspect::None;
    TriggerSlot trigger_slot = TriggerSlot::None;
  };
  struct Held {
    std::uint64_t object = 0, deadline = 0;
    HapticFrame value{};
    Aspect aspect = Aspect::None;
    TriggerSlot trigger_slot = TriggerSlot::None;
  };
  struct Jetpack {
    std::uint64_t object = 0, start = 0, deadline = 0, cutoff = 0;
    bool stopping = false;
    HapticFrame cutoff_value{};
  };
  struct Loop {
    std::uint64_t object = 0, start = 0, deadline = 0, cutoff = 0;
    LoopKind kind = LoopKind::None;
    bool stopping = false;
    HapticFrame cutoff_value{};
    float azimuth = 0.0f;
    float gain = 1.0f;
    std::uint64_t fade_ms = 0;
  };
  Actor* Find(std::uint64_t object) noexcept;
  void ClearOwner(std::uint64_t object, bool keep_ship_loops = false) noexcept;
  void ClearDockedLoops(std::uint64_t now) noexcept;
  void ClearTelemetryTransientState(bool clear_autorotate) noexcept;
  void UpdateDockedActorCount(const Actor& actor, bool next_attached, bool next_docked) noexcept;
  bool PlayerDockedInShip() const noexcept;
  bool PlayerDockedInOrbitalBay() const noexcept;
  static std::uint64_t LoopFadeMs(LoopKind kind) noexcept;
  void PulseFor(std::uint64_t object, std::uint64_t now, std::uint64_t duration, HapticFrame peak,
                std::uint64_t attack = 0, std::uint64_t plateau = 0, Aspect aspect = Aspect::None,
                TriggerSlot trigger_slot = TriggerSlot::None) noexcept;
  void PulseAt(std::uint64_t object, std::uint64_t now, std::uint64_t start, std::uint64_t duration, HapticFrame peak,
               std::uint64_t attack = 0, std::uint64_t plateau = 0, Aspect aspect = Aspect::None,
               TriggerSlot trigger_slot = TriggerSlot::None) noexcept;
  void DoubleTapFor(std::uint64_t object, std::uint64_t now, HapticFrame first, std::uint64_t first_ms,
                    std::uint64_t gap_ms, HapticFrame second, std::uint64_t second_ms,
                    std::uint64_t plateau = 0, Aspect aspect = Aspect::None,
                    TriggerSlot trigger_slot = TriggerSlot::None) noexcept;
  float EffectiveScale(Aspect aspect) const noexcept;
  static Aspect LoopAspect(LoopKind kind) noexcept;
  static TriggerSlot LoopTriggerSlot(LoopKind kind) noexcept;
  void StopHold(std::uint64_t object) noexcept;
  bool Cue(std::uint64_t now, unsigned group, std::uint64_t min_interval_ms = 30) noexcept;
  HapticFrame JetpackValue(const Jetpack& jetpack, std::uint64_t now) noexcept;
  void StartJetpack(std::uint64_t object, std::uint64_t now) noexcept;
  void StopJetpack(std::uint64_t object, std::uint64_t now) noexcept;
  HapticFrame LoopValue(const Loop& loop, std::uint64_t now) noexcept;
  void StartLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms,
                 float azimuth = 0.0f, float gain = 1.0f) noexcept;
  void RenewLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept;
  void RenewLoopByKind(LoopKind kind, std::uint64_t now, std::uint64_t watchdog_ms) noexcept;
  bool StopLoop(std::uint64_t object, LoopKind kind, std::uint64_t now, std::uint64_t fade_ms = 0) noexcept;
  void StopLoopByKind(LoopKind kind, std::uint64_t now, std::uint64_t fade_ms = 0) noexcept;
  void SyncVitalsHeartbeat(std::uint64_t object, std::uint64_t now, bool effects_permitted) noexcept;
  void ResetSrvThrusters(bool clear_wheels) noexcept;
  void ExpireSrvThrusters(std::uint64_t now) noexcept;
  void UpdateSrvThrusters(std::uint64_t object, std::uint32_t rtpc_id, float raw_value,
                          std::uint64_t now, bool effects_permitted) noexcept;
  void HandleGlobalParameter(const OnFootInput& input, bool effects_permitted) noexcept;
  bool HandleSpatialPost(const OnFootInput& input, Actor* actor) noexcept;
  bool HandleSpaceOrGlobalPost(const OnFootInput& input, Actor* actor) noexcept;
  bool HandlePlayerFpOrHudPost(const OnFootInput& input, Actor* actor) noexcept;
  void HandleState(const OnFootInput& input, bool effects_permitted) noexcept;

  std::array<Actor, 2048> actors_{};
  std::array<Pulse, 96> pulses_{};
  std::array<Held, 8> held_{};
  std::array<Jetpack, 8> jetpacks_{};
  std::array<Loop, 16> loops_{};
  static constexpr std::size_t kCueGroupCount = 64;
  std::array<std::uint64_t, kCueGroupCount> last_cue_{};
  std::array<bool, kCueGroupCount> cue_seen_{};
  std::uint32_t location_state_ = 0;
  std::uint32_t player_location_ = 0;
  std::uint32_t death_state_ = 0;
  std::uint32_t vessel_shutdown_state_ = 0;
  bool player_shield_known_ = false;
  bool player_shield_active_ = false;
  bool vital_low_health_ = false;
  bool vital_low_oxygen_ = false;
  bool vital_bleeding_out_ = false;
  bool vital_health_alarm_ = false;
  float player_health_level_ = 1.0f;
  float global_shield_prop_ = 0.5f;
  float global_lockon_prop_ = 0.5f;
  float caustic_strength_ = 0.5f;
  float cz_capture_progress_ = 0.0f;
  float oxygen_prop_ = 0.5f;
  float scooping_rate_ = 0.5f;
  float codex_scan_progress_ = 0.0f;
  float manifest_scan_progress_ = 0.0f;
  bool manifest_scan_out_of_range_ = false;
  float ship_size_ = 0.0f;
  bool ship_shield_known_ = false;
  bool ship_shield_percent_scale_ = false;
  std::array<bool, 16> rtpc_percent_scale_{};
  float ship_shield_strength_ = 1.0f;
  float drone_task_progress_ = 0.0f;
  float motherlode_scan_prop_ = 0.0f;
  float srv_trigger_thruster_ = 0.0f;
  float srv_pitch_thruster_ = 0.0f;
  float srv_roll_thruster_ = 0.0f;
  float srv_wheels_on_ground_ = 0.0f;
  bool srv_wheels_on_ground_known_ = false;
  bool srv_thruster_active_ = false;
  std::uint64_t srv_vertical_until_ = 0, srv_pitch_until_ = 0, srv_roll_until_ = 0;
  bool rig_deploy_bar_seen_ = false;
  std::uint64_t last_rig_deploy_bar_ms_ = 0;
  bool telemetry_rig_deploy_bar_seen_ = false;
  std::uint64_t telemetry_rig_deploy_bar_ms_ = 0;
  std::uint64_t telemetry_rig_spawned_ms_ = 0;
  bool telemetry_rig_spawned_seen_ = false;
  std::uint64_t telemetry_rig_active_object_ = 0;
  std::uint64_t telemetry_rig_active_deadline_ms_ = 0;
  bool telemetry_scorpion_autorotate_active_ = false;
  std::uint64_t telemetry_scorpion_autorotate_ms_ = 0;
  std::size_t docked_actor_count_ = 0;
  bool active_ = false;
  OnFootCategoryScales scales_{};
  TriggerRouting trigger_routing_{};
  OnFootHapticsStats stats_{};
};
}  // namespace edtrace
