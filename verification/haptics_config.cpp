#include "edtrace/haptics_config.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/onfoot_haptics.hpp"
#include "edtrace/sco_haptics.hpp"
#include "edtrace/ship_weapon_haptics.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {
int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    ++g_failures;
  }
}

bool Near(float a, float b, float eps = 0.002f) {
  return std::fabs(a - b) <= eps;
}

void TestControllerDeviceIds() {
  for (const auto& example : {std::pair{"Auto", "auto"}, std::pair{"WIN:0A", "win:0a"},
                              std::pair{"LiNuX:A1b2", "linux:a1b2"},
                              std::pair{"GIFFB:746172676574", "giffb:746172676574"},
                              std::pair{"DIFFB:00112233445566778899AABBCCDDEEFF", "diffb:00112233445566778899aabbccddeeff"},
                              std::pair{"diffb:0011", "invalid"},
                              std::pair{"win:zz", "invalid"}}) {
    const auto ini = std::string("[Controller]\nDeviceId=") + example.first + "\n";
    const auto settings = edtrace::ParseHapticsConfigIni(ini.data(), ini.size());
    Check(std::strcmp(settings.controller_device.data(), example.second) == 0, "DeviceId resolves its canonical target");
  }
}

void TestForceFeedbackConfig() {
  const auto empty = edtrace::ParseHapticsConfigIni(nullptr, 0);
  Check(Near(empty.ffb.strength, 0.30f), "missing INI FFB Strength defaults to 30%");
  Check(Near(empty.ffb.low_hz, 20.0f) && Near(empty.ffb.high_hz, 52.0f), "missing INI FFB frequencies default to 20/52 Hz");
  Check(std::strcmp(empty.ffb_mirror_device.data(), "none") == 0, "missing INI MirrorDeviceId defaults to none");

  const char* valid_ini =
      "[ForceFeedback]\r\n"
      "Strength=45\r\n"
      "LowFrequencyHz=18\r\n"
      "HighFrequencyHz=64\r\n"
      "MirrorDeviceId=GIFFB:746172676574\r\n";
  const auto valid = edtrace::ParseHapticsConfigIni(valid_ini, std::strlen(valid_ini));
  Check(Near(valid.ffb.strength, 0.45f), "FFB Strength=45");
  Check(Near(valid.ffb.low_hz, 18.0f) && Near(valid.ffb.high_hz, 64.0f), "FFB frequencies 18/64 Hz");
  Check(std::strcmp(valid.ffb_mirror_device.data(), "giffb:746172676574") == 0, "FFB MirrorDeviceId accepts giffb");

  const char* clamped_ini =
      "[ForceFeedback]\n"
      "Strength=200\n"
      "LowFrequencyHz=2\n"
      "HighFrequencyHz=999\n"
      "MirrorDeviceId=DIFFB:00112233445566778899AABBCCDDEEFF\n";
  const auto clamped = edtrace::ParseHapticsConfigIni(clamped_ini, std::strlen(clamped_ini));
  Check(Near(clamped.ffb.strength, 1.0f), "FFB Strength clamps at 100%");
  Check(Near(clamped.ffb.low_hz, 8.0f) && Near(clamped.ffb.high_hz, 100.0f), "FFB frequencies clamp to safe bounds");
  Check(std::strcmp(clamped.ffb_mirror_device.data(), "diffb:00112233445566778899aabbccddeeff") == 0,
        "FFB MirrorDeviceId accepts 32-hex diffb");

  const char* invalid_ini =
      "[ForceFeedback]\n"
      "Strength=-5\n"
      "LowFrequencyHz=abc\n"
      "HighFrequencyHz=10\n"
      "MirrorDeviceId=win:746172676574\n";
  const auto inv = edtrace::ParseHapticsConfigIni(invalid_ini, std::strlen(invalid_ini));
  Check(Near(inv.ffb.strength, 0.0f), "FFB negative Strength clamps to 0%");
  Check(Near(inv.ffb.low_hz, 20.0f), "invalid LowFrequencyHz preserves default 20 Hz");
  Check(Near(inv.ffb.high_hz, 25.0f), "below-min HighFrequencyHz clamps to 25 Hz");
  Check(std::strcmp(inv.ffb_mirror_device.data(), "invalid") == 0, "non-FFB MirrorDeviceId marked invalid");

  const char* none_ini = "[ForceFeedback]\nMirrorDeviceId=auto\n";
  const auto none_cfg = edtrace::ParseHapticsConfigIni(none_ini, std::strlen(none_ini));
  Check(std::strcmp(none_cfg.ffb_mirror_device.data(), "none") == 0, "MirrorDeviceId=auto resolves to none");
}

void TestProxyChainConfig() {
  const auto empty = edtrace::ParseHapticsConfigIni(nullptr, 0);
  Check(std::strcmp(empty.proxy_chain_dll.data(), "none") == 0, "missing INI ChainDll defaults to none");

  const struct {
    const char* raw;
    const char* expected;
  } cases[] = {
      {"none", "none"},
      {"NONE", "none"},
      {"", "none"},
      {"dinput8_devreorder.dll", "dinput8_devreorder.dll"},
      {"inputchain/dinput8_specialk.dll", "inputchain/dinput8_specialk.dll"},
      {"inputchain\\dinput8_x360ce.dll", "inputchain/dinput8_x360ce.dll"},
      {"dinput8.dll", "invalid"},
      {"DINPUT8.DLL", "invalid"},
      {"inputchain/dinput8.dll", "invalid"},
      {"inputchain\\DINPUT8.DLL", "invalid"},
      {"../dinput8_escape.dll", "invalid"},
      {"inputchain/../dinput8_escape.dll", "invalid"},
      {"/abs/dinput8_abs.dll", "invalid"},
      {"C:\\Windows\\System32\\dinput8.dll", "invalid"},
      {"dinput8_bad.txt", "invalid"},
      {".dll", "invalid"},
      {"inputchain/.dll", "invalid"},
      {"inputchain/", "invalid"},
      {"inputchain//dinput8_dup.dll", "invalid"},
      {"dinput8_a*b.dll", "invalid"},
      {"dinput8_a?b.dll", "invalid"},
      {"dinput8_a\"b.dll", "invalid"},
      {"dinput8_a<b.dll", "invalid"},
      {"dinput8_a>b.dll", "invalid"},
      {"dinput8_a|b.dll", "invalid"},
      {"inputchain /dinput8_a.dll", "invalid"},
      {"inputchain./dinput8_a.dll", "invalid"},
      {"dinput8_\xc3\xbc.dll", "invalid"},
  };
  for (const auto& entry : cases) {
    const std::string ini = std::string("[Proxy]\r\nChainDll=") + entry.raw + "\r\n";
    const auto parsed = edtrace::ParseHapticsConfigIni(ini.data(), ini.size());
    Check(std::strcmp(parsed.proxy_chain_dll.data(), entry.expected) == 0,
          "Proxy ChainDll parses and validates strictly");
  }
  // INI comment delimiters and length boundary checks directly against the shared validator.
  Check(!edtrace::IsValidProxyChainDllPath("dinput8_mod#1.dll"), "ChainDll rejects # comment char");
  Check(!edtrace::IsValidProxyChainDllPath("dinput8_mod;1.dll"), "ChainDll rejects ; comment char");
  Check(!edtrace::IsValidProxyChainDllPath(" dinput8_a.dll"), "ChainDll rejects leading space in segment");
  const std::string max_valid = std::string(edtrace::kProxyChainPathCapacity - 5, 'a') + ".dll";
  const std::string too_long = std::string(edtrace::kProxyChainPathCapacity - 4, 'a') + ".dll";
  Check(max_valid.size() == edtrace::kProxyChainPathCapacity - 1 &&
            edtrace::IsValidProxyChainDllPath(max_valid),
        "ChainDll accepts path at kProxyChainPathCapacity - 1");
  Check(too_long.size() == edtrace::kProxyChainPathCapacity &&
            !edtrace::IsValidProxyChainDllPath(too_long),
        "ChainDll rejects path at kProxyChainPathCapacity");
}

void TestComfortConfig() {
  const auto empty = edtrace::ParseHapticsConfigIni(nullptr, 0);
  Check(empty.comfort.enabled && empty.comfort.apply_to_native &&
        empty.comfort.sustain_taper && empty.comfort.mute_menu_cameras,
        "missing INI enables [Comfort] peak limiter, native protection, sustain taper, and camera mute");
  Check(Near(empty.comfort.peak_ceiling, 0.85f) &&
        Near(empty.comfort.sustain_grip_ceiling, 0.32f) &&
        Near(empty.comfort.sustain_trigger_ceiling, 0.18f),
        "missing INI [Comfort] ceilings default to 85% / 32% / 18%");
  Check(empty.trigger_handedness == edtrace::TriggerHandedness::Auto,
        "missing INI defaults [Comfort] TriggerHandedness to auto");

  const char* custom_ini =
      "[Comfort]\r\n"
      "Enabled=0\r\n"
      "PeakCeiling=75\r\n"
      "ApplyToNative=off\r\n"
      "SustainTaper=false\r\n"
      "SustainGripCeiling=28\r\n"
      "SustainTriggerCeiling=14\r\n"
      "MuteMenuCameras=0\r\n"
      "TriggerHandedness=left\r\n";
  const auto custom = edtrace::ParseHapticsConfigIni(custom_ini, std::strlen(custom_ini));
  Check(!custom.comfort.enabled && !custom.comfort.apply_to_native &&
        !custom.comfort.sustain_taper && !custom.comfort.mute_menu_cameras,
        "[Comfort] boolean toggles parse cleanly");
  Check(custom.trigger_handedness == edtrace::TriggerHandedness::Left,
        "[Comfort] TriggerHandedness=left parses cleanly");
  Check(Near(custom.comfort.peak_ceiling, 0.75f) &&
        Near(custom.comfort.sustain_grip_ceiling, 0.28f) &&
        Near(custom.comfort.sustain_trigger_ceiling, 0.14f),
        "[Comfort] custom ceilings parse cleanly");

  for (const auto& entry : {
           std::pair{"auto", edtrace::TriggerHandedness::Auto},
           std::pair{"AUTO", edtrace::TriggerHandedness::Auto},
           std::pair{"right", edtrace::TriggerHandedness::Right},
           std::pair{"Default", edtrace::TriggerHandedness::Right},
           std::pair{"left", edtrace::TriggerHandedness::Left},
           std::pair{"SWAPPED", edtrace::TriggerHandedness::Left},
           std::pair{"bogus", edtrace::TriggerHandedness::Auto}}) {
    const std::string ini = std::string("[Comfort]\nTriggerHandedness=") + entry.first + "\n";
    const auto parsed = edtrace::ParseHapticsConfigIni(ini.data(), ini.size());
    Check(parsed.trigger_handedness == entry.second,
          "[Comfort] TriggerHandedness parses auto/right/default/left/swapped and preserves default on invalid");
  }

  const char* clamp_ini =
      "[Comfort]\n"
      "PeakCeiling=180\n"
      "SustainGripCeiling=-15\n"
      "SustainTriggerCeiling=invalid\n"
      "MuteMenuCameras=invalid\n";
  const auto clamped = edtrace::ParseHapticsConfigIni(clamp_ini, std::strlen(clamp_ini));
  Check(Near(clamped.comfort.peak_ceiling, 1.0f), "[Comfort] PeakCeiling clamps at 100%");
  Check(Near(clamped.comfort.sustain_grip_ceiling, 0.0f), "[Comfort] negative SustainGripCeiling clamps at 0%");
  Check(Near(clamped.comfort.sustain_trigger_ceiling, 0.18f),
        "[Comfort] invalid SustainTriggerCeiling preserves default 18%");
  Check(clamped.comfort.mute_menu_cameras,
        "[Comfort] invalid MuteMenuCameras preserves default true");
}

void TestMissingAndLegacyDefaults() {
  const auto empty = edtrace::ParseHapticsConfigIni(nullptr, 0);
  Check(!empty.onfoot_enabled, "missing INI keeps OnFoot disabled");
  Check(!empty.ship_combat_enabled, "missing INI keeps ShipCombat disabled");
  Check(empty.sco_enabled, "missing INI keeps SCO enabled");
  Check(!empty.space_enabled, "missing INI inherits Space disabled from OnFoot");
  Check(!empty.srv_enabled, "missing INI inherits SRV disabled from OnFoot");
  Check(Near(empty.onfoot_strength, 0.60f), "missing INI OnFoot strength 60%");
  Check(Near(empty.ship_combat_strength, 0.60f), "missing INI ShipCombat strength 60%");
  Check(Near(empty.sco_strength, 0.60f), "missing INI SCO strength 60%");
  Check(Near(empty.native.strength, 1.0f), "missing INI Native strength 100%");
  Check(Near(empty.native.main_motors, 1.0f), "missing INI Native main 100%");
  Check(Near(empty.native.trigger_motors, 1.0f), "missing INI Native triggers 100%");
  Check(empty.ship_scales.hull_size_scaling, "missing INI HullSizeScaling on");
  Check(empty.ship_scales.trigger_strength == 0.0f, "old configs keep weapon trigger kick off");
  Check(!empty.telemetry_publish_events, "missing INI keeps [Telemetry] PublishEvents off by default");
  const char* tel_off = "[Telemetry]\r\nPublishEvents=0\r\n";
  Check(!edtrace::ParseHapticsConfigIni(tel_off, std::strlen(tel_off)).telemetry_publish_events,
        "[Telemetry] PublishEvents=0 keeps event publishing off");
  const char* tel_one = "[Telemetry]\r\nPublishEvents=1\r\n";
  Check(edtrace::ParseHapticsConfigIni(tel_one, std::strlen(tel_one)).telemetry_publish_events,
        "[Telemetry] PublishEvents=1 enables event publishing");
  const char* tel_false = "[Telemetry]\nPublishEvents=false\n";
  Check(!edtrace::ParseHapticsConfigIni(tel_false, std::strlen(tel_false)).telemetry_publish_events,
        "[Telemetry] PublishEvents=false disables event publishing");
  const char* tel_on = "[Telemetry]\nPublishEvents=true\n";
  Check(edtrace::ParseHapticsConfigIni(tel_on, std::strlen(tel_on)).telemetry_publish_events,
        "[Telemetry] PublishEvents=true enables event publishing");
  Check(std::strcmp(empty.controller_output.data(), "auto") == 0, "missing INI Output=auto");

  // Legacy minimal 4-section native-only INI
  const char* native_only =
      "[OnFoot]\r\nEnabled=0\r\nStrength=60\r\n"
      "[SCO]\r\nEnabled=0\r\nStrength=60\r\n"
      "[ShipCombat]\r\nEnabled=0\r\nStrength=60\r\n"
      "[Controller]\r\nOutput=xinput\r\n";
  const auto leg_off = edtrace::ParseHapticsConfigIni(native_only, std::strlen(native_only));
  Check(!leg_off.AnySupplementalEnabled(), "legacy native-only INI disables all added engines");
  Check(!leg_off.space_enabled && !leg_off.srv_enabled, "legacy native-only INI disables Space/SRV");
  Check(std::strcmp(leg_off.controller_output.data(), "xinput") == 0, "legacy Output=xinput");

  // Legacy minimal 4-section enabled INI inherits into Space & SRV
  const char* legacy_on =
      "[OnFoot]\nEnabled=1\nStrength=75\n"
      "[SCO]\nEnabled=1\nStrength=50\n"
      "[ShipCombat]\nEnabled=1\nStrength=80\n";
  const auto leg_on = edtrace::ParseHapticsConfigIni(legacy_on, std::strlen(legacy_on));
  Check(leg_on.onfoot_enabled && leg_on.space_enabled && leg_on.srv_enabled,
        "legacy OnFoot=1 enables Space and SRV");
  Check(Near(leg_on.space_strength, 0.75f) && Near(leg_on.srv_strength, 0.75f),
        "legacy OnFoot Strength=75 propagates to Space and SRV");
}

void TestFullParsingEdgeCasesAndBoms() {
  const std::string body =
      "# Header hash comment\r\n"
      "; Semicolon comment\r\n"
      "[native]\r\n"
      "  Strength = 80 ; inline comment\r\n"
      "  MainMotors = 90 # hash inline\r\n"
      "  TriggerMotors = 150\r\n"
      "[Native.Categories]\r\n"
      "ShipWeapons=140\r\n"
      "ShipImpacts=130\r\n"
      "ShipEnginesAndModules=45\r\n"
      "FsdAndSupercruise=65\r\n"
      "DockingAndStations=70\r\n"
      "Srv=115\r\n"
      "Explosions=125\r\n"
      "ThargoidAndEnvironment=85\r\n"
      "TransitionsAndUI=30\r\n"
      "Other=55\r\n"
      "[OnFoot]\r\n"
      "Enabled=true\r\n"
      "Strength=150\r\n"  // clamps to 100
      "[OnFoot.Movement]\r\n"
      "Footsteps=-20\r\n"       // clamps to 0
      "JumpTakeoff=250\r\n"     // clamps to 200
      "Landings=invalid\r\n"    // keeps default 100
      "HardLandings=135\r\n"
      "CrouchAndFlora=40\r\n"
      "Jetpack=95\r\n"
      "Turbolift=50\r\n"
      "[OnFoot.Combat]\r\n"
      "Weapons=110\r\nWeaponHandling=80\r\nMelee=120\r\nGrenades=140\r\n"
      "NearbyExplosions=130\r\nBulletWhizzbys=75\r\nIncomingDamage=150\r\n"
      "SuitShields=90\r\nHitConfirmations=60\r\n"
      "[OnFoot.Tools]\r\n"
      "ArcCutter=115\r\nEnergyLink=85\r\nProfileAnalyser=70\r\nGeneticSampler=95\r\nEBreach=105\r\n"
      "[OnFoot.SuitAndWorld]\r\n"
      "VitalsAndHeartbeat=160\r\nVisorAndAirlock=80\r\nPickupsAndUI=50\r\nConflictZones=110\r\n"
      "[ShipCombat]\r\n"
      "Enabled=yes\r\nStrength=70\r\n"
      "[ShipCombat.Weapons]\r\n"
      "HullSizeScaling=off\r\n"
      "TriggerStrength=300\r\n"
      "BeamLasers=60\r\nPulseAndBurstLasers=80\r\nMulticannons=120\r\n"
      "PlasmaAndRepeaters=140\r\nFragmentAndFlak=130\r\nMissilesTorpedoesMines=110\r\nMiningTools=75\r\n"
      "[ShipCombat.DefensesAndUtilities]\r\n"
      "ShieldImpacts=145\r\nHeatAndCausticSinks=90\r\nChaffAndPointDefence=65\r\nEcmAndNeutraliser=125\r\n"
      "[SCO]\r\n"
      "Enabled=on\r\nStrength=50\r\nEngageJolt=120\r\nTurbulence=160\r\nDisengageJolt=40\r\n"
      "[Space]\r\n"
      "Enabled=1\r\nStrength=45\r\n"
      "FuelScooping=80\r\nFsdSupercharge=130\r\nSurfaceScannerDSS=90\r\nSystemScannerFSS=70\r\n"
      "CompositionScanner=85\r\nManifestScanner=115\r\nLimpets=95\r\nHatchBreakerAlarm=180\r\nInterdiction=150\r\n"
      "CausticAndThargoid=110\r\nEscapePod=125\r\nFlightDynamics=145\r\n"
      "[SRV]\r\n"
      "Enabled=0\r\nStrength=35\r\nScarabTurret=125\r\nScorpionTurret=110\r\nScorpionMissile=140\r\n"
      "SrvThrusters=95\r\nSrvCargoScoop=130\r\nSrvShields=75\r\nScorpionBoarding=135\r\nRhinoMiningRig=160\r\n"
      "[Controller]\r\n"
      "Output=XINPUT\r\n";

  // UTF-8 BOM prefix
  const std::string utf8_bom = std::string("\xEF\xBB\xBF", 3) + body;
  const auto cfg = edtrace::ParseHapticsConfigIni(utf8_bom.data(), utf8_bom.size());

  Check(Near(cfg.native.strength, 0.80f), "Native Strength=80");
  Check(Near(cfg.native.main_motors, 0.90f), "Native MainMotors=90");
  Check(Near(cfg.native.trigger_motors, 1.50f), "Native TriggerMotors=150");
  Check(Near(cfg.native.EffectiveMainScale(), 0.72f), "Native EffectiveMainScale=0.72");
  Check(Near(cfg.native.EffectiveTriggerScale(), 1.20f), "Native EffectiveTriggerScale=1.20");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::ShipWeapons), 1.40f), "Native ShipWeapons");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::ShipImpacts), 1.30f), "Native ShipImpacts");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::ShipEnginesAndModules), 0.45f), "Native ShipEnginesAndModules");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::FsdAndSupercruise), 0.65f), "Native FsdAndSupercruise");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::DockingAndStations), 0.70f), "Native DockingAndStations");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::Srv), 1.15f), "Native Srv");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::Explosions), 1.25f), "Native Explosions");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::ThargoidAndEnvironment), 0.85f), "Native ThargoidAndEnvironment");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::TransitionsAndUI), 0.30f), "Native TransitionsAndUI");
  Check(Near(cfg.native.Category(edtrace::NativeMotionCategory::Other), 0.55f), "Native Other");

  Check(cfg.onfoot_enabled && Near(cfg.onfoot_strength, 1.0f), "OnFoot Strength clamps to 100%");
  Check(Near(cfg.onfoot_scales.footsteps, 0.0f), "Footsteps negative clamps to 0");
  Check(Near(cfg.onfoot_scales.jump_takeoff, 2.0f), "JumpTakeoff >200 clamps to 200%");
  Check(Near(cfg.onfoot_scales.landings, 1.0f), "Landings invalid keeps default 100%");
  Check(Near(cfg.onfoot_scales.hard_landings, 1.35f), "HardLandings=135");
  Check(Near(cfg.onfoot_scales.crouch_and_flora, 0.40f), "CrouchAndFlora=40");
  Check(Near(cfg.onfoot_scales.jetpack, 0.95f), "Jetpack=95");
  Check(Near(cfg.onfoot_scales.turbolift, 0.50f), "Turbolift=50");
  Check(Near(cfg.onfoot_scales.weapons, 1.10f) && Near(cfg.onfoot_scales.weapon_handling, 0.80f), "OnFoot weapons/handling");
  Check(Near(cfg.onfoot_scales.melee, 1.20f) && Near(cfg.onfoot_scales.grenades, 1.40f), "OnFoot melee/grenades");
  Check(Near(cfg.onfoot_scales.nearby_explosions, 1.30f) && Near(cfg.onfoot_scales.bullet_whizzbys, 0.75f), "OnFoot blasts/whizzbys");
  Check(Near(cfg.onfoot_scales.incoming_damage, 1.50f) && Near(cfg.onfoot_scales.suit_shields, 0.90f), "OnFoot dmg/shields");
  Check(Near(cfg.onfoot_scales.hit_confirmations, 0.60f), "OnFoot hit confirms");
  Check(Near(cfg.onfoot_scales.arc_cutter, 1.15f) && Near(cfg.onfoot_scales.energy_link, 0.85f), "OnFoot tools 1");
  Check(Near(cfg.onfoot_scales.profile_analyser, 0.70f) && Near(cfg.onfoot_scales.genetic_sampler, 0.95f), "OnFoot tools 2");
  Check(Near(cfg.onfoot_scales.ebreach, 1.05f), "OnFoot ebreach");
  Check(Near(cfg.onfoot_scales.vitals_and_heartbeat, 1.60f) && Near(cfg.onfoot_scales.visor_and_airlock, 0.80f), "OnFoot vitals/visor");
  Check(Near(cfg.onfoot_scales.pickups_and_ui, 0.50f) && Near(cfg.onfoot_scales.conflict_zones, 1.10f), "OnFoot pickups/cz");

  Check(cfg.ship_combat_enabled && Near(cfg.ship_combat_strength, 0.70f), "ShipCombat master");
  Check(!cfg.ship_scales.hull_size_scaling, "HullSizeScaling=off");
  Check(Near(cfg.EffectiveShipWeaponScales().trigger_strength, 3.0f), "weapon trigger strength permits 300 percent");
  Check(Near(cfg.ship_scales.beam_lasers, 0.60f) && Near(cfg.ship_scales.pulse_and_burst_lasers, 0.80f), "Ship lasers");
  Check(Near(cfg.ship_scales.multicannons, 1.20f) && Near(cfg.ship_scales.plasma_and_repeaters, 1.40f), "Ship MC/Plasma");
  Check(Near(cfg.ship_scales.fragment_and_flak, 1.30f) && Near(cfg.ship_scales.missiles_torpedoes_mines, 1.10f), "Ship Frag/Missiles");
  Check(Near(cfg.ship_scales.mining_tools, 0.75f), "Ship mining");
  Check(Near(cfg.onfoot_scales.ship_shield_impacts, 1.45f), "Ship shield impacts");
  Check(Near(cfg.ship_scales.heat_and_caustic_sinks, 0.90f) && Near(cfg.ship_scales.chaff_and_point_defence, 0.65f), "Ship utilities");
  Check(Near(cfg.ship_scales.ecm_and_neutraliser, 1.25f), "Ship ECM");

  Check(cfg.sco_enabled && Near(cfg.sco_strength, 0.50f), "SCO master");
  Check(Near(cfg.sco_scales.engage_jolt, 1.20f) && Near(cfg.sco_scales.turbulence, 1.60f) &&
        Near(cfg.sco_scales.disengage_jolt, 0.40f), "SCO aspects");

  Check(cfg.space_enabled && Near(cfg.space_strength, 0.45f), "Space independent master");
  Check(Near(cfg.onfoot_scales.fuel_scooping, 0.80f) && Near(cfg.onfoot_scales.fsd_supercharge, 1.30f), "Space scoop/fsd");
  Check(Near(cfg.onfoot_scales.surface_scanner_dss, 0.90f) && Near(cfg.onfoot_scales.system_scanner_fss, 0.70f), "Space DSS/FSS");
  Check(Near(cfg.onfoot_scales.composition_scanner, 0.85f) && Near(cfg.onfoot_scales.manifest_scanner, 1.15f) &&
        Near(cfg.onfoot_scales.limpets, 0.95f), "Space codex/manifest/limpets");
  Check(Near(cfg.onfoot_scales.hatch_breaker_alarm, 1.80f) && Near(cfg.onfoot_scales.interdiction, 1.50f), "Space hatch/interdiction");
  Check(Near(cfg.onfoot_scales.caustic_and_thargoid, 1.10f) && Near(cfg.onfoot_scales.escape_pod, 1.25f) &&
        Near(cfg.onfoot_scales.flight_dynamics, 1.45f), "Space caustic/escape/flight_dynamics");
  {
    const auto fd_default = edtrace::ParseHapticsConfigIni(nullptr, 0);
    Check(Near(fd_default.onfoot_scales.flight_dynamics, 1.0f), "FlightDynamics defaults to 100%");
    const char* fd_neg = "[Space]\nFlightDynamics=-10\n";
    const char* fd_hi = "[Space]\nFlightDynamics=300\n";
    const char* fd_bad = "[Space]\nFlightDynamics=abc\n";
    Check(Near(edtrace::ParseHapticsConfigIni(fd_neg, std::strlen(fd_neg)).onfoot_scales.flight_dynamics, 0.0f),
          "FlightDynamics negative clamps to 0");
    Check(Near(edtrace::ParseHapticsConfigIni(fd_hi, std::strlen(fd_hi)).onfoot_scales.flight_dynamics, 2.0f),
          "FlightDynamics >200 clamps to 200%");
    Check(Near(edtrace::ParseHapticsConfigIni(fd_bad, std::strlen(fd_bad)).onfoot_scales.flight_dynamics, 1.0f),
          "FlightDynamics invalid preserves default 100%");
  }

  Check(!cfg.srv_enabled && Near(cfg.srv_strength, 0.35f), "SRV independent disabled master");
  // Multi-output v2 [Seat] Profile parsing in UTF-8 and UTF-16LE (plus >16 KiB safety bound)
  {
    const std::string multi_seat =
        "1 25 40 1 1 0 0 PPPPBBBB hf8-id 100 75 60 100 100 85 100 100|"
        "6 10 40 1 1 0 0 XXXAXXXX linux-audio-71646163 100 75 60 100 100 85 100 100 "
        "100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 100 "
        "v2 1 0 LRCWBDST 100 100 0 30 55 46 35 38 56 28 65 40 25 65 2047 2047 2047 2047 2047 2047 2047 2047 100 100 100 55 00030000";
    const std::string ini = "[Seat]\r\nProfile=" + multi_seat + "\r\n";
    const auto parsed_utf8 = edtrace::ParseHapticsConfigIni(ini.data(), ini.size());
    Check(parsed_utf8.seat_profile == multi_seat, "UTF-8 preserves long multi-output v2 [Seat] Profile");
    std::string utf16("\xFF\xFE", 2);
    for (unsigned char ch : ini) { utf16.push_back(static_cast<char>(ch)); utf16.push_back('\0'); }
    const auto parsed_utf16 = edtrace::ParseHapticsConfigIni(utf16.data(), utf16.size());
    Check(parsed_utf16.seat_profile == multi_seat, "UTF-16LE preserves long multi-output v2 [Seat] Profile");
    const std::string huge = "[Seat]\nProfile=" + std::string(20000, 'a') + "\n";
    const auto parsed_huge = edtrace::ParseHapticsConfigIni(huge.data(), huge.size());
    Check(parsed_huge.seat_profile.empty(), "oversized >16 KiB [Seat] Profile is safely ignored");
  }
  Check(Near(cfg.onfoot_scales.scarab_turret, 1.25f) && Near(cfg.onfoot_scales.scorpion_turret, 1.10f) &&
        Near(cfg.onfoot_scales.scorpion_missile, 1.40f) && Near(cfg.onfoot_scales.srv_thrusters, 0.95f) &&
        Near(cfg.onfoot_scales.srv_cargo_scoop, 1.30f) && Near(cfg.onfoot_scales.srv_shields, 0.75f) &&
        Near(cfg.onfoot_scales.scorpion_boarding, 1.35f) &&
        Near(cfg.onfoot_scales.rhino_mining_rig, 1.60f), "SRV aspects including Scarab/thrusters/scoop/ScorpionBoarding/Rhino");
  Check(std::strcmp(cfg.controller_output.data(), "xinput") == 0, "Output lowercased to xinput");

  // UTF-16LE BOM parsing check including large (>64 KiB decoded) file tail preservation
  std::string utf16;
  utf16.push_back(static_cast<char>(0xFF));
  utf16.push_back(static_cast<char>(0xFE));
  auto append_u16 = [&](const std::string& s) {
    for (char ch : s) { utf16.push_back(ch); utf16.push_back('\0'); }
  };
  append_u16("[Native]\r\nStrength=50\r\n");
  for (int i = 0; i < 1200; ++i) append_u16("; padding comment line exceeding 64 KiB UTF-16LE decoded offset\r\n");
  append_u16("[SCO]\r\nTurbulence=125\r\n[SRV]\r\nRhinoMiningRig=175\r\n[Controller]\r\nOutput=xinput\r\n");
  const auto u16_cfg = edtrace::ParseHapticsConfigIni(utf16.data(), utf16.size());
  Check(Near(u16_cfg.native.strength, 0.50f), "UTF-16LE Native Strength=50");
  Check(Near(u16_cfg.sco_scales.turbulence, 1.25f), "UTF-16LE tail past 64 KiB parses SCO Turbulence=125");
  Check(Near(u16_cfg.onfoot_scales.rhino_mining_rig, 1.75f), "UTF-16LE tail past 64 KiB parses RhinoMiningRig=175");
  Check(std::strcmp(u16_cfg.controller_output.data(), "xinput") == 0, "UTF-16LE tail past 64 KiB parses Output=xinput");
}

void TestShippedTemplateFile(const char* path) {
  std::ifstream input(path, std::ios::binary);
  Check(static_cast<bool>(input), "open shipped config/nhoe.ini");
  if (!input) return;
  const std::string data((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  Check(data.find("[ShipCombat]\r\nEnabled=1\r\nStrength=60\r\n") != std::string::npos,
        "shipped INI preserves packaging ShipCombat header contract");
  Check(data.find("Output=auto\r\n") != std::string::npos,
        "shipped INI preserves Output=auto CRLF");
  const auto cfg = edtrace::ParseHapticsConfigIni(data.data(), data.size());
  Check(cfg.onfoot_enabled && cfg.ship_combat_enabled && cfg.sco_enabled && cfg.space_enabled && cfg.srv_enabled,
        "shipped INI enables all added sections");
  Check(Near(cfg.onfoot_strength, 0.60f) && Near(cfg.ship_combat_strength, 0.60f) &&
        Near(cfg.sco_strength, 0.60f) && Near(cfg.space_strength, 0.60f) && Near(cfg.srv_strength, 0.60f),
        "shipped INI uses 60% section defaults");
  Check(Near(cfg.native.strength, 1.0f) && Near(cfg.native.main_motors, 1.0f) && Near(cfg.native.trigger_motors, 1.0f),
        "shipped INI uses 100% native defaults");
  Check(data.find("[Comfort]\r\n") != std::string::npos &&
        data.find("TriggerHandedness=auto\r\n") != std::string::npos &&
        cfg.comfort.enabled && cfg.comfort.apply_to_native && cfg.comfort.sustain_taper &&
        cfg.trigger_handedness == edtrace::TriggerHandedness::Auto &&
        Near(cfg.comfort.peak_ceiling, 0.85f) &&
        Near(cfg.comfort.sustain_grip_ceiling, 0.32f) &&
        Near(cfg.comfort.sustain_trigger_ceiling, 0.18f),
        "shipped INI configures [Comfort] defaults including TriggerHandedness=auto with CRLF");
  Check(cfg.ship_scales.hull_size_scaling, "shipped INI enables HullSizeScaling");
  Check(Near(cfg.ship_scales.trigger_strength, 1.0f), "fresh installs enable weapon trigger kick at 100 percent");
  Check(std::strcmp(cfg.controller_output.data(), "auto") == 0, "shipped INI sets Output=auto");
  Check(Near(cfg.ffb.strength, 0.30f) && Near(cfg.ffb.low_hz, 20.0f) && Near(cfg.ffb.high_hz, 52.0f) &&
            std::strcmp(cfg.ffb_mirror_device.data(), "none") == 0,
        "shipped INI sets safe 30 percent ForceFeedback defaults and MirrorDeviceId=none");
  Check(data.find("[Proxy]\r\nChainDll=none\r\n") != std::string::npos &&
            std::strcmp(cfg.proxy_chain_dll.data(), "none") == 0,
        "shipped INI sets [Proxy] ChainDll=none with CRLF");
  Check(data.find("ManifestScanner=100\r\n") != std::string::npos &&
        Near(cfg.onfoot_scales.manifest_scanner, 1.0f),
        "shipped INI sets [Space] ManifestScanner=100 with CRLF");
  Check(data.find("FlightDynamics=100\r\n") != std::string::npos &&
        Near(cfg.onfoot_scales.flight_dynamics, 1.0f),
        "shipped INI sets [Space] FlightDynamics=100 with CRLF");
  Check(data.find("[Telemetry]\r\nPublishEvents=0\r\n") != std::string::npos &&
            !cfg.telemetry_publish_events,
        "shipped INI sets [Telemetry] PublishEvents=0 with CRLF");
}

void TestNativeCategoriesAndBufferScaling() {
  using Cat = edtrace::NativeMotionCategory;
  Check(edtrace::ClassifyNativeMotionSound(665334483u) == Cat::ShipWeapons, "Small Cannon -> ShipWeapons");
  Check(edtrace::ClassifyNativeMotionSound(192245096u) == Cat::ShipImpacts, "ShipMetal_s_Impact -> ShipImpacts");
  Check(edtrace::ClassifyNativeMotionSound(60810340u) == Cat::ShipEnginesAndModules, "Cockpit engine -> ShipEnginesAndModules");
  Check(edtrace::ClassifyNativeMotionSound(725528370u) == Cat::FsdAndSupercruise, "FSD hyperspace -> FsdAndSupercruise");
  Check(edtrace::ClassifyNativeMotionSound(551598453u) == Cat::DockingAndStations, "launchland_docked -> DockingAndStations");
  Check(edtrace::ClassifyNativeMotionSound(614190459u) == Cat::Srv, "BreakShield_srv -> Srv");
  Check(edtrace::ClassifyNativeMotionSound(63459812u) == Cat::Explosions, "vfx_explosions -> Explosions");
  Check(edtrace::ClassifyNativeMotionSound(227025062u) == Cat::ThargoidAndEnvironment, "tg_imprint -> ThargoidAndEnvironment");
  Check(edtrace::ClassifyNativeMotionSound(97086610u) == Cat::TransitionsAndUI, "gui transition -> TransitionsAndUI");
  Check(edtrace::ClassifyNativeMotionSound(24629551u) == Cat::Other, "unmapped shared -> Other");
  Check(edtrace::ClassifyNativeMotionSound(999999999u) == Cat::Other, "unknown id -> Other");

  edtrace::ResetNativeMotionCategoryScales();
  edtrace::ResetNativeWeaponMotionHullState();

  // 1) Non-weapon native voice scales by [Native.Categories] even with ShipWeaponHaptics inactive
  edtrace::NativeHapticsConfig ncfg{};
  ncfg.Category(Cat::ShipEnginesAndModules) = 0.50f;
  ncfg.Category(Cat::DockingAndStations) = 0.0f;
  ncfg.Category(Cat::ShipWeapons) = 1.50f;
  edtrace::SetNativeMotionCategoryScales(ncfg);

  float eng_buf[8] = {0.8f, 0.4f, 0.0f, 0.0f, 0.6f, 0.2f, 0.0f, 0.0f};
  Check(edtrace::ScaleNativeMotionBuffer(eng_buf, 2, 4, 2, 60810340u, 1), "engine buffer scaled");
  Check(Near(eng_buf[0], 0.4f) && Near(eng_buf[4], 0.3f), "engine buffer halved by category scale");

  float dock_buf[4] = {0.9f, 0.5f, 0.7f, 0.3f};
  Check(edtrace::ScaleNativeMotionBuffer(dock_buf, 2, 2, 2, 551598453u, 1), "docking buffer muted");
  Check(Near(dock_buf[0], 0.0f) && Near(dock_buf[2], 0.0f), "docking category 0 silences buffer");

  // 2) Weapon voice combines Native.Categories.ShipWeapons x HullSizeScaling, and respects HullSizeScaling=0
  edtrace::ShipWeaponHaptics ship;
  ship.SetNativeMotionScaling(true);
  ship.SetActive(true);
  ship.Accept({edtrace::OnFootInputKind::Parameter, std::numeric_limits<std::uint64_t>::max(),
               10, 2581544578u, 0, 0, 1, 85.0f}, true, false);
  const auto hull = edtrace::ShipWeaponHullScale(edtrace::ShipWeaponSize::Small, 85.0f);
  const auto combined = edtrace::NativeMotionEffectiveGain(665334483u, 0);
  Check(Near(combined.low, 1.50f * hull.low) && Near(combined.high, 1.50f * hull.high),
        "native weapon combines ShipWeapons category x hull scaling");

  edtrace::ShipWeaponCategoryScales no_hull{};
  no_hull.hull_size_scaling = false;
  ship.SetScales(no_hull);
  const auto flat = edtrace::NativeMotionEffectiveGain(665334483u, 0);
  Check(Near(flat.low, 1.50f) && Near(flat.high, 1.50f),
        "HullSizeScaling=0 removes hull damping from native weapons while keeping ShipWeapons category");

  ship.SetNativeMotionScaling(false);
  edtrace::ResetNativeMotionCategoryScales();
  edtrace::ResetNativeWeaponMotionHullState();
}

void TestOnFootSpaceSrvAndShieldScales() {
  edtrace::OnFootHaptics h;
  h.SetActive(true);
  // Register player actor (1) and transient shield emitter (2)
  h.Accept({edtrace::OnFootInputKind::Register, 1, 10, 0, 0, 0, 1, 0});
  h.Accept({edtrace::OnFootInputKind::Parameter, 1, 10, edtrace::odyssey::kRtpcAttached, 0, 0, 1, 1.0f});
  h.Accept({edtrace::OnFootInputKind::Parameter, 1, 10, edtrace::odyssey::kRtpcInside, 0, 0, 1, 1.0f});
  h.Accept({edtrace::OnFootInputKind::Parameter, 1, 10, edtrace::odyssey::kRtpcHumanoidLocomotion, 0, 0, 1, 6.0f});
  h.Accept({edtrace::OnFootInputKind::Register, 2, 10, 0, 0, 0, 1, 0});
  h.Accept({edtrace::OnFootInputKind::Register, 3, 10, 0, 0, 0, 1, 0});
  h.Accept({edtrace::OnFootInputKind::Parameter, 3, 10, edtrace::odyssey::kRtpcAttached, 0, 0, 1, 1.0f});
  h.Accept({edtrace::OnFootInputKind::Switch, 3, 10, edtrace::odyssey::kSwFirstPerson, edtrace::odyssey::kSwThird, 0, 1, 0});

  // 1) Footsteps muted while hard landing boosted above 60% via 60% * 150% = 90%
  edtrace::HapticsConfig cfg{};
  cfg.onfoot_enabled = true;
  cfg.onfoot_strength = 0.60f;
  cfg.onfoot_scales.footsteps = 0.0f;
  cfg.onfoot_scales.hard_landings = 1.50f;
  cfg.space_enabled = false;
  cfg.srv_enabled = true;
  cfg.srv_strength = 0.50f;
  cfg.onfoot_scales.scorpion_turret = 1.0f;
  cfg.ship_combat_enabled = true;
  cfg.ship_combat_strength = 0.50f;
  cfg.onfoot_scales.ship_shield_impacts = 1.0f;
  h.SetScales(cfg.EffectiveOnFootScales());

  h.Accept({edtrace::OnFootInputKind::Post, 1, 100, 63371632u, 0, 1, 1, 0});  // Sand sprint footstep
  Check(!edtrace::HapticNonzero(h.Sample(110)), "Footsteps=0 silences sprint footsteps");
  cfg.onfoot_scales.footsteps = 1.0f;
  h.SetScales(cfg.EffectiveOnFootScales());
  h.Accept({edtrace::OnFootInputKind::Post, 1, 150, 63371632u, 0, 1, 1, 0});  // Sand sprint footstep
  Check(edtrace::HapticNonzero(h.Sample(160)), "Footsteps=100 restores sprint footsteps");
  cfg.onfoot_scales.footsteps = 0.0f;
  h.SetScales(cfg.EffectiveOnFootScales());

  h.Accept({edtrace::OnFootInputKind::Post, 1, 200, 1271357006u, 0, 2, 1, 0});  // Hard landing (peak low 0.64)
  const auto hl = h.Sample(220);  // inside plateau (attack 10, plateau 38)
  Check(Near(hl.low, 0.64f * 0.60f * 1.50f, 0.01f), "HardLandings 60% * 150% boosts above 60%");

  // 2) Space disabled -> DSS probe silent even though OnFoot is enabled!
  h.Accept({edtrace::OnFootInputKind::Post, 2, 600, edtrace::odyssey::kEvSaaFireProbe, 0, 3, 1, 0});
  Check(!edtrace::HapticNonzero(h.Sample(610)), "Space Enabled=0 silences DSS even when OnFoot Enabled=1");

  // 3) SRV enabled at 50% -> Scorpion turret plays at 50%
  h.Accept({edtrace::OnFootInputKind::Post, 3, 800, 476288594u, 0, 4, 1, 0});
  const auto scorp = h.Sample(800);
  Check(Near(scorp.right, 0.26f * 0.50f, 0.01f), "SRV Strength=50 scales Scorpion turret independently");

  // 4) ShipShieldImpacts obeys ShipCombat master + HullSizeScaling=0/1
  h.Accept({edtrace::OnFootInputKind::Parameter, std::numeric_limits<std::uint64_t>::max(),
            900, edtrace::odyssey::kRtpcSpaceshipSizeSelf, 0, 0, 1, 90.0f});
  h.Accept({edtrace::OnFootInputKind::Post, 2, 1000, edtrace::odyssey::kEvShipShieldImpactSelf, 0, 5, 1, 0});
  const auto sh_scaled = h.Sample(1005);
  cfg.ship_scales.hull_size_scaling = false;
  h.SetScales(cfg.EffectiveOnFootScales());
  h.Accept({edtrace::OnFootInputKind::Post, 2, 1200, edtrace::odyssey::kEvShipShieldImpactSelf, 0, 6, 1, 0});
  const auto sh_unscaled = h.Sample(1205);
  Check(sh_unscaled.low > sh_scaled.low + 0.02f, "HullSizeScaling=0 removes large-hull damping on ShipShieldImpacts");
  Check(Near(sh_unscaled.low, 0.32f * 0.50f, 0.01f), "ShipShieldImpacts scales by ShipCombat master 50%");

  // 5) New SRV aspect sliders: ScarabTurret, SrvCargoScoop, ScorpionBoarding, RhinoMiningRig & SrvThrusters
  cfg.onfoot_scales.scarab_turret = 1.50f;
  cfg.onfoot_scales.srv_cargo_scoop = 0.0f;
  cfg.onfoot_scales.srv_thrusters = 1.20f;
  cfg.onfoot_scales.scorpion_boarding = 1.50f;
  cfg.onfoot_scales.rhino_mining_rig = 0.50f;
  h.SetScales(cfg.EffectiveOnFootScales());
  h.Accept({edtrace::OnFootInputKind::Post, 3, 1400, edtrace::odyssey::kEvScarabTurretFireLod0, 0, 7, 1, 0});
  const auto scarab = h.Sample(1405);
  Check(Near(scarab.right, 0.30f * 0.50f * 1.50f, 0.01f), "ScarabTurret=150 * SRV 50% = 75%");
  h.Accept({edtrace::OnFootInputKind::Post, 2, 1500, edtrace::odyssey::kEvSrvCargoScoopDeployed, 0, 8, 1, 0});
  Check(!edtrace::HapticNonzero(h.Sample(1625)), "SrvCargoScoop=0 silences SRV cargo scoop");
  h.Accept({edtrace::OnFootInputKind::Post, 2, 1800, edtrace::odyssey::kEvMiningRigSpawned, 0, 9, 1, 0, {}, 4.0f, 0.0f});
  const auto rig = h.Sample(1925);  // heavy ground plop (low 0.56) * 0.50 * 0.50 = 0.14
  Check(Near(rig.low, 0.56f * 0.50f * 0.50f, 0.01f), "RhinoMiningRig=50 * SRV 50% = 25%");
  h.Accept({edtrace::OnFootInputKind::Parameter, 2, 2400, edtrace::odyssey::kRtpcSrvTriggerThruster, 0, 0, 1, 100.0f});
  const auto thr = h.Sample(2415);  // ignition peak low 0.32 * 0.50 * 1.20 = 0.192
  Check(Near(thr.low, 0.32f * 0.50f * 1.20f, 0.012f), "SrvThrusters=120 * SRV 50% = 60%");
  h.Accept({edtrace::OnFootInputKind::Parameter, 2, 2440, edtrace::odyssey::kRtpcSrvTriggerThruster, 0, 0, 1, 0.0f});
  h.Accept({edtrace::OnFootInputKind::Post, 2, 2600, edtrace::odyssey::kEvScorpionWheelsLeftStowStart, 0, 10, 1, 0});
  const auto sb = h.Sample(4450);  // fold-in peak low 0.56 * 0.50 * 1.50 = 0.42
  Check(Near(sb.low, 0.56f * 0.50f * 1.50f, 0.02f), "ScorpionBoarding=150 * SRV 50% = 75%");
  cfg.onfoot_scales.scorpion_boarding = 0.0f;
  h.SetScales(cfg.EffectiveOnFootScales());
  Check(!edtrace::HapticNonzero(h.Sample(4460)), "ScorpionBoarding=0 silences Scorpion boarding");
}

void TestShipWeaponAndScoAspectScales() {
  edtrace::ShipWeaponHaptics ship;
  ship.SetActive(true);
  ship.Accept({edtrace::OnFootInputKind::Register, 10, 10, 0, 0, 0, 1, 0}, true, false);
  ship.Accept({edtrace::OnFootInputKind::Parameter, 10, 10, 1497268741u, 0, 0, 1, 1.0f}, true, false);
  ship.Accept({edtrace::OnFootInputKind::Register, 11, 10, 0, 0, 0, 1, 0}, true, false);
  ship.Accept({edtrace::OnFootInputKind::Parameter, 11, 10, 1497268741u, 0, 0, 1, 1.0f}, true, false);

  edtrace::ShipWeaponCategoryScales scales{};
  scales.master_scale = 0.50f;
  scales.beam_lasers = 0.0f;
  scales.heat_and_caustic_sinks = 1.50f;
  ship.SetScales(scales);

  // Medium Beam start (4166670108) -> muted
  ship.Accept({edtrace::OnFootInputKind::Post, 10, 100, 4166670108u, 0, 1, 1, 0}, true, false);
  Check(!edtrace::HapticNonzero(ship.Sample(120)), "BeamLasers=0 silences beam laser");

  // Heat Sink eject (1839322203u) -> plays at 0.50 * 1.50 = 0.75x
  ship.Accept({edtrace::OnFootInputKind::Post, 11, 200, 1839322203u, 0, 2, 1, 0}, true, false);
  const auto hs = ship.Sample(218);  // peak at attack=18ms (onset high 0.42)
  Check(Near(hs.high, 0.42f * 0.75f, 0.015f), "HeatAndCausticSinks=150 * master 50% = 75%");

  // SCO: EngageJolt=0 silences engage jolt while Turbulence=150 stays active!
  edtrace::ScoHaptics sco;
  sco.SetActive(true);
  edtrace::ScoCategoryScales sco_scales{};
  sco_scales.master_scale = 0.60f;
  sco_scales.engage_jolt = 0.0f;
  sco_scales.turbulence = 1.50f;
  sco_scales.disengage_jolt = 0.50f;
  sco.SetScales(sco_scales);

  sco.Accept({edtrace::OnFootInputKind::Switch, 99, 100, edtrace::odyssey::kSwScoBoost,
              edtrace::odyssey::kSwScoEngage, 0, 1, 0}, true);
  Check(!edtrace::HapticNonzero(sco.Sample(130)), "EngageJolt=0 silences SCO engage jolt");
  sco.Accept({edtrace::OnFootInputKind::Parameter, std::numeric_limits<std::uint64_t>::max(),
              200, edtrace::odyssey::kRtpcScoInterference, 0, 0, 1, 1.0f}, true);
  const auto turb = sco.Sample(250);
  Check(turb.low > 0.16f && turb.left > 0.05f, "Turbulence=150 stays active when EngageJolt=0");

  sco.Accept({edtrace::OnFootInputKind::Switch, 99, 500, edtrace::odyssey::kSwScoBoost,
              edtrace::odyssey::kSwScoDisengage, 0, 1, 0}, true);
  const auto dis = sco.Sample(680);  // 180 ms peak low = 0.42 -> * 0.60 * 0.50 = 0.126
  Check(Near(dis.low, 0.42f * 0.60f * 0.50f, 0.01f), "DisengageJolt=50 * master 60% = 30%");
}

}  // namespace

int main(int argc, char** argv) {
  TestControllerDeviceIds();
  TestForceFeedbackConfig();
  TestProxyChainConfig();
  TestComfortConfig();
  TestMissingAndLegacyDefaults();
  TestFullParsingEdgeCasesAndBoms();
  if (argc > 1 && argv[1] && argv[1][0]) TestShippedTemplateFile(argv[1]);
  TestNativeCategoriesAndBufferScaling();
  TestOnFootSpaceSrvAndShieldScales();
  TestShipWeaponAndScoAspectScales();
  if (g_failures) {
    std::fprintf(stderr, "FAIL %d haptics_config checks\n", g_failures);
    return 1;
  }
  std::printf("PASS haptics_config\n");
  return 0;
}
