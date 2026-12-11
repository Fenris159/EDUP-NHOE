#pragma once
#include "edtrace/haptic_frame.hpp"
#include <array>
#include <cstdint>

namespace edtrace {
namespace odyssey {

// All Wwise Event IDs, RTPC IDs, Switch Group/State IDs, and State Group/Value
// IDs below are statically verified against EliteDangerous64.exe
// (SHA-256 ed5a8f8cd10f9a80d3bda5badd7ba1d4fcfc15996c8c7e018852cb170e264b63),
// installed Cobra OVL assets, and extracted Wwise v135 soundbanks.
// Zero added-proxy Event IDs overlap the 1,245 audited native Horizon Motion195 routes.
// Motor envelopes are authored with reference to Lofelt/NiceVibrations and
// bhaptics/haptic-guide, adapted to [low(L_main), high(R_main), left(L_trig), right(R_trig)].

// --- Verified Wwise RTPC IDs ---
constexpr std::uint32_t kRtpcAttached = 1497268741u;
constexpr std::uint32_t kRtpcInside = 103566125u;
constexpr std::uint32_t kRtpcAmmoLoaded = 3377597109u;
constexpr std::uint32_t kRtpcTriggerOn = 1459991788u;
constexpr std::uint32_t kRtpcTriggerDuration = 3661999171u;
constexpr std::uint32_t kRtpcHumanoidSpeed = 2410709172u;
constexpr std::uint32_t kRtpcHumanoidLocomotion = 1913340400u;
constexpr std::uint32_t kRtpcGravity = 2685955085u;
constexpr std::uint32_t kRtpcFootstepQuietMod = 3719105271u;
constexpr std::uint32_t kRtpcFootplantVelocity = 2163055706u;
constexpr std::uint32_t kRtpcHumanoidMomentum = 1403217257u;
constexpr std::uint32_t kRtpcJetpackFuel = 3087897185u;
constexpr std::uint32_t kRtpcJetpackProp = 3954797654u;
constexpr std::uint32_t kRtpcPowerLinkProgress = 256174814u;
constexpr std::uint32_t kRtpcCompAnalyserAnalysisInProgress = 982828133u;
constexpr std::uint32_t kRtpcCompAnalyserScan = 240324253u;
constexpr std::uint32_t kRtpcCompAnalyserStealInProgress = 3246487476u;
constexpr std::uint32_t kRtpcCompAnalyserSteal = 1521585405u;
constexpr std::uint32_t kRtpcFieldSamplerSpeed = 2334011267u;
constexpr std::uint32_t kRtpcEbreachProgress = 4079390106u;
constexpr std::uint32_t kRtpcLockonProp = 1388484707u;
constexpr std::uint32_t kRtpcWpnSuppressed = 3699802247u;
constexpr std::uint32_t kRtpcWpnBoosted = 3053514637u;
constexpr std::uint32_t kRtpcShieldProp = 4207120708u;
constexpr std::uint32_t kRtpcHealthLevel = 1170945824u;
constexpr std::uint32_t kRtpcBleedoutProp = 234632433u;
constexpr std::uint32_t kRtpcOxygenRemaining = 3223710771u;
constexpr std::uint32_t kRtpcWhizzbyDistance = 3540969256u;
constexpr std::uint32_t kRtpcInAirlock = 3718425602u;
constexpr std::uint32_t kRtpcCzCaptureProgress = 1240376926u;
constexpr std::uint32_t kRtpcScoInterference = 1582950663u;
constexpr std::uint32_t kRtpcSpaceshipHeat = 2952422809u;
constexpr std::uint32_t kRtpcCausticStrength = 885305548u;
constexpr std::uint32_t kRtpcCausticBurnProp = 2096242291u;
constexpr std::uint32_t kRtpcCausticPulseRate = 115412744u;
constexpr std::uint32_t kRtpcAgzGlitch = 1704060084u;
constexpr std::uint32_t kRtpcScoopingRate = 3065523646u;
constexpr std::uint32_t kRtpcCodexScanProgress = 2769145709u;
constexpr std::uint32_t kRtpcManifestScanProgress = 4228846508u;  // scan_progress (Law & Disorder 4.5.0.0 MainData HUD)
constexpr std::uint32_t kRtpcHumanoidOxygenProp = 2878445293u;
constexpr std::uint32_t kRtpcSpaceshipSizeSelf = 2581544578u;
constexpr std::uint32_t kRtpcShieldStrengthSelf = 1326349511u;
constexpr std::uint32_t kRtpcProgressDroneTask = 592520120u;
constexpr std::uint32_t kRtpcProspectorMotherlodeProp = 545877012u;
// All-SRV (Scarab, Scorpion, MEV Rhino) vertical jump, attitude wheel thrusters,
// and wheel ground-contact telemetry (emitted exclusively by
// AudioVehicleInternalReporter for local player SRV).
constexpr std::uint32_t kRtpcSrvTriggerThruster = 1192416683u;  // TriggerThruster_selfVehicle (0..9.97 Off, >=10 On)
constexpr std::uint32_t kRtpcSrvPitchThruster = 269521198u;     // PitchWheelThruster_selfVehicle (-100..-10 / +10..+100)
constexpr std::uint32_t kRtpcSrvRollThruster = 4277479149u;     // RollWheelThruster_selfVehicle (-100..-10 / +10..+100)
constexpr std::uint32_t kRtpcSrvWheelsOnGround = 4196473400u;   // wheelsOnGround_selfVehicle (0 airborne, 1..6 grounded)

// --- Verified Wwise Switch Groups & Values ---
constexpr std::uint32_t kSwFirstPerson = 1979902012u;
constexpr std::uint32_t kSwFirst = 998496889u;
constexpr std::uint32_t kSwThird = 931160808u;

constexpr std::uint32_t kSwGrenadeType = 1042566077u;
constexpr std::uint32_t kSwGrenadeFrag = 2593565465u;
constexpr std::uint32_t kSwGrenadeEmp = 580059305u;
constexpr std::uint32_t kSwGrenadeShield = 1161967626u;
constexpr std::uint32_t kSwGrenadeDistraction = 549227807u;

constexpr std::uint32_t kSwRepairTool = 2867262041u;
constexpr std::uint32_t kSwPowerLink = 2244323877u;
constexpr std::uint32_t kSwIdle = 1874288895u;
constexpr std::uint32_t kSwComplete = 2631133988u;

constexpr std::uint32_t kSwShieldActiveGroup = 3320563394u;
constexpr std::uint32_t kSwShieldActive = 1660748712u;
constexpr std::uint32_t kSwShieldInactive = 1143734593u;
constexpr std::uint32_t kSwShieldStatus = 2309735495u;
constexpr std::uint32_t kSwShieldReformed = 177880859u;
constexpr std::uint32_t kSwShieldPreReformed = 1782096541u;
constexpr std::uint32_t kSwNoShield = 425807719u;
constexpr std::uint32_t kSwShieldTimeout = 4043259814u;
constexpr std::uint32_t kSwHealthLevel = 1170945824u;
constexpr std::uint32_t kSwHealthLow = 545371365u;
constexpr std::uint32_t kSwHealthOk = 1651971899u;
constexpr std::uint32_t kSwBleedingOut = 3657355633u;
constexpr std::uint32_t kSwYes = 979470758u;
constexpr std::uint32_t kSwTrue = 3053630529u;

constexpr std::uint32_t kSwScoBoost = 1615599055u;
constexpr std::uint32_t kSwScoWarmup = 2077084437u;
constexpr std::uint32_t kSwScoEngage = 418248564u;
constexpr std::uint32_t kSwScoDisengage = 2458256566u;
constexpr std::uint32_t kSwOn = 1651971902u;
constexpr std::uint32_t kSwOff = 930712164u;
constexpr std::uint32_t kSwCausticCockpit = 3524038386u;
constexpr std::uint32_t kSwCausticNoDamage = 1078141303u;
constexpr std::uint32_t kSwCausticDamaging = 1259131203u;

// Verified in EliteDangerous64.exe (0x14414b320 / 0x144144860): SetSwitch on ship emitter
constexpr std::uint32_t kSwDockStatus = 1685058861u;
constexpr std::uint32_t kSwDocked = 2742168187u;
constexpr std::uint32_t kSwUndocked = 3419819226u;

// --- Verified Wwise Global State Groups & Values (AK::SoundEngine::SetState) ---
constexpr std::uint32_t kStPlayerLocation = 3238956108u;
constexpr std::uint32_t kStInsideDockingBay = 1856082090u;
constexpr std::uint32_t kStInsideDockingBayOutpost = 1527466781u;
constexpr std::uint32_t kStInsideDockingBayPlanet = 1068745503u;
constexpr std::uint32_t kStInsideStation = 59408180u;
constexpr std::uint32_t kStOutsideStation = 1639163599u;
constexpr std::uint32_t kStNearbyOutpost = 2483109203u;

constexpr std::uint32_t kStOnFootLocation = 1686696083u;
constexpr std::uint32_t kStNotOnFoot = 1647747807u;
constexpr std::uint32_t kStSocialSpace = 3684812586u;
constexpr std::uint32_t kStHangar = 2192450996u;
constexpr std::uint32_t kStInsideAirlock = 610833194u;

constexpr std::uint32_t kStOnFootDeath = 1141615480u;
constexpr std::uint32_t kStOnFootDeathSlow = 3678485023u;
constexpr std::uint32_t kStAlive = 655265632u;
constexpr std::uint32_t kStDeath = 779278001u;
constexpr std::uint32_t kStAsphyxiationDeath = 1810531625u;
constexpr std::uint32_t kStCzDeath = 1181414566u;
constexpr std::uint32_t kStCzAsphyxiationDeath = 3392158511u;

constexpr std::uint32_t kStPlayerVesselShutdown = 1340660066u;
constexpr std::uint32_t kStShutDown = 198343527u;

// Verified in EliteDangerous64.exe (0x144262ee0, 0x141f331b0, 0x141f21a60, 0x1441df4a0,
// 0x14425f7f0, 0x1447acd30, 0x143e16df0, 0x143e28ad0, 0x14484ec70):
// Frontier mutes native Motion195 root 373542019 (-108 dB) for GUI_StationMenu == GameStore
// while leaving other preview/external cameras unmuted despite moving Wwise listener 1 out
// of the cockpit/body. Keep Services, Services_Damaged, FleetCarrier_Management, and active
// gameplay cameras (Internal_Seat, External_Turret, External_Gunner) unmuted.
constexpr std::uint32_t kStGuiStationMenu = 4275619030u;                   // GUI_StationMenu (0xfed8c4d6)
constexpr std::uint32_t kStNoStationMenu = 3626256742u;                    // _NoStationMenu
constexpr std::uint32_t kStStationMenuNone = 748895195u;                   // None
constexpr std::uint32_t kStStationMenuShipYard = 2083421123u;              // ShipYard
constexpr std::uint32_t kStStationMenuOutFitting = 2788831924u;            // OutFitting
constexpr std::uint32_t kStStationMenuGameStore = 3925557546u;             // GameStore
constexpr std::uint32_t kStStationMenuFleetCarrierLivery = 1776654749u;    // FleetCarrier_Livery
constexpr std::uint32_t kStStationMenuFleetCarrierMgmt = 2112398805u;      // FleetCarrier_Management
constexpr std::uint32_t kStStationMenuEngineersHome = 1326657900u;         // EngineersWorkshop_Home
constexpr std::uint32_t kStStationMenuEngineersBrowse = 1783646919u;       // EngineersWorkshop_Browse
constexpr std::uint32_t kStStationMenuEngineersResults = 3910977413u;      // EngineersWorkshop_Results
constexpr std::uint32_t kStStationMenuServices = 482765745u;               // Services
constexpr std::uint32_t kStStationMenuServicesDamaged = 2099012289u;       // Services_Damaged

constexpr std::uint32_t kStGuiCarrierManagement = 545900802u;              // GUI_CarrierManagement
constexpr std::uint32_t kStCarrierMgmtOn3dView = 2753618539u;              // On_3dView
constexpr std::uint32_t kStCarrierMgmtOnStaticView = 3131967384u;          // On_StaticView
constexpr std::uint32_t kStCarrierMgmtOff = 930712164u;                    // Off

constexpr std::uint32_t kStAvatarEditor = 2327735549u;                     // AvatarEditor
constexpr std::uint32_t kStAvatarEditorOff = 930712164u;                   // Off
constexpr std::uint32_t kStAvatarEditorBody = 1845389165u;                 // Body
constexpr std::uint32_t kStAvatarEditorShoulder = 2338792953u;             // Shoulder

constexpr std::uint32_t kStCameraMode = 1112732945u;                       // CameraMode
constexpr std::uint32_t kStCameraInternalSeat = 3253018038u;               // Internal_Seat
constexpr std::uint32_t kStCameraExternalTurret = 401894465u;              // External_Turret
constexpr std::uint32_t kStCameraExternalGunner = 62368970u;               // External_Gunner
constexpr std::uint32_t kStCameraExternalVanityVisible = 1256264639u;      // External_VanityGUIVisible
constexpr std::uint32_t kStCameraExternalVanityHidden = 893736375u;        // External_VanityGUIHidden
constexpr std::uint32_t kStCameraExternalVanityLostVisible = 3577361756u;  // External_VanityCamSignalLostGUIVisible
constexpr std::uint32_t kStCameraExternalVanityLostHidden = 668109374u;    // External_VanityCamSignalLostGUIHidden

// Verified in EliteDangerous64.exe (0x1440c8c20 + table 0x145ea1880, 0x1441dfe70):
// Session lifecycle failsafes so exiting to menu, loading screens, mode switches,
// or death never leave a stale menu/camera mute bit set on reload.
constexpr std::uint32_t kStMainGameflow = 3677675732u;                     // MainGameflow
constexpr std::uint32_t kStMainGameflowMenu = 2607556080u;                 // Menu
constexpr std::uint32_t kStMainGameflowGame = 702482391u;                  // Game
constexpr std::uint32_t kStMainGameflowGameTransition = 1802050790u;       // GameTransition
constexpr std::uint32_t kStMainGameflowPausePrePause = 1193991715u;        // Pause_PrePause
constexpr std::uint32_t kStMainGameflowPause = 3092587493u;                // Pause
constexpr std::uint32_t kStMainGameflowDead = 2044049779u;                 // Dead
constexpr std::uint32_t kStMainGameflowDeadCqc = 1393337765u;              // Dead_CQC

constexpr std::uint32_t kStInLoadingScreen = 1955047116u;                  // InLoadingScreen
constexpr std::uint32_t kStLoadingTrue = 3053630529u;                      // True
constexpr std::uint32_t kStLoadingFalse = 2452206122u;                     // False

constexpr bool IsMutedStationMenuState(std::uint32_t state) noexcept {
  return state == kStStationMenuShipYard ||
         state == kStStationMenuOutFitting ||
         state == kStStationMenuGameStore ||
         state == kStStationMenuFleetCarrierLivery ||
         state == kStStationMenuEngineersHome ||
         state == kStStationMenuEngineersBrowse ||
         state == kStStationMenuEngineersResults;
}

constexpr bool IsMutedAvatarEditorState(std::uint32_t state) noexcept {
  return state == kStAvatarEditorBody || state == kStAvatarEditorShoulder;
}

constexpr bool IsExternalVanityCameraState(std::uint32_t state) noexcept {
  return state == kStCameraExternalVanityVisible ||
         state == kStCameraExternalVanityHidden ||
         state == kStCameraExternalVanityLostVisible ||
         state == kStCameraExternalVanityLostHidden;
}

constexpr bool IsCameraMuteSessionResetState(std::uint32_t group, std::uint32_t state) noexcept {
  if (group == kStMainGameflow) {
    // Keep Pause / Pause_PrePause / Game untouched so opening the pause menu
    // inside ShipYard or Vanity Camera preserves muting when resumed.
    return state == kStMainGameflowMenu ||
           state == kStMainGameflowGameTransition ||
           state == kStMainGameflowDead ||
           state == kStMainGameflowDeadCqc;
  }
  if (group == kStInLoadingScreen) {
    return state == kStLoadingTrue;
  }
  if (group == kStOnFootDeath || group == kStOnFootDeathSlow) {
    return state == kStDeath ||
           state == kStAsphyxiationDeath ||
           state == kStCzDeath ||
           state == kStCzAsphyxiationDeath;
  }
  return group == kStPlayerVesselShutdown && state == kStShutDown;
}

constexpr std::uint32_t kCameraMuteStationMenu = 1u << 0;
constexpr std::uint32_t kCameraMuteCarrier3d = 1u << 1;
constexpr std::uint32_t kCameraMuteAvatar = 1u << 2;
constexpr std::uint32_t kCameraMuteVanity = 1u << 3;

constexpr bool IsCameraMuteTrackedState(std::uint32_t group, std::uint32_t state) noexcept {
  return group == kStGuiStationMenu ||
         group == kStGuiCarrierManagement ||
         group == kStAvatarEditor ||
         group == kStCameraMode ||
         (group == kStPlayerLocation && state == kStOutsideStation) ||
         IsCameraMuteSessionResetState(group, state);
}

// Updates the per-group camera/menu mute bitmask for a successful AK::SoundEngine::SetState.
// Keeping one bit per Wwise state group ensures overlapping menus/cameras never clear each
// other early, while open-space transitions clear only station-bound menu bits and session
// exits/loading screens/deaths clear all bits.
constexpr std::uint32_t UpdateCameraMuteMask(std::uint32_t mask,
                                             std::uint32_t group,
                                             std::uint32_t state) noexcept {
  if (group == kStGuiStationMenu) {
    return IsMutedStationMenuState(state) ? (mask | kCameraMuteStationMenu)
                                          : (mask & ~kCameraMuteStationMenu);
  }
  if (group == kStGuiCarrierManagement) {
    return (state == kStCarrierMgmtOn3dView) ? (mask | kCameraMuteCarrier3d)
                                             : (mask & ~kCameraMuteCarrier3d);
  }
  if (group == kStAvatarEditor) {
    return IsMutedAvatarEditorState(state) ? (mask | kCameraMuteAvatar)
                                           : (mask & ~kCameraMuteAvatar);
  }
  if (group == kStCameraMode) {
    return IsExternalVanityCameraState(state) ? (mask | kCameraMuteVanity)
                                              : (mask & ~kCameraMuteVanity);
  }
  if (group == kStPlayerLocation && state == kStOutsideStation) {
    return mask & ~(kCameraMuteStationMenu | kCameraMuteCarrier3d);
  }
  if (IsCameraMuteSessionResetState(group, state)) {
    return 0u;
  }
  return mask;
}

// --- Native Motion195 Exclusion Guard (NEVER duplicate these!) ---
constexpr bool IsExcludedNativeMotionEvent(std::uint32_t id) noexcept {
  switch (id) {
    // 10 native Motion195 events in vfx_explosions_shared_929083bf
    case 264585204u: case 679473890u: case 770650584u: case 1124285812u:
    case 1334413302u: case 1567763997u: case 1984868666u: case 2005786566u:
    case 2251991626u: case 3924653942u:
    // 2 native Thargoid Interceptor Motion195 events (ShockwaveFiring_UnkShip, HeartBreakOff_UnkShip)
    case 1530964248u: case 604001568u:
    // Native SRV BreakShield_srv Motion195 (Scarab, Scorpion, MEV Rhino -> Motion Sound 614190459)
    case 2559411847u:
    // Native Goliath/settlement large turret Hold_b_Hpt_Vehicle_Turret_Large_lod0 (Motion Sound 128642631)
    case 682275130u:
    // Faint native vehicle-side CargoScoopLowered_Vehicle / CargoScoopRetracted_Vehicle Motion195
    case 3689381450u: case 1822880502u:
    // Native Scarab & MEV Rhino (Stag) SRV boarding/stow/deploy Motion195 events
    // (Scarab_Int_CockpitEngines & Scarab_Ext_Data -> Motion195 308898864/604595772/590755215/
    // 516691209/860079277). Guarded against accidental synthetic handling; Scorpion omits all 5
    // Motion195 sources and is synthesized strictly via _scorpion_internal IDs.
    case 610398523u: case 2037830536u: case 2081802060u: case 2785324890u:
    case 3463932923u: case 967256946u: case 3478364368u:
    case 3094780418u: case 2740702657u: case 4086691765u: case 783683243u:
    case 2132161218u: case 903578979u: case 653159177u:
    case 3115069u: case 3956806854u: case 4238250426u: case 3083953636u:
    case 2538776317u: case 1177290028u: case 3495450110u:
    case 593733596u: case 2485154047u: case 2665281971u: case 1304698573u:
    case 2059309468u: case 4216566165u: case 3224378935u:
      return true;
    default:
      return false;
  }
}

// --- 1. Terrain Surface Footsteps & Landings (All 68/68 IDs in humanoid_footsteps_a4299045) ---
enum class SurfaceMaterial : std::uint8_t {
  None = 0,
  MetalSolid,       // Metal_Solid, Carpet_Metal
  MetalGrate,       // Metal_Grate
  RigidStone,       // Concrete, Rock, Plastic_Hard
  RockGritty,       // Rock_Gritty
  PlasticResonant,  // Plastic_Resonant
  GranularGravel,   // Gravel_Large, Gravel_Small, Pebbles_Small
  IceHard,          // Ice_Gravel, Ice_Rocky
  SnowFrozen,       // Snow_Frozen
  Sand,             // Sand (preserves exact 0.10.1 verified baseline)
  OrganicFungus,    // Organic_Fungus
  Fallback17        // 17th bank surface pair
};

struct SurfaceEnvelope {
  HapticFrame step_peak;
  std::uint32_t step_ms;
  HapticFrame land_peak;
  std::uint32_t land_ms;
};

// Sprint footstep tuning: Left motor (low) carries the grounded footfall thud/weight
// (0.15..0.18), while Right motor (high) adds surface-dependent texture / lighter buzz
// (0.09..0.16), with a 20 ms plateau in onfoot_haptics.cpp for crisp ERM spin-up.
inline constexpr std::array<SurfaceEnvelope, 12> kSurfaceEnvelopes{{
  {{0, 0, 0, 0}, 0, {0, 0, 0, 0}, 0},                             // None
  {{.16f, .13f, 0, 0}, 65, {.40f, .44f, 0, 0}, 165},              // MetalSolid (NV ImpactMetal1)
  {{.18f, .16f, 0, 0}, 75, {.46f, .50f, 0, 0}, 190},              // MetalGrate (NV ImpactMetal1 + SwitchHeavy1)
  {{.16f, .11f, 0, 0}, 68, {.44f, .30f, 0, 0}, 170},              // RigidStone (NV Concrete1)
  {{.16f, .14f, 0, 0}, 70, {.44f, .34f, 0, 0}, 175},              // RockGritty
  {{.15f, .12f, 0, 0}, 75, {.42f, .32f, 0, 0}, 180},              // PlasticResonant
  {{.15f, .15f, 0, 0}, 78, {.38f, .42f, 0, 0}, 195},              // GranularGravel (NV FootstepGravel1)
  {{.16f, .13f, 0, 0}, 72, {.40f, .38f, 0, 0}, 185},              // IceHard (NV FootstepSnow1 crisp)
  {{.16f, .10f, 0, 0}, 74, {.40f, .28f, 0, 0}, 190},              // SnowFrozen (damped pack)
  {{.16f, .09f, 0, 0}, 70, {.42f, .24f, 0, 0}, 175},              // Sand (NV FootstepGrass1)
  {{.17f, .09f, 0, 0}, 75, {.42f, .22f, 0, 0}, 190},              // OrganicFungus (soft damped)
  {{.16f, .11f, 0, 0}, 70, {.42f, .26f, 0, 0}, 175},              // Fallback17 (NV LightImpact)
}};

struct SurfaceEventMatch {
  SurfaceMaterial material = SurfaceMaterial::None;
  bool is_landing = false;
};

inline SurfaceEventMatch MatchSurfaceEvent(std::uint32_t id) noexcept {
  switch (id) {
    // --- Footsteps (34/34) ---
    case 1941504945u: case 1941504943u:  // Metal_Solid L/R
    case 3267942691u: case 3267942717u:  // Carpet_Metal L/R
      return {SurfaceMaterial::MetalSolid, false};
    case 2731902977u: case 2731903007u:  // Metal_Grate L/R
      return {SurfaceMaterial::MetalGrate, false};
    case 3305300391u: case 3305300409u:  // Concrete L/R
    case 3456279365u: case 3456279387u:  // Rock L/R
    case 1085444774u: case 1085444792u:  // Plastic_Hard L/R
      return {SurfaceMaterial::RigidStone, false};
    case 705846959u: case 705846961u:    // Rock_Gritty L/R
      return {SurfaceMaterial::RockGritty, false};
    case 408332013u: case 408332019u:    // Plastic_Resonant L/R
      return {SurfaceMaterial::PlasticResonant, false};
    case 259214475u: case 259214485u:    // Gravel_Large L/R
    case 2344147335u: case 2344147353u:  // Gravel_Small L/R
    case 429302503u: case 429302521u:    // Pebbles_Small L/R
      return {SurfaceMaterial::GranularGravel, false};
    case 1606340947u: case 1606340941u:  // Ice_Gravel L/R
    case 2383685076u: case 2383685066u:  // Ice_Rocky L/R
      return {SurfaceMaterial::IceHard, false};
    case 3628826614u: case 3628826600u:  // Snow_Frozen L/R
      return {SurfaceMaterial::SnowFrozen, false};
    case 63371632u: case 63371630u:      // Sand L/R
      return {SurfaceMaterial::Sand, false};
    case 2191221150u: case 2191221120u:  // Organic_Fungus L/R
      return {SurfaceMaterial::OrganicFungus, false};
    case 3106342031u: case 3106342033u:  // Surface 17 L/R
      return {SurfaceMaterial::Fallback17, false};

    // --- Jump Landings (34/34 + 2 Suit Foley) ---
    case 1323118140u: case 1323118114u:  // Metal_Solid L/R
    case 3487217856u: case 3487217886u:  // Carpet_Metal L/R
      return {SurfaceMaterial::MetalSolid, true};
    case 2477942780u: case 2477942754u:  // Metal_Grate L/R
      return {SurfaceMaterial::MetalGrate, true};
    case 288840564u: case 288840554u:    // Concrete L/R
    case 1900498258u: case 1900498252u:  // Rock L/R
    case 1918385905u: case 1918385903u:  // Plastic_Hard L/R
      return {SurfaceMaterial::RigidStone, true};
    case 307752314u: case 307752292u:    // Rock_Gritty L/R
      return {SurfaceMaterial::RockGritty, true};
    case 3748737534u: case 3748737504u:  // Plastic_Resonant L/R
      return {SurfaceMaterial::PlasticResonant, true};
    case 2829743200u: case 2829743230u:  // Gravel_Large L/R
    case 2224360488u: case 2224360502u:  // Gravel_Small L/R
    case 665972150u: case 665972136u:    // Pebbles_Small L/R
      return {SurfaceMaterial::GranularGravel, true};
    case 2352414440u: case 2352414454u:  // Ice_Gravel L/R
    case 439268485u: case 439268507u:    // Ice_Rocky L/R
      return {SurfaceMaterial::IceHard, true};
    case 1200093035u: case 1200093045u:  // Snow_Frozen L/R
      return {SurfaceMaterial::SnowFrozen, true};
    case 3753075143u: case 3753075161u:  // Sand L/R
      return {SurfaceMaterial::Sand, true};
    case 2826513353u: case 2826513367u:  // Organic_Fungus L/R
      return {SurfaceMaterial::OrganicFungus, true};
    case 1567470980u: case 1567471002u:  // Surface 17 L/R
    case 3171319720u: case 3171319734u:  // FOL_HUM_JumpLand_L/R
      return {SurfaceMaterial::Fallback17, true};
    default:
      return {};
  }
}

// --- 2. Spatial Proximity Explosion & World Impact Specs ---
struct SpatialCueSpec {
  float max_radius_m = 0.0f;
  HapticFrame peak{};
  std::uint32_t duration_ms = 0;
  std::uint32_t attack_ms = 0;
  std::uint32_t plateau_ms = 0;
  std::uint8_t cue_group = 0;
  bool stereo_pan = true;
  float half_dist_m = 0.0f;  // > 0 selects inverse-square BlastAttenuate with quadratic trigger rolloff
};

inline bool MatchSpatialExplosionOrWorldEvent(std::uint32_t id, SpatialCueSpec& out) noexcept {
  if (IsExcludedNativeMotionEvent(id)) return false;
  switch (id) {
    // Grenade frag debris (RockDebris, IceDebris) — tight inverse-square scatter
    case 2719557109u: case 4032026561u:
      out = {14.0f, {.08f, .22f, 0, 0}, 140, 0, 0, 12, true, 4.0f};
      return true;
    // Nearby grenade bounce (humanoid_grenade_bounce + 10 PHY_GrenadeBounce_<Surface>)
    case 1382330598u: case 2355291337u: case 3683720349u: case 4162459320u:
    case 2262535073u: case 1750210369u: case 2410450932u: case 2348048439u:
    case 59168675u: case 2617528051u: case 1791323622u:
      out = {4.0f, {.04f, .09f, 0, 0}, 35, 0, 0, 13, true, 0.0f};
      return true;
    // Small audio-only explosions (Missile, CargoContainer, Flechette, ThargoidSubmunition)
    case 776914815u: case 324152492u: case 652837067u: case 2304923010u:
      out = {40.0f, {.60f, .48f, .20f, .20f}, 440, 12, 40, 14, true, 9.0f};
      return true;
    // Medium audio-only explosions (Mortar, Skimmer, Scavenger, Mine)
    case 2441375074u: case 3728998915u: case 3817970107u: case 1310435880u:
      out = {60.0f, {.72f, .58f, .26f, .26f}, 580, 15, 55, 14, true, 14.0f};
      return true;
    // Large audio-only explosions (VehicleExplosionPrimary_Small_o, StationDamageInnerDock*)
    case 1124285800u: case 2853041622u: case 3297836363u: case 2399678887u:
      out = {120.0f, {.85f, .72f, .32f, .32f}, 850, 20, 80, 14, true, 28.0f};
      return true;
    // Energy Link overloaded charging port sparks (proximity < 6 m)
    case 1094120761u:
      out = {6.0f, {.05f, .14f, 0, 0}, 80, 0, 0, 15, true, 0.0f};
      return true;
    // Arc Cutter cuttable panel break-off (Default / Rock)
    case 1188691071u: case 1590172243u:
      out = {8.0f, {.32f, .26f, 0, 0}, 140, 8, 25, 16, true, 0.0f};
      return true;
    // Bullet near-miss whizzby (directional proximity < 3.5 m)
    case 1774258569u:
      out = {3.5f, {.06f, .24f, 0, 0}, 55, 0, 0, 17, true, 0.0f};
      return true;
    // Thargoid Titan Torus Mega-Shockwave (space scale: d_half=8 km, R_max=25 km)
    case 2943508331u:
      out = {25000.0f, {.85f, .74f, .34f, .34f}, 1200, 80, 120, 18, true, 8000.0f};
      return true;
    // Thargoid Titan Core Damage, Death Explosions, Membrane Splash, Interceptor Shockwave Travel, Panic Shield Break
    case 3300867383u: case 2140158571u: case 2732904529u: case 2877942961u:
    case 3678338947u: case 4070957137u: case 237579963u:
      out = {15000.0f, {.80f, .64f, .24f, .24f}, 800, 35, 90, 18, true, 4500.0f};
      return true;
    // Ship Limpet Launch (ventral cargo hatch ~20-75 m from cockpit on Small..Large hulls)
    case 2595013081u:
      out = {160.0f, {.30f, .20f, .14f, .14f}, 140, 12, 25, 33, true, 0.0f};
      return true;
    default:
      return false;
  }
}

// --- 3. Verified Discrete Event Constants ---
// Hard landings (6 surface classes)
constexpr bool IsHardLandingEvent(std::uint32_t id) noexcept {
  switch (id) {
    case 1271357006u: case 3157664523u: case 3335411082u:
    case 931563191u: case 3556010981u: case 915624260u:
      return true;
    default:
      return false;
  }
}

// Crouch & planetary flora brush
constexpr bool IsCrouchOrBrushEvent(std::uint32_t id) noexcept {
  switch (id) {
    case 3761148479u: case 3761148449u: case 1348929516u: case 1348929522u:
    case 2109217685u: case 3260936059u:
      return true;
    default:
      return false;
  }
}

// Grenade handling (local FP), live-verified detonation & offensive fuse loops
// (Live-verified on build 2026.12.08.337337: 388898315u fires in hand on prime/arm,
// 4286220660u is Frag detonation, 3509321062u is Shield Disruptor EMP detonation;
// Shield Projector dome 4209724718u/4209724713u & fuse 2683323764u stay silent.)
constexpr std::uint32_t kEvGrenadeSwitch = 2667586572u;
constexpr std::uint32_t kEvGrenadePrimeArm = 388898315u;
constexpr bool IsGrenadePrimeOrStow(std::uint32_t id) noexcept {
  return id == 2007040612u || id == 2007040634u || id == 4178546416u || id == 4178546414u ||
         id == kEvGrenadePrimeArm;
}
constexpr bool IsGrenadeThrow(std::uint32_t id) noexcept {
  return id == 1448734228u || id == 1448734218u || id == 4255830317u || id == 1173266570u || id == 3315737811u;
}
constexpr std::uint32_t kEvGrenadeFragDetonate = 4286220660u;
constexpr std::uint32_t kEvGrenadeEmpDetonate = 3509321062u;
constexpr bool IsGrenadeFuseLoop(std::uint32_t id) noexcept {
  return id == 816365033u || id == 3553762705u;
}
constexpr std::uint32_t kEvReloadMagGrab = 3326774631u;
constexpr std::uint32_t kEvFirstFootfall = 1146059115u;
constexpr std::uint32_t kEvObjectiveComplete = 2683903036u;

// Jetpack
constexpr std::uint32_t kEvJetpackStart = 3666194424u;
constexpr std::uint32_t kEvJetpackStop = 3666194431u;
constexpr std::uint32_t kEvJetpackBoostFail = 3458445304u;
constexpr std::uint32_t kEvJetpackRecharged = 1053929888u;

// Arc Cutter (Humanoid_RepairTool)
constexpr std::uint32_t kEvArcCutterDraw = 1320726728u;
constexpr std::uint32_t kEvArcCutterStart1 = 1635639225u;
constexpr std::uint32_t kEvArcCutterStop1 = 4025087524u;
constexpr std::uint32_t kEvArcCutterStart2 = 3354706147u;
constexpr std::uint32_t kEvArcCutterStop2 = 3354706148u;
constexpr std::uint32_t kEvArcCutterFailed = 3468564534u;

// Energy Link (Humanoid_PowerLink / RechargeTool)
constexpr std::uint32_t kEvPowerLinkDraw = 301950430u;
constexpr std::uint32_t kEvPowerLinkButton = 2032331106u;
constexpr std::uint32_t kEvPowerLinkStart1 = 1757545388u;
constexpr std::uint32_t kEvPowerLinkStop1 = 1757545387u;
constexpr std::uint32_t kEvPowerLinkStart2 = 45706327u;
constexpr std::uint32_t kEvPowerLinkStop2 = 45706320u;
constexpr std::uint32_t kEvPowerLinkOverload = 1353260963u;

// Profile Analyser (CompactAnalyser) & Suit Data Transfer
constexpr std::uint32_t kEvAnalyserButton = 3115739557u;
constexpr std::uint32_t kEvIllegalToggleOn = 838407427u;
constexpr std::uint32_t kEvIllegalToggleOff = 3055296567u;
constexpr std::uint32_t kEvAnalyserStart1 = 2662475787u;
constexpr std::uint32_t kEvAnalyserStop1 = 2031637030u;
constexpr std::uint32_t kEvAnalyserScan2 = 1716513952u;
constexpr std::uint32_t kEvAuthLevel1 = 858124566u;
constexpr std::uint32_t kEvAuthLevel2 = 858124565u;
constexpr std::uint32_t kEvAuthLevel3 = 858124564u;
constexpr std::uint32_t kEvDataTransferStart = 1974141548u;
constexpr std::uint32_t kEvDataTransferStop = 1974141547u;
constexpr std::uint32_t kEvDataOutOfRangeStart = 4115812855u;
constexpr std::uint32_t kEvDataOutOfRangeStop = 4115812848u;
constexpr std::uint32_t kEvDataTransferSucceeded = 1130101521u;
constexpr std::uint32_t kEvDataTransferFailed = 3137086261u;

// Genetic Sampler (FieldScanner / FieldSampler)
constexpr std::uint32_t kEvFieldScannerDraw = 390252025u;
constexpr std::uint32_t kEvFieldScannerPulse = 3321269799u;
constexpr std::uint32_t kEvFieldScannerCooldown = 1786655673u;
constexpr std::uint32_t kEvFieldSamplerLoopStart = 321771832u;
constexpr std::uint32_t kEvFieldSamplerLoopStop = 141520333u;
constexpr std::uint32_t kEvFieldSamplerRingStart = 2368503158u;
constexpr std::uint32_t kEvFieldSamplerRingStop = 2368503153u;
constexpr std::uint32_t kEvFieldSamplerLineUp = 2651996888u;
constexpr std::uint32_t kEvFieldSamplerRingSuccess = 2490583499u;
constexpr std::uint32_t kEvFieldSamplerRingFail = 1823589538u;
constexpr std::uint32_t kEvFieldSamplerNewOrganic = 1307549955u;
constexpr std::uint32_t kEvFieldSamplerNextOrganic = 3805657988u;
constexpr std::uint32_t kEvFieldSamplerScanSuccess = 2565929944u;

// E-Breach
constexpr std::uint32_t kEvEbreachStart = 4269076513u;
constexpr std::uint32_t kEvEbreachStop = 4269076518u;

// Combat: lock-on, incoming hits, shields, outgoing confirm
constexpr std::uint32_t kEvLockonStart = 3324657130u;
constexpr std::uint32_t kEvLockonStop = 3324657133u;
constexpr std::uint32_t kEvLockonAcquire = 304978749u;
constexpr std::uint32_t kEvHitNotifySelf = 2322902225u;
constexpr std::uint32_t kEvShieldBreakSelf = 4212463416u;
constexpr std::uint32_t kEvShieldOffline = 2267508206u;
constexpr std::uint32_t kEvShieldRechargeStart = 3953647322u;
constexpr std::uint32_t kEvShieldRechargeStop = 4224845938u;
constexpr std::uint32_t kEvShieldRechargeStartAlt = 3867612028u;
constexpr std::uint32_t kEvShieldRechargeStopAlt = 3867612027u;
constexpr std::uint32_t kEvShieldBlockGained = 119262432u;
constexpr std::uint32_t kEvShieldReformed = 370556775u;
constexpr std::uint32_t kEvShieldRecharged = 3231151574u;
constexpr std::uint32_t kEvShieldActivated = 3062143116u;
constexpr std::uint32_t kEvShieldDeactivated = 2864559845u;
constexpr std::uint32_t kEvHitConfirmOutgoing = 3609426635u;
constexpr std::uint32_t kEvEnemyShieldBreak = 1772487509u;
constexpr std::uint32_t kEvKillConfirm = 2665963525u;
constexpr std::uint32_t kEvMeleeImpactInflicted = 3597417569u;
constexpr std::uint32_t kEvMeleeImpactSelf = 3625255819u;
constexpr std::uint32_t kEvBountyIncurred = 2845667u;

// Vitals, visor, airlocks, CZ, turbolift
constexpr std::uint32_t kEvAlertHealthLowStart = 738507040u;
constexpr std::uint32_t kEvAlertHealthLowStop = 738507047u;
constexpr std::uint32_t kEvOxygenLowStart = 2115029183u;
constexpr std::uint32_t kEvOxygenLowStop = 708016901u;
constexpr std::uint32_t kEvOxygenLowStartAlt = 388116709u;
constexpr std::uint32_t kEvOxygenLowStopAlt = 388116706u;
constexpr std::uint32_t kEvOxygenRechargingStart = 527122721u;
constexpr std::uint32_t kEvOxygenRechargingStop = 527122726u;
constexpr std::uint32_t kEvOxygenRechargingFailed = 3011008170u;
constexpr std::uint32_t kEvOxygenTankFull = 1318157046u;
constexpr std::uint32_t kEvOxygenBreath = 3198586283u;
constexpr std::uint32_t kEvEnergyLowStart = 4151019563u;
constexpr std::uint32_t kEvEnergyLowStop = 423149129u;
constexpr std::uint32_t kEvAlertBatteryLow = 4099890271u;
constexpr std::uint32_t kEvSelfRevive = 3970404934u;
constexpr std::uint32_t kEvVisorDown = 1890131723u;
constexpr std::uint32_t kEvVisorUp = 4224129484u;
constexpr std::uint32_t kEvEnvPressurized = 2868948297u;
constexpr std::uint32_t kEvEnvDepressurized = 2663496082u;
constexpr std::uint32_t kEvCzPointActivated = 151025136u;
constexpr std::uint32_t kEvCzCapturingStart = 2537643393u;
constexpr std::uint32_t kEvCzCapturingStop = 2537643398u;
constexpr std::uint32_t kEvCzContestedStart = 132211621u;
constexpr std::uint32_t kEvCzContestedStop = 132211618u;
constexpr std::uint32_t kEvCzPause = 134471347u;
constexpr std::uint32_t kEvCzReset = 2764133772u;
constexpr std::uint32_t kEvCzCaptured = 3546506449u;
constexpr std::uint32_t kEvCzWon = 434865330u;
constexpr std::uint32_t kEvCzLost = 2898192956u;

// Turbolift cabin travel verified via live concourse-to-hangar trace:
// 1615066377 fires once 31 ms after entry doors latch; 601471944 (arrival chime)
// and 667112334/336/351 (exit door open) end the ~6 s cabin ride.
constexpr std::uint32_t kEvTurboliftTravelStart = 1615066377u;
constexpr std::uint32_t kEvTurboliftArrivalChime = 601471944u;
constexpr bool IsTurboliftStartEvent(std::uint32_t id) noexcept {
  return id == kEvTurboliftTravelStart;
}
constexpr bool IsTurboliftStopEvent(std::uint32_t id) noexcept {
  return id == kEvTurboliftArrivalChime || id == 667112334u || id == 667112336u || id == 667112351u;
}

// Post-Horizons Space: Caustic, Thargoid Shutdown, Escape Pod, Exploration (DSS/FSS),
// Fuel Scooping, Neutron FSD Supercharge, Composition Scanner & Interdiction
constexpr std::uint32_t kEvCausticStart = 11262528u;
constexpr std::uint32_t kEvCausticStop = 11262535u;
constexpr std::uint32_t kEvTitanDeathLargeStop = 2140158572u;
constexpr std::uint32_t kEvTitanDeathMedStop = 2732904534u;
constexpr std::uint32_t kEvVesselShutdownGlitch = 1847857725u;
constexpr std::uint32_t kEvEscapePodStart = 2464460068u;
constexpr std::uint32_t kEvEscapePodStop = 2464460067u;
constexpr std::uint32_t kEvScoActivatedStart = 192980179u;
constexpr std::uint32_t kEvScoActivatedStop = 192980180u;
constexpr std::uint32_t kEvHyperdriveJump = 1436387846u;
constexpr std::uint32_t kEvSupercruiseManualExit = 4169532219u;

// Detailed Surface Scanner (DSS / gui_saa)
constexpr std::uint32_t kEvSaaFireProbe = 2401123797u;
constexpr std::uint32_t kEvSaaRingScanImpact = 4115771690u;
constexpr std::uint32_t kEvSaaReload = 713856178u;
constexpr std::uint32_t kEvDssComplete = 465457460u;

// Full Spectrum System Scanner (FSS / supercruise)
constexpr std::uint32_t kEvFssZoomInFull = 1292348648u;
constexpr std::uint32_t kEvFssZoomInFractional = 3057877782u;
constexpr std::uint32_t kEvFssZoomOutFull = 760106881u;
constexpr std::uint32_t kEvFssTunedReticule = 4025397154u;

// Fuel Scooping (supercruise)
constexpr std::uint32_t kEvFuelScoopStart = 1379158245u;
constexpr std::uint32_t kEvFuelReplenishStart = 80736983u;
constexpr std::uint32_t kEvFuelReplenishStop = 80736976u;
constexpr std::uint32_t kEvFuelTankFull = 3961532664u;

// Neutron / White Dwarf FSD Supercharge (supercruise)
constexpr std::uint32_t kEvFsdSuperchargeStart = 906422701u;
constexpr std::uint32_t kEvFsdSuperchargeStop = 906422698u;

// Composition Scanner (ship & SRV)
constexpr std::uint32_t kEvCodexScanStart = 1126439313u;
constexpr std::uint32_t kEvCodexScanStop = 1126439318u;
constexpr std::uint32_t kEvCodexScanSuccess = 3875588490u;

// Incoming Cargo Manifest Scan & Manifest Scan Neutraliser Jam-Success (Law & Disorder 4.5.0.0 / 337337).
// Verified in EliteDangerous64.exe (0x4225260 MainData initializer, 0x4231de0 update, 0x4232710 teardown),
// driven exclusively by the local player's cockpit Scaleform HUD (SetManifestScanner 0x2aef8b0 / 0x46ac640).
constexpr std::uint32_t kEvManifestScanLoop = 4156483204u;            // Manifest_ScanLoop
constexpr std::uint32_t kEvManifestScanComplete = 2716069343u;        // Manifest_ScanComplete
constexpr std::uint32_t kEvManifestScanOutOfRangeStart = 2667234797u; // Manifest_ScanOutOfRange_Start
constexpr std::uint32_t kEvManifestScanOutOfRangeStop = 4002299439u;  // Manifest_ScanOutOfRange_Stop
constexpr std::uint32_t kEvManifestScanEvaded = 1895401467u;          // Manifest_ScanEvaded
constexpr std::uint32_t kEvManifestJamSuccess = 512839936u;           // Manifest_JamSuccess

// Interdiction Resolution (supercruise)
constexpr std::uint32_t kEvInterdictionCapture = 946008530u;
constexpr std::uint32_t kEvInterdictionFail = 3045699576u;
constexpr std::uint32_t kEvInterdictionSuccess = 1383937157u;

// SRV Shields (Scarab, Scorpion & MEV Rhino — zero native Motion195; BreakShield_srv 2559411847u is excluded above)
constexpr std::uint32_t kEvSrvShieldReform = 3872299909u;
constexpr std::uint32_t kEvSrvShieldTurnOff = 3822146890u;

// Scarab Dual Plasma Repeater Turret (hpt_vehicle_plasmagun_lod0/lod1 — zero native Motion195;
// large settlement turret 682275130u is excluded above)
constexpr std::uint32_t kEvScarabTurretFireLod0 = 4004765271u;  // Firing_Hpt_Vehicle_Turret_lod0
constexpr std::uint32_t kEvScarabTurretFireLod1 = 4004765270u;  // Firing_Hpt_Vehicle_Turret_lod1

// All-SRV Cargo Scoop Deploy & Retract (Scarab, Scorpion, MEV Rhino — gui_shared_ship_and_srv,
// zero native Motion195; vehicle-side 3689381450u / 1822880502u are excluded above)
constexpr std::uint32_t kEvSrvCargoScoopDeployed = 1194026000u;   // CargoScoop_Deployed_SRV
constexpr std::uint32_t kEvSrvCargoScoopRetracted = 3352292318u;  // CargoScoop_Retracted_SRV

// MEV Rhino Mining Rig Deploy & Retract (gui_shared_ship_and_srv + scarab_self/other — zero native Motion195)
constexpr std::uint32_t kEvMiningRigDeployBarStart = 4210552952u;  // surfaceMiningDrill_GUIDeployBar_b
constexpr std::uint32_t kEvMiningRigDeployBarStop = 4210552959u;   // surfaceMiningDrill_GUIDeployBar_e
constexpr std::uint32_t kEvMiningRigSpawned = 1588410310u;         // surfaceMiningDrill_Spawned
constexpr std::uint32_t kEvMiningRigUnpackStart = 677351325u;      // surfaceMiningDrill_Unpack_b
constexpr std::uint32_t kEvMiningRigUnpackStop = 677351322u;       // surfaceMiningDrill_Unpack_e
constexpr std::uint32_t kEvMiningRigPackStart = 138697364u;        // surfaceMiningDrill_Pack_b
constexpr std::uint32_t kEvMiningRigPackStop = 138697363u;         // surfaceMiningDrill_Pack_e

// Scorpion SRV Boarding/Stow & Deploy (Scorpion_Int_CockpitEngines + AudioVehicleReporter — zero
// native Motion195; Frontier omitted all 5 Scarab/Stag boarding Motion195 sources from Scorpion).
// Strictly _scorpion_internal (local player cockpit emitter only; Scarab/Rhino remain 100% native).
// Note: In both Scarab_Int_CockpitEngines and Scorpion_Int_CockpitEngines, the 4 Wheels/Origin _e_
// events carry 0 Wwise actions (empty animation markers; only SRV_Stow_AutoRotate_e stops playback).
constexpr std::uint32_t kEvScorpionWheelsLeftStowStart = 3833773591u;    // SRV_WheelsLeft_Stow_b_scorpion_internal
constexpr std::uint32_t kEvScorpionWheelsLeftStowStop = 1958763364u;     // SRV_WheelsLeft_Stow_e_scorpion_internal (0 actions)
constexpr std::uint32_t kEvScorpionWheelsLeftDeployStart = 2320605589u;  // SRV_WheelsLeft_Deploy_b_scorpion_internal
constexpr std::uint32_t kEvScorpionWheelsLeftDeployStop = 2363959334u;   // SRV_WheelsLeft_Deploy_e_scorpion_internal (0 actions)
constexpr std::uint32_t kEvScorpionOriginStowStart = 2791859520u;        // SRV_Origin_Stow_b_scorpion_internal
constexpr std::uint32_t kEvScorpionOriginStowStop = 3128546059u;         // SRV_Origin_Stow_e_scorpion_internal (0 actions)
constexpr std::uint32_t kEvScorpionOriginDeployStart = 3729631638u;      // SRV_Origin_Deploy_b_scorpion_internal
constexpr std::uint32_t kEvScorpionOriginDeployStop = 587493125u;        // SRV_Origin_Deploy_e_scorpion_internal (0 actions)
// Posted by AudioVehicleReporter (0x14428ed99 / 0x14428edd3) for Scorpion_internal; omitted from
// Scorpion_Int_CockpitEngines so Wwise QueuePostEvent returns playing=0 while ObservePost still fires.
constexpr std::uint32_t kEvScorpionAutoRotateStart = 1326234496u;        // SRV_Stow_AutoRotate_b_scorpion_internal
constexpr std::uint32_t kEvScorpionAutoRotateStop = 1843017547u;         // SRV_Stow_AutoRotate_e_scorpion_internal

// Limpets (limpets_shared_9bae9000 & limpets_specific_b9bc151c — zero native Motion195 across all 88 events)
// Collector delivery directly into player ship cargo bay (ShipAudio)
constexpr std::uint32_t kEvLimpetDeliverCanister = 2874018759u;
constexpr std::uint32_t kEvLimpetDeliverChunk = 3966129603u;
// Self-scoped (_s) limpet attachments on player ship (Repair, Decontamination, FuelTransfer, HatchBreaker, Research, Recon)
constexpr std::uint32_t kEvLimpetAttachRepairStart = 4058776118u;
constexpr std::uint32_t kEvLimpetAttachRepairStop = 4058776113u;
constexpr std::uint32_t kEvLimpetAttachDeconStart = 2381068476u;
constexpr std::uint32_t kEvLimpetAttachDeconStop = 2381068475u;
constexpr std::uint32_t kEvLimpetAttachFuelStart = 3006909084u;
constexpr std::uint32_t kEvLimpetAttachFuelStop = 3006909083u;
constexpr std::uint32_t kEvLimpetAttachHatchStart = 4594795u;
constexpr std::uint32_t kEvLimpetAttachHatchStop = 4594796u;
constexpr std::uint32_t kEvLimpetAttachResearchStart = 3826291582u;
constexpr std::uint32_t kEvLimpetAttachResearchStop = 3826291577u;
constexpr std::uint32_t kEvLimpetAttachReconStart = 1552587884u;
constexpr std::uint32_t kEvLimpetAttachReconStop = 1552587883u;
// Prospector asteroid latch telemetry & deep-core motherlode scanning
constexpr std::uint32_t kEvLimpetProspectorDataStart = 3071960949u;
constexpr std::uint32_t kEvLimpetProspectorDataStop = 3071960946u;
constexpr std::uint32_t kEvLimpetMotherlodeScanStart = 3418977475u;
constexpr std::uint32_t kEvLimpetMotherlodeScanStop = 3418977476u;

// Incoming Player Ship Shield Impacts (physics_vehicles_shared_f4586f78 — audio-only in Frontier's banks).
// Native ownership verified in FUN_1440ce980 + FUN_1440aa120 (IsLocalPlayer bit 2) and FUN_144234e80
// (owner vtable +0x140 == 1): only _s / _bs / _es variants fire on the local player's ship shield bubble.
// _i_ (player inflicted on NPC), _o_ (NPC vs NPC), _Collision/_Friction (native PhysicsShip/ShipCockpit
// Motion195 exists), and ShipMetal_s_* (native Motion195 exists) are intentionally excluded.
constexpr std::uint32_t kEvShipShieldImpactSelf = 285258775u;       // ShipShield_s_Impact
constexpr std::uint32_t kEvShipShieldBeamStart = 1618490375u;       // ShipShield_bs_Impact
constexpr std::uint32_t kEvShipShieldBeamStop = 718417072u;         // ShipShield_es_Impact
constexpr std::uint32_t kEvShipShieldMultiBeamStart = 982173344u;   // ShipShield_bs_Impact_multibeam
constexpr std::uint32_t kEvShipShieldMultiBeamStop = 702593759u;    // ShipShield_es_Impact_multibeam

// Reloads, weapon handling, melee swings & pickups helpers
constexpr bool IsLightFpReload(std::uint32_t id) noexcept {
  switch (id) {
    case 1568017014u: case 3583129786u: case 3770748059u: case 2462809587u:
    case 2428313612u: case 3258497802u:
      return true;
    default:
      return false;
  }
}
constexpr bool IsHeavyFpReload(std::uint32_t id) noexcept {
  return id == 3831775847u || id == 3091333890u || id == 2801228603u;
}
constexpr bool IsWeaponDrawOrHolster(std::uint32_t id) noexcept {
  switch (id) {
    case 3389245408u: case 2186834784u: case 4210262225u: case 3312051807u:
    case 3336524536u: case 3259287464u: case 3101869785u: case 63137464u:
    case 2097101633u: case 1042635740u: case 2144405188u:
    case 4097137979u: case 4097137957u: case 1162413106u: case 1162413100u:
    case 1585479988u: case 1585479978u: case 2095904615u: case 2095904633u:
      return true;
    default:
      return false;
  }
}
constexpr bool IsAdsInEvent(std::uint32_t id) noexcept {
  return id == 2631649667u || id == 2631649693u;
}
constexpr bool IsMeleeSwingEvent(std::uint32_t id) noexcept {
  switch (id) {
    case 2293209096u: case 4292045567u: case 2415472255u: case 2415472225u:
    case 2590935946u: case 634446577u: case 634446575u:
      return true;
    default:
      return false;
  }
}
constexpr bool IsStandardPickupEvent(std::uint32_t id) noexcept {
  switch (id) {
    case 1811420978u: case 4274185866u: case 1175232975u: case 1197249546u:
    case 642153104u: case 3728718190u: case 54603499u:
      return true;
    default:
      return false;
  }
}
constexpr bool IsReactorCorePickupEvent(std::uint32_t id) noexcept {
  return id == 2209837091u || id == 295832534u;
}
constexpr bool IsGearOrTerminalClickEvent(std::uint32_t id) noexcept {
  switch (id) {
    case 2747473136u: case 3290864142u: case 1040176410u: case 534661419u:
    case 1420219065u: case 365009341u: case 156030892u: case 435495826u:
      return true;
    default:
      return false;
  }
}

}  // namespace odyssey
}  // namespace edtrace
