#pragma once
#include "edtrace/feedback_routes.hpp"
#include "edtrace/bindings_triggers.hpp"
#include "edtrace/comfort_limiter.hpp"
#include "edtrace/controller_choice.hpp"
#include "edtrace/proxy_chain.hpp"
#include "edtrace/ffb_mapping.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace edtrace {

// Statically audited Frontier Motion195 soundbank categories (all 253 native
// Motion195 SoundIDs in EliteDangerous64.exe: 214 mapped into 9 specific
// gameplay categories, plus Other as the fallback for remaining shared voices).
enum class NativeMotionCategory : std::uint8_t {
  Other = 0,
  ShipWeapons,
  ShipImpacts,
  ShipEnginesAndModules,
  FsdAndSupercruise,
  DockingAndStations,
  Srv,
  Explosions,
  ThargoidAndEnvironment,
  TransitionsAndUI,
  Count
};

struct NativeHapticsConfig {
  // Multipliers in [0.0, 2.0] (INI 0..200, default 100 = unmodified Frontier output).
  float strength = 1.0f;
  float main_motors = 1.0f;
  float trigger_motors = 1.0f;
  std::array<float, static_cast<std::size_t>(NativeMotionCategory::Count)> categories{
      1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};

  float EffectiveMainScale() const noexcept {
    const float value = strength * main_motors;
    return value <= 0.0f ? 0.0f : value >= 4.0f ? 4.0f : value;
  }
  float EffectiveTriggerScale() const noexcept {
    const float value = strength * trigger_motors;
    return value <= 0.0f ? 0.0f : value >= 4.0f ? 4.0f : value;
  }
  float& Category(NativeMotionCategory category) noexcept {
    return categories[static_cast<std::size_t>(category)];
  }
  float Category(NativeMotionCategory category) const noexcept {
    return categories[static_cast<std::size_t>(category)];
  }
};

// Per-aspect multipliers for OnFootHaptics (covers On-Foot, Space, SRV, and
// incoming player ship shield impacts). Default 1.0f everywhere preserves exact
// baseline unit-test behavior when used standalone.
struct OnFootCategoryScales {
  // Domain master scales (1.0f standalone; set to enabled ? strength : 0.0f by config).
  float onfoot_group_scale = 1.0f;
  float space_group_scale = 1.0f;
  float srv_group_scale = 1.0f;
  float ship_shield_group_scale = 1.0f;
  bool hull_size_scaling = true;

  // [OnFoot.Movement]
  float footsteps = 1.0f;
  float jump_takeoff = 1.0f;
  float landings = 1.0f;
  float hard_landings = 1.0f;
  float crouch_and_flora = 1.0f;
  float jetpack = 1.0f;
  float turbolift = 1.0f;

  // [OnFoot.Combat]
  float weapons = 1.0f;
  float weapon_handling = 1.0f;
  float melee = 1.0f;
  float grenades = 1.0f;
  float nearby_explosions = 1.0f;
  float bullet_whizzbys = 1.0f;
  float incoming_damage = 1.0f;
  float suit_shields = 1.0f;
  float hit_confirmations = 1.0f;

  // [OnFoot.Tools]
  float arc_cutter = 1.0f;
  float energy_link = 1.0f;
  float profile_analyser = 1.0f;
  float genetic_sampler = 1.0f;
  float ebreach = 1.0f;

  // [OnFoot.SuitAndWorld]
  float vitals_and_heartbeat = 1.0f;
  float visor_and_airlock = 1.0f;
  float pickups_and_ui = 1.0f;
  float conflict_zones = 1.0f;

  // [ShipCombat.DefensesAndUtilities]
  float ship_shield_impacts = 1.0f;

  // [Space]
  float fuel_scooping = 1.0f;
  float fsd_supercharge = 1.0f;
  float flight_dynamics = 1.0f;
  float surface_scanner_dss = 1.0f;
  float system_scanner_fss = 1.0f;
  float composition_scanner = 1.0f;
  float manifest_scanner = 0.0f;
  float limpets = 1.0f;
  float hatch_breaker_alarm = 1.0f;
  float interdiction = 1.0f;
  float caustic_and_thargoid = 1.0f;
  float escape_pod = 1.0f;

  // [SRV]
  float scarab_turret = 1.0f;
  float scorpion_turret = 1.0f;
  float scorpion_missile = 1.0f;
  float srv_thrusters = 1.0f;
  float srv_cargo_scoop = 1.0f;
  float srv_shields = 1.0f;
  float scorpion_boarding = 1.0f;
  float rhino_mining_rig = 1.0f;
};

struct ShipWeaponCategoryScales {
  float master_scale = 1.0f;
  bool hull_size_scaling = true;

  // [ShipCombat.Weapons]
  float trigger_strength = 0.0f;
  float beam_lasers = 1.0f;
  float pulse_and_burst_lasers = 1.0f;
  float multicannons = 1.0f;
  float plasma_and_repeaters = 1.0f;
  float fragment_and_flak = 1.0f;
  float missiles_torpedoes_mines = 1.0f;
  float mining_tools = 1.0f;

  // [ShipCombat.DefensesAndUtilities]
  float heat_and_caustic_sinks = 1.0f;
  float chaff_and_point_defence = 1.0f;
  float ecm_and_neutraliser = 1.0f;
};

struct ScoCategoryScales {
  float master_scale = 1.0f;
  float engage_jolt = 1.0f;
  float turbulence = 1.0f;
  float disengage_jolt = 1.0f;
};

struct MotorProfile {
  HapticFrame weights;
  float smoothing_ms;
  float gain = 1, minimum = 0, maximum = 1;
};

struct FlightStickConfig {
  bool enabled = true;
  MotorProfile base{{1, 0.1f, 0.3f, 0.3f}, 20};
  MotorProfile grip{{0.25f, 1, 0.85f, 0.85f}, 5};
};

struct HapticsConfig {
  NativeHapticsConfig native{};
  ComfortConfig comfort{};
  TriggerHandedness trigger_handedness = TriggerHandedness::Auto;

  // Default values when nhoe.ini or a section is absent:
  // OnFoot=0, ShipCombat=0, SCO=1, Strength=60, Output=auto.
  // [Comfort] defaults to Enabled=1, PeakCeiling=85, ApplyToNative=1,
  // SustainTaper=1 (32/18), MuteMenuCameras=1 so fresh and upgrading installs
  // share the same ergonomic caps; set ApplyToNative=0 and MuteMenuCameras=0
  // (or Enabled=0 + MuteMenuCameras=0) for 100% unmodified native output.
  // [Space] and [SRV] inherit [OnFoot] Enabled/Strength unless set explicitly.
  bool onfoot_enabled = false;
  float onfoot_strength = 0.60f;

  bool ship_combat_enabled = false;
  float ship_combat_strength = 0.60f;

  bool sco_enabled = true;
  float sco_strength = 0.60f;

  bool space_enabled = false;
  float space_strength = 0.60f;

  bool srv_enabled = false;
  float srv_strength = 0.60f;

  OnFootCategoryScales onfoot_scales{};
  ShipWeaponCategoryScales ship_scales{};
  ScoCategoryScales sco_scales{};

  std::array<char, 16> controller_output{'a', 'u', 't', 'o', '\0'};
  std::string seat_profile;
  std::array<char, kControllerIdCapacity> controller_device{'a', 'u', 't', 'o', '\0'};
  FeedbackRoutes routes{};
  ForceFeedbackConfig ffb{};
  std::array<FlightStickConfig, std::size(kFlightStickModels)> sticks = [] {
    std::array<FlightStickConfig, std::size(kFlightStickModels)> profiles{};
    for (std::size_t i = 0; i < profiles.size(); ++i) {
      const auto& model = kFlightStickModels[i];
      if (model.single()) profiles[i].grip = {{0.8f, 1, 0.7f, 0.7f}, 10};
      if (model.throttle() && !model.single()) {
        profiles[i].base = {{1, 0.55f, 0.6f, 0}, 15};
        profiles[i].grip = {{0.85f, 0.7f, 0, 0.6f}, 10};
      } else if (model.throttle() && !model.linuxDriver()) {
        profiles[i].grip.weights = {1, 0.7f, 0.4f, 0.4f};
      } else if (model.ursaMinorStick()) {
        const bool left = model.product % 2 != 0;
        profiles[i].grip.weights = {0.8f, 1, left ? 1.0f : 0.35f, left ? 0.35f : 1.0f};
      }
    }
    return profiles;
  }();
  std::array<char, kControllerIdCapacity> ffb_mirror_device{'n', 'o', 'n', 'e', '\0'};
  std::array<char, kProxyChainPathCapacity> proxy_chain_dll{'n', 'o', 'n', 'e', '\0'};
  bool telemetry_publish_events = false;

  bool AnyOnFootEngineEnabled() const noexcept {
    return onfoot_enabled || space_enabled || srv_enabled || ship_combat_enabled;
  }
  bool AnySupplementalEnabled() const noexcept {
    return AnyOnFootEngineEnabled() || sco_enabled;
  }

  OnFootCategoryScales EffectiveOnFootScales() const noexcept {
    auto out = onfoot_scales;
    out.onfoot_group_scale = onfoot_enabled ? onfoot_strength : 0.0f;
    out.space_group_scale = space_enabled ? space_strength : 0.0f;
    out.srv_group_scale = srv_enabled ? srv_strength : 0.0f;
    out.ship_shield_group_scale = ship_combat_enabled ? ship_combat_strength : 0.0f;
    out.hull_size_scaling = ship_scales.hull_size_scaling;
    return out;
  }
  ShipWeaponCategoryScales EffectiveShipWeaponScales() const noexcept {
    auto out = ship_scales;
    out.master_scale = ship_combat_enabled ? ship_combat_strength : 0.0f;
    return out;
  }
  ScoCategoryScales EffectiveScoScales() const noexcept {
    auto out = sco_scales;
    out.master_scale = sco_enabled ? sco_strength : 0.0f;
    return out;
  }
};

// Pure, allocation-free, noexcept INI parser for nhoe.ini.
// Supports CRLF/LF, UTF-8/UTF-16LE BOM, ';' and '#' comments (full-line and
// inline), case-insensitive section/key names, and safe default fallbacks.
HapticsConfig ParseHapticsConfigIni(const char* data, std::size_t length) noexcept;

// Classifies any native Frontier Motion195 SoundID into its gameplay category.
NativeMotionCategory ClassifyNativeMotionSound(std::uint32_t sound_id) noexcept;

// Lock-free native Motion195 category scale store shared with
// CAkMotionGenerator::Execute on the Wwise audio thread.
void SetNativeMotionCategoryScales(const NativeHapticsConfig& config) noexcept;
float NativeMotionCategoryScale(std::uint32_t sound_id) noexcept;
void ResetNativeMotionCategoryScales() noexcept;

}  // namespace edtrace
