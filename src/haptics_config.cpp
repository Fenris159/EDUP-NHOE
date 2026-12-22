#include "edtrace/haptics_config.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace edtrace {
namespace {

struct NativeCategoryEntry {
  std::uint32_t sound_id;
  NativeMotionCategory category;
};

// Statically verified partition of all 214 bank-attributed native Frontier
// Motion195 SoundIDs across 9 gameplay categories (sorted ascending for binary
// search). Remaining shared-only SoundIDs fall back to NativeMotionCategory::Other.
constexpr std::array<NativeCategoryEntry, 214> kNativeMotionCategories{{
    {3425088u, NativeMotionCategory::ShipEnginesAndModules}, {4173161u, NativeMotionCategory::ShipEnginesAndModules}, {5062203u, NativeMotionCategory::ShipEnginesAndModules}, {6069332u, NativeMotionCategory::DockingAndStations},
    {11456299u, NativeMotionCategory::ShipEnginesAndModules}, {15548333u, NativeMotionCategory::ShipImpacts}, {21507359u, NativeMotionCategory::ThargoidAndEnvironment}, {26212280u, NativeMotionCategory::DockingAndStations},
    {27840318u, NativeMotionCategory::FsdAndSupercruise}, {32349077u, NativeMotionCategory::ThargoidAndEnvironment}, {32643089u, NativeMotionCategory::ThargoidAndEnvironment}, {42053122u, NativeMotionCategory::Srv},
    {51649308u, NativeMotionCategory::ThargoidAndEnvironment}, {54978780u, NativeMotionCategory::DockingAndStations}, {56672564u, NativeMotionCategory::ShipEnginesAndModules}, {60810340u, NativeMotionCategory::ShipEnginesAndModules},
    {63459812u, NativeMotionCategory::Explosions}, {64314879u, NativeMotionCategory::ThargoidAndEnvironment}, {71449824u, NativeMotionCategory::ShipEnginesAndModules}, {71501747u, NativeMotionCategory::ThargoidAndEnvironment},
    {79406934u, NativeMotionCategory::ShipWeapons}, {82024257u, NativeMotionCategory::DockingAndStations}, {82927808u, NativeMotionCategory::ShipEnginesAndModules}, {86602949u, NativeMotionCategory::FsdAndSupercruise},
    {90912609u, NativeMotionCategory::DockingAndStations}, {97086610u, NativeMotionCategory::TransitionsAndUI}, {97129950u, NativeMotionCategory::ShipEnginesAndModules}, {119884798u, NativeMotionCategory::DockingAndStations},
    {123620126u, NativeMotionCategory::ThargoidAndEnvironment}, {128642631u, NativeMotionCategory::Srv}, {131727775u, NativeMotionCategory::Srv}, {136145227u, NativeMotionCategory::DockingAndStations},
    {137621748u, NativeMotionCategory::Srv}, {141084141u, NativeMotionCategory::DockingAndStations}, {145170506u, NativeMotionCategory::ShipWeapons}, {157802813u, NativeMotionCategory::DockingAndStations},
    {164254268u, NativeMotionCategory::FsdAndSupercruise}, {168119642u, NativeMotionCategory::FsdAndSupercruise}, {170319243u, NativeMotionCategory::ThargoidAndEnvironment}, {173149469u, NativeMotionCategory::ShipEnginesAndModules},
    {180796062u, NativeMotionCategory::DockingAndStations}, {182063117u, NativeMotionCategory::DockingAndStations}, {182352019u, NativeMotionCategory::Explosions}, {187999707u, NativeMotionCategory::ShipEnginesAndModules},
    {188469293u, NativeMotionCategory::ShipWeapons}, {192245096u, NativeMotionCategory::ShipImpacts}, {194386481u, NativeMotionCategory::TransitionsAndUI}, {196214670u, NativeMotionCategory::ShipEnginesAndModules},
    {204259877u, NativeMotionCategory::ThargoidAndEnvironment}, {206254796u, NativeMotionCategory::ThargoidAndEnvironment}, {227025062u, NativeMotionCategory::ThargoidAndEnvironment}, {233105847u, NativeMotionCategory::Srv},
    {233203031u, NativeMotionCategory::ShipEnginesAndModules}, {244522901u, NativeMotionCategory::ThargoidAndEnvironment}, {249057626u, NativeMotionCategory::FsdAndSupercruise}, {252276625u, NativeMotionCategory::ShipEnginesAndModules},
    {254925213u, NativeMotionCategory::DockingAndStations}, {258386128u, NativeMotionCategory::TransitionsAndUI}, {265834928u, NativeMotionCategory::ShipImpacts}, {270767332u, NativeMotionCategory::ShipImpacts},
    {278422917u, NativeMotionCategory::Srv}, {286333155u, NativeMotionCategory::DockingAndStations}, {299619112u, NativeMotionCategory::DockingAndStations}, {306734221u, NativeMotionCategory::Srv},
    {308898864u, NativeMotionCategory::Srv}, {326559482u, NativeMotionCategory::ThargoidAndEnvironment}, {330154593u, NativeMotionCategory::DockingAndStations}, {339139831u, NativeMotionCategory::DockingAndStations},
    {344784866u, NativeMotionCategory::Srv}, {368972499u, NativeMotionCategory::DockingAndStations}, {374970808u, NativeMotionCategory::DockingAndStations}, {375562314u, NativeMotionCategory::ThargoidAndEnvironment},
    {378110737u, NativeMotionCategory::ShipEnginesAndModules}, {379911245u, NativeMotionCategory::DockingAndStations}, {382761161u, NativeMotionCategory::Explosions}, {384611961u, NativeMotionCategory::Srv},
    {401245079u, NativeMotionCategory::Srv}, {402553943u, NativeMotionCategory::ShipEnginesAndModules}, {403698315u, NativeMotionCategory::ShipEnginesAndModules}, {404287781u, NativeMotionCategory::ShipEnginesAndModules},
    {404617824u, NativeMotionCategory::DockingAndStations}, {405916301u, NativeMotionCategory::FsdAndSupercruise}, {411506506u, NativeMotionCategory::Srv}, {414248664u, NativeMotionCategory::DockingAndStations},
    {415992371u, NativeMotionCategory::DockingAndStations}, {418190018u, NativeMotionCategory::ThargoidAndEnvironment}, {420244414u, NativeMotionCategory::ThargoidAndEnvironment}, {420817721u, NativeMotionCategory::ThargoidAndEnvironment},
    {426995427u, NativeMotionCategory::ShipImpacts}, {435864621u, NativeMotionCategory::DockingAndStations}, {438114904u, NativeMotionCategory::ShipEnginesAndModules}, {458403995u, NativeMotionCategory::DockingAndStations},
    {472938264u, NativeMotionCategory::Srv}, {473660302u, NativeMotionCategory::DockingAndStations}, {473798009u, NativeMotionCategory::ThargoidAndEnvironment}, {478680721u, NativeMotionCategory::ShipImpacts},
    {488680258u, NativeMotionCategory::ShipEnginesAndModules}, {491096459u, NativeMotionCategory::DockingAndStations}, {492031167u, NativeMotionCategory::DockingAndStations}, {499842845u, NativeMotionCategory::ShipEnginesAndModules},
    {499966506u, NativeMotionCategory::DockingAndStations}, {507337033u, NativeMotionCategory::ThargoidAndEnvironment}, {509887258u, NativeMotionCategory::TransitionsAndUI}, {512563849u, NativeMotionCategory::DockingAndStations},
    {516671329u, NativeMotionCategory::DockingAndStations}, {516691209u, NativeMotionCategory::Srv}, {520263555u, NativeMotionCategory::DockingAndStations}, {533395630u, NativeMotionCategory::ShipWeapons},
    {539656707u, NativeMotionCategory::ThargoidAndEnvironment}, {546263177u, NativeMotionCategory::ShipEnginesAndModules}, {551598453u, NativeMotionCategory::DockingAndStations}, {553086230u, NativeMotionCategory::DockingAndStations},
    {553243862u, NativeMotionCategory::ShipImpacts}, {556505350u, NativeMotionCategory::ShipEnginesAndModules}, {558666123u, NativeMotionCategory::ShipEnginesAndModules}, {574187042u, NativeMotionCategory::TransitionsAndUI},
    {577328945u, NativeMotionCategory::DockingAndStations}, {578474653u, NativeMotionCategory::DockingAndStations}, {579882607u, NativeMotionCategory::DockingAndStations}, {580022560u, NativeMotionCategory::DockingAndStations},
    {581494226u, NativeMotionCategory::ShipEnginesAndModules}, {590755215u, NativeMotionCategory::Srv}, {591148932u, NativeMotionCategory::ShipImpacts}, {596065715u, NativeMotionCategory::ShipEnginesAndModules},
    {603993900u, NativeMotionCategory::ShipEnginesAndModules}, {604595772u, NativeMotionCategory::Srv}, {607954212u, NativeMotionCategory::ThargoidAndEnvironment}, {614129155u, NativeMotionCategory::DockingAndStations},
    {614190459u, NativeMotionCategory::Srv}, {629223469u, NativeMotionCategory::Srv}, {630039697u, NativeMotionCategory::DockingAndStations}, {651605969u, NativeMotionCategory::FsdAndSupercruise},
    {660553154u, NativeMotionCategory::Srv}, {665334483u, NativeMotionCategory::ShipWeapons}, {665447107u, NativeMotionCategory::ThargoidAndEnvironment}, {666160768u, NativeMotionCategory::ThargoidAndEnvironment},
    {669814469u, NativeMotionCategory::DockingAndStations}, {672024054u, NativeMotionCategory::ShipEnginesAndModules}, {672077903u, NativeMotionCategory::ThargoidAndEnvironment}, {677601954u, NativeMotionCategory::DockingAndStations},
    {689694108u, NativeMotionCategory::ShipEnginesAndModules}, {690204590u, NativeMotionCategory::ThargoidAndEnvironment}, {691099191u, NativeMotionCategory::ShipEnginesAndModules}, {700670546u, NativeMotionCategory::Srv},
    {701409697u, NativeMotionCategory::DockingAndStations}, {710270306u, NativeMotionCategory::Srv}, {718188759u, NativeMotionCategory::DockingAndStations}, {721868256u, NativeMotionCategory::ShipEnginesAndModules},
    {725528370u, NativeMotionCategory::FsdAndSupercruise}, {733615798u, NativeMotionCategory::ShipEnginesAndModules}, {734432170u, NativeMotionCategory::Srv}, {735307952u, NativeMotionCategory::ShipEnginesAndModules},
    {735968555u, NativeMotionCategory::DockingAndStations}, {736463990u, NativeMotionCategory::FsdAndSupercruise}, {739998741u, NativeMotionCategory::ShipEnginesAndModules}, {741710924u, NativeMotionCategory::ShipEnginesAndModules},
    {742925220u, NativeMotionCategory::DockingAndStations}, {743280658u, NativeMotionCategory::ShipImpacts}, {746553793u, NativeMotionCategory::Srv}, {746558265u, NativeMotionCategory::ThargoidAndEnvironment},
    {746786018u, NativeMotionCategory::FsdAndSupercruise}, {763934863u, NativeMotionCategory::DockingAndStations}, {770052991u, NativeMotionCategory::Explosions}, {771613247u, NativeMotionCategory::ShipEnginesAndModules},
    {786260738u, NativeMotionCategory::ShipEnginesAndModules}, {792741682u, NativeMotionCategory::Srv}, {806171194u, NativeMotionCategory::DockingAndStations}, {824511860u, NativeMotionCategory::DockingAndStations},
    {824869730u, NativeMotionCategory::DockingAndStations}, {833292933u, NativeMotionCategory::Explosions}, {836002623u, NativeMotionCategory::ShipImpacts}, {842017572u, NativeMotionCategory::DockingAndStations},
    {844354325u, NativeMotionCategory::ShipEnginesAndModules}, {852672467u, NativeMotionCategory::FsdAndSupercruise}, {857804454u, NativeMotionCategory::DockingAndStations}, {858283208u, NativeMotionCategory::DockingAndStations},
    {860079277u, NativeMotionCategory::Srv}, {860735002u, NativeMotionCategory::Srv}, {869039904u, NativeMotionCategory::ShipImpacts}, {870205113u, NativeMotionCategory::ThargoidAndEnvironment},
    {878070447u, NativeMotionCategory::Srv}, {883895446u, NativeMotionCategory::ThargoidAndEnvironment}, {886794084u, NativeMotionCategory::ShipImpacts}, {887430814u, NativeMotionCategory::DockingAndStations},
    {892441618u, NativeMotionCategory::ShipEnginesAndModules}, {893195984u, NativeMotionCategory::DockingAndStations}, {909383135u, NativeMotionCategory::ThargoidAndEnvironment}, {914498694u, NativeMotionCategory::Srv},
    {914616105u, NativeMotionCategory::DockingAndStations}, {918082550u, NativeMotionCategory::ThargoidAndEnvironment}, {929785024u, NativeMotionCategory::Srv}, {930164147u, NativeMotionCategory::Srv},
    {942997056u, NativeMotionCategory::ShipImpacts}, {955617653u, NativeMotionCategory::DockingAndStations}, {959153783u, NativeMotionCategory::ThargoidAndEnvironment}, {961804955u, NativeMotionCategory::ShipWeapons},
    {965932118u, NativeMotionCategory::DockingAndStations}, {969253487u, NativeMotionCategory::FsdAndSupercruise}, {975730134u, NativeMotionCategory::ThargoidAndEnvironment}, {998479928u, NativeMotionCategory::DockingAndStations},
    {1027289677u, NativeMotionCategory::ShipEnginesAndModules}, {1029655199u, NativeMotionCategory::Srv}, {1033564318u, NativeMotionCategory::DockingAndStations}, {1035875107u, NativeMotionCategory::Srv},
    {1042484033u, NativeMotionCategory::ShipEnginesAndModules}, {1042650795u, NativeMotionCategory::ShipImpacts}, {1045017728u, NativeMotionCategory::ShipEnginesAndModules}, {1049883123u, NativeMotionCategory::ShipEnginesAndModules},
    {1050521581u, NativeMotionCategory::ThargoidAndEnvironment}, {1054161041u, NativeMotionCategory::Srv}, {1064061319u, NativeMotionCategory::ShipEnginesAndModules}, {1068398848u, NativeMotionCategory::DockingAndStations},
    {1071234404u, NativeMotionCategory::DockingAndStations}, {1072199030u, NativeMotionCategory::ThargoidAndEnvironment},
}};

constexpr bool NativeTableSorted() noexcept {
  for (std::size_t i = 1; i < kNativeMotionCategories.size(); ++i) {
    if (kNativeMotionCategories[i - 1].sound_id >= kNativeMotionCategories[i].sound_id) return false;
  }
  return true;
}
static_assert(NativeTableSorted(), "kNativeMotionCategories must be strictly ascending");

std::array<std::atomic<float>, static_cast<std::size_t>(NativeMotionCategory::Count)> g_native_category_scales{{
    1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}};

char AsciiLower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
  }
  return true;
}

std::string_view Trim(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
    text.remove_suffix(1);
  return text;
}

std::string_view StripInlineComment(std::string_view text) noexcept {
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == ';' || text[i] == '#') return Trim(text.substr(0, i));
  }
  return Trim(text);
}

bool ParseInt(std::string_view text, long& out) noexcept {
  text = Trim(text);
  if (text.empty()) return false;
  bool negative = false;
  std::size_t index = 0;
  if (text[0] == '-' || text[0] == '+') {
    negative = text[0] == '-';
    index = 1;
    if (index == text.size()) return false;
  }
  long value = 0;
  for (; index < text.size(); ++index) {
    const char c = text[index];
    if (c < '0' || c > '9') return false;
    if (value < 1000000L) value = value * 10L + (c - '0');
  }
  out = negative ? -value : value;
  return true;
}

bool ParsePercent(std::string_view text, long max_percent, float& out) noexcept {
  long parsed = 0;
  if (!ParseInt(text, parsed)) return false;
  if (parsed < 0) parsed = 0;
  if (parsed > max_percent) parsed = max_percent;
  out = static_cast<float>(parsed) / 100.0f;
  return true;
}

bool ParseBool(std::string_view text, bool& out) noexcept {
  text = Trim(text);
  if (text.empty()) return false;
  if (EqualsIgnoreCase(text, "1") || EqualsIgnoreCase(text, "true") ||
      EqualsIgnoreCase(text, "yes") || EqualsIgnoreCase(text, "on")) {
    out = true;
    return true;
  }
  if (EqualsIgnoreCase(text, "0") || EqualsIgnoreCase(text, "false") ||
      EqualsIgnoreCase(text, "no") || EqualsIgnoreCase(text, "off")) {
    out = false;
    return true;
  }
  return false;
}

bool ParseTriggerHandedness(std::string_view text, TriggerHandedness& out) noexcept {
  text = Trim(text);
  if (text.empty()) return false;
  if (EqualsIgnoreCase(text, "auto")) {
    out = TriggerHandedness::Auto;
    return true;
  }
  if (EqualsIgnoreCase(text, "right") || EqualsIgnoreCase(text, "default")) {
    out = TriggerHandedness::Right;
    return true;
  }
  if (EqualsIgnoreCase(text, "left") || EqualsIgnoreCase(text, "swapped")) {
    out = TriggerHandedness::Left;
    return true;
  }
  return false;
}

void ApplyKeyValue(std::string_view section, std::string_view key, std::string_view value,
                   HapticsConfig& config, bool& space_enabled_set, bool& space_strength_set,
                   bool& srv_enabled_set, bool& srv_strength_set) noexcept {
  if (EqualsIgnoreCase(section, "Native")) {
    if (EqualsIgnoreCase(key, "Strength")) ParsePercent(value, 200, config.native.strength);
    else if (EqualsIgnoreCase(key, "MainMotors")) ParsePercent(value, 200, config.native.main_motors);
    else if (EqualsIgnoreCase(key, "TriggerMotors")) ParsePercent(value, 200, config.native.trigger_motors);
    return;
  }
  if (EqualsIgnoreCase(section, "Native.Categories")) {
    if (EqualsIgnoreCase(key, "ShipWeapons")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::ShipWeapons));
    else if (EqualsIgnoreCase(key, "ShipImpacts")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::ShipImpacts));
    else if (EqualsIgnoreCase(key, "ShipEnginesAndModules")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::ShipEnginesAndModules));
    else if (EqualsIgnoreCase(key, "FsdAndSupercruise")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::FsdAndSupercruise));
    else if (EqualsIgnoreCase(key, "DockingAndStations")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::DockingAndStations));
    else if (EqualsIgnoreCase(key, "Srv")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::Srv));
    else if (EqualsIgnoreCase(key, "Explosions")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::Explosions));
    else if (EqualsIgnoreCase(key, "ThargoidAndEnvironment")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::ThargoidAndEnvironment));
    else if (EqualsIgnoreCase(key, "TransitionsAndUI")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::TransitionsAndUI));
    else if (EqualsIgnoreCase(key, "Other")) ParsePercent(value, 200, config.native.Category(NativeMotionCategory::Other));
    return;
  }
  if (EqualsIgnoreCase(section, "Comfort")) {
    if (EqualsIgnoreCase(key, "Enabled")) ParseBool(value, config.comfort.enabled);
    else if (EqualsIgnoreCase(key, "PeakCeiling")) ParsePercent(value, 100, config.comfort.peak_ceiling);
    else if (EqualsIgnoreCase(key, "ApplyToNative")) ParseBool(value, config.comfort.apply_to_native);
    else if (EqualsIgnoreCase(key, "SustainTaper")) ParseBool(value, config.comfort.sustain_taper);
    else if (EqualsIgnoreCase(key, "SustainGripCeiling")) ParsePercent(value, 100, config.comfort.sustain_grip_ceiling);
    else if (EqualsIgnoreCase(key, "SustainTriggerCeiling")) ParsePercent(value, 100, config.comfort.sustain_trigger_ceiling);
    else if (EqualsIgnoreCase(key, "MuteMenuCameras")) ParseBool(value, config.comfort.mute_menu_cameras);
    else if (EqualsIgnoreCase(key, "TriggerHandedness")) ParseTriggerHandedness(value, config.trigger_handedness);
    return;
  }
  if (EqualsIgnoreCase(section, "OnFoot")) {
    if (EqualsIgnoreCase(key, "Enabled")) ParseBool(value, config.onfoot_enabled);
    else if (EqualsIgnoreCase(key, "Strength")) ParsePercent(value, 100, config.onfoot_strength);
    return;
  }
  if (EqualsIgnoreCase(section, "OnFoot.Movement")) {
    if (EqualsIgnoreCase(key, "Footsteps")) ParsePercent(value, 200, config.onfoot_scales.footsteps);
    else if (EqualsIgnoreCase(key, "JumpTakeoff")) ParsePercent(value, 200, config.onfoot_scales.jump_takeoff);
    else if (EqualsIgnoreCase(key, "Landings")) ParsePercent(value, 200, config.onfoot_scales.landings);
    else if (EqualsIgnoreCase(key, "HardLandings")) ParsePercent(value, 200, config.onfoot_scales.hard_landings);
    else if (EqualsIgnoreCase(key, "CrouchAndFlora")) ParsePercent(value, 200, config.onfoot_scales.crouch_and_flora);
    else if (EqualsIgnoreCase(key, "Jetpack")) ParsePercent(value, 200, config.onfoot_scales.jetpack);
    else if (EqualsIgnoreCase(key, "Turbolift")) ParsePercent(value, 200, config.onfoot_scales.turbolift);
    return;
  }
  if (EqualsIgnoreCase(section, "OnFoot.Combat")) {
    if (EqualsIgnoreCase(key, "Weapons")) ParsePercent(value, 200, config.onfoot_scales.weapons);
    else if (EqualsIgnoreCase(key, "WeaponHandling")) ParsePercent(value, 200, config.onfoot_scales.weapon_handling);
    else if (EqualsIgnoreCase(key, "Melee")) ParsePercent(value, 200, config.onfoot_scales.melee);
    else if (EqualsIgnoreCase(key, "Grenades")) ParsePercent(value, 200, config.onfoot_scales.grenades);
    else if (EqualsIgnoreCase(key, "NearbyExplosions")) ParsePercent(value, 200, config.onfoot_scales.nearby_explosions);
    else if (EqualsIgnoreCase(key, "BulletWhizzbys")) ParsePercent(value, 200, config.onfoot_scales.bullet_whizzbys);
    else if (EqualsIgnoreCase(key, "IncomingDamage")) ParsePercent(value, 200, config.onfoot_scales.incoming_damage);
    else if (EqualsIgnoreCase(key, "SuitShields")) ParsePercent(value, 200, config.onfoot_scales.suit_shields);
    else if (EqualsIgnoreCase(key, "HitConfirmations")) ParsePercent(value, 200, config.onfoot_scales.hit_confirmations);
    return;
  }
  if (EqualsIgnoreCase(section, "OnFoot.Tools")) {
    if (EqualsIgnoreCase(key, "ArcCutter")) ParsePercent(value, 200, config.onfoot_scales.arc_cutter);
    else if (EqualsIgnoreCase(key, "EnergyLink")) ParsePercent(value, 200, config.onfoot_scales.energy_link);
    else if (EqualsIgnoreCase(key, "ProfileAnalyser")) ParsePercent(value, 200, config.onfoot_scales.profile_analyser);
    else if (EqualsIgnoreCase(key, "GeneticSampler")) ParsePercent(value, 200, config.onfoot_scales.genetic_sampler);
    else if (EqualsIgnoreCase(key, "EBreach")) ParsePercent(value, 200, config.onfoot_scales.ebreach);
    return;
  }
  if (EqualsIgnoreCase(section, "OnFoot.SuitAndWorld")) {
    if (EqualsIgnoreCase(key, "VitalsAndHeartbeat")) ParsePercent(value, 200, config.onfoot_scales.vitals_and_heartbeat);
    else if (EqualsIgnoreCase(key, "VisorAndAirlock")) ParsePercent(value, 200, config.onfoot_scales.visor_and_airlock);
    else if (EqualsIgnoreCase(key, "PickupsAndUI")) ParsePercent(value, 200, config.onfoot_scales.pickups_and_ui);
    else if (EqualsIgnoreCase(key, "ConflictZones")) ParsePercent(value, 200, config.onfoot_scales.conflict_zones);
    return;
  }
  if (EqualsIgnoreCase(section, "ShipCombat")) {
    if (EqualsIgnoreCase(key, "Enabled")) ParseBool(value, config.ship_combat_enabled);
    else if (EqualsIgnoreCase(key, "Strength")) ParsePercent(value, 100, config.ship_combat_strength);
    return;
  }
  if (EqualsIgnoreCase(section, "ShipCombat.Weapons")) {
    if (EqualsIgnoreCase(key, "HullSizeScaling")) ParseBool(value, config.ship_scales.hull_size_scaling);
    else if (EqualsIgnoreCase(key, "TriggerStrength")) ParsePercent(value, 300, config.ship_scales.trigger_strength);
    else if (EqualsIgnoreCase(key, "BeamLasers")) ParsePercent(value, 200, config.ship_scales.beam_lasers);
    else if (EqualsIgnoreCase(key, "PulseAndBurstLasers")) ParsePercent(value, 200, config.ship_scales.pulse_and_burst_lasers);
    else if (EqualsIgnoreCase(key, "Multicannons")) ParsePercent(value, 200, config.ship_scales.multicannons);
    else if (EqualsIgnoreCase(key, "PlasmaAndRepeaters")) ParsePercent(value, 200, config.ship_scales.plasma_and_repeaters);
    else if (EqualsIgnoreCase(key, "FragmentAndFlak")) ParsePercent(value, 200, config.ship_scales.fragment_and_flak);
    else if (EqualsIgnoreCase(key, "MissilesTorpedoesMines")) ParsePercent(value, 200, config.ship_scales.missiles_torpedoes_mines);
    else if (EqualsIgnoreCase(key, "MiningTools")) ParsePercent(value, 200, config.ship_scales.mining_tools);
    return;
  }
  if (EqualsIgnoreCase(section, "ShipCombat.DefensesAndUtilities")) {
    if (EqualsIgnoreCase(key, "ShieldImpacts")) ParsePercent(value, 200, config.onfoot_scales.ship_shield_impacts);
    else if (EqualsIgnoreCase(key, "HeatAndCausticSinks")) ParsePercent(value, 200, config.ship_scales.heat_and_caustic_sinks);
    else if (EqualsIgnoreCase(key, "ChaffAndPointDefence")) ParsePercent(value, 200, config.ship_scales.chaff_and_point_defence);
    else if (EqualsIgnoreCase(key, "EcmAndNeutraliser")) ParsePercent(value, 200, config.ship_scales.ecm_and_neutraliser);
    return;
  }
  if (EqualsIgnoreCase(section, "SCO")) {
    if (EqualsIgnoreCase(key, "Enabled")) ParseBool(value, config.sco_enabled);
    else if (EqualsIgnoreCase(key, "Strength")) ParsePercent(value, 100, config.sco_strength);
    else if (EqualsIgnoreCase(key, "EngageJolt")) ParsePercent(value, 200, config.sco_scales.engage_jolt);
    else if (EqualsIgnoreCase(key, "Turbulence")) ParsePercent(value, 200, config.sco_scales.turbulence);
    else if (EqualsIgnoreCase(key, "DisengageJolt")) ParsePercent(value, 200, config.sco_scales.disengage_jolt);
    return;
  }
  if (EqualsIgnoreCase(section, "Space")) {
    if (EqualsIgnoreCase(key, "Enabled")) { if (ParseBool(value, config.space_enabled)) space_enabled_set = true; }
    else if (EqualsIgnoreCase(key, "Strength")) { if (ParsePercent(value, 100, config.space_strength)) space_strength_set = true; }
    else if (EqualsIgnoreCase(key, "FuelScooping")) ParsePercent(value, 200, config.onfoot_scales.fuel_scooping);
    else if (EqualsIgnoreCase(key, "FsdSupercharge")) ParsePercent(value, 200, config.onfoot_scales.fsd_supercharge);
    else if (EqualsIgnoreCase(key, "FlightDynamics")) ParsePercent(value, 200, config.onfoot_scales.flight_dynamics);
    else if (EqualsIgnoreCase(key, "SurfaceScannerDSS")) ParsePercent(value, 200, config.onfoot_scales.surface_scanner_dss);
    else if (EqualsIgnoreCase(key, "SystemScannerFSS")) ParsePercent(value, 200, config.onfoot_scales.system_scanner_fss);
    else if (EqualsIgnoreCase(key, "CompositionScanner")) ParsePercent(value, 200, config.onfoot_scales.composition_scanner);
    else if (EqualsIgnoreCase(key, "ManifestScanner")) ParsePercent(value, 200, config.onfoot_scales.manifest_scanner);
    else if (EqualsIgnoreCase(key, "Limpets")) ParsePercent(value, 200, config.onfoot_scales.limpets);
    else if (EqualsIgnoreCase(key, "HatchBreakerAlarm")) ParsePercent(value, 200, config.onfoot_scales.hatch_breaker_alarm);
    else if (EqualsIgnoreCase(key, "Interdiction")) ParsePercent(value, 200, config.onfoot_scales.interdiction);
    else if (EqualsIgnoreCase(key, "CausticAndThargoid")) ParsePercent(value, 200, config.onfoot_scales.caustic_and_thargoid);
    else if (EqualsIgnoreCase(key, "EscapePod")) ParsePercent(value, 200, config.onfoot_scales.escape_pod);
    return;
  }
  if (EqualsIgnoreCase(section, "SRV")) {
    if (EqualsIgnoreCase(key, "Enabled")) { if (ParseBool(value, config.srv_enabled)) srv_enabled_set = true; }
    else if (EqualsIgnoreCase(key, "Strength")) { if (ParsePercent(value, 100, config.srv_strength)) srv_strength_set = true; }
    else if (EqualsIgnoreCase(key, "ScarabTurret")) ParsePercent(value, 200, config.onfoot_scales.scarab_turret);
    else if (EqualsIgnoreCase(key, "ScorpionTurret")) ParsePercent(value, 200, config.onfoot_scales.scorpion_turret);
    else if (EqualsIgnoreCase(key, "ScorpionMissile")) ParsePercent(value, 200, config.onfoot_scales.scorpion_missile);
    else if (EqualsIgnoreCase(key, "SrvThrusters")) ParsePercent(value, 200, config.onfoot_scales.srv_thrusters);
    else if (EqualsIgnoreCase(key, "SrvCargoScoop")) ParsePercent(value, 200, config.onfoot_scales.srv_cargo_scoop);
    else if (EqualsIgnoreCase(key, "SrvShields")) ParsePercent(value, 200, config.onfoot_scales.srv_shields);
    else if (EqualsIgnoreCase(key, "ScorpionBoarding")) ParsePercent(value, 200, config.onfoot_scales.scorpion_boarding);
    else if (EqualsIgnoreCase(key, "RhinoMiningRig")) ParsePercent(value, 200, config.onfoot_scales.rhino_mining_rig);
    return;
  }
  if (EqualsIgnoreCase(section, "Seat") && EqualsIgnoreCase(key, "Profile")) {
    if (value.size() <= 16384) {
      try { config.seat_profile = value; } catch (...) {}
    }
    return;
  }
  if (EqualsIgnoreCase(section, "Controller")) {
    if (EqualsIgnoreCase(key, "Output") && !value.empty()) {
      const std::size_t n = std::min(value.size(), config.controller_output.size() - 1);
      for (std::size_t i = 0; i < n; ++i) config.controller_output[i] = AsciiLower(value[i]);
      config.controller_output[n] = '\0';
    }
    if (EqualsIgnoreCase(key, "DeviceId")) {
      config.controller_device.fill('\0');
      // Keep an invalid explicit value distinct from Auto so it cannot rumble another pad.
      const bool multi = config.routes.Parse(value) ||
                         (IsLinuxControllerId(value) && FlightStickForId(value) && config.routes.Add(value));
      if (!multi) config.routes.count = 0;
      const auto id = multi ? std::string_view("multi") :
                      IsControllerId(value) ? value : std::string_view("invalid");
      std::transform(id.begin(), id.end(), config.controller_device.begin(), ControllerLower);
    }
    return;
  }
  for (std::size_t i = 0; i < config.sticks.size(); ++i) {
    const auto& model = kFlightStickModels[i];
    if (!EqualsIgnoreCase(section, model.section)) continue;
    auto& profile = config.sticks[i];
    const bool throttle = model.winwing() && !model.single();
    if (EqualsIgnoreCase(key, "Enabled")) ParseBool(value, profile.enabled);
    else if (EqualsIgnoreCase(key, throttle ? "LowToLeft" : "LowToBase")) ParsePercent(value, 100, profile.base.weights.low);
    else if (EqualsIgnoreCase(key, throttle ? "HighToLeft" : "HighToBase")) ParsePercent(value, 100, profile.base.weights.high);
    else if (EqualsIgnoreCase(key, throttle ? "LeftTriggerToLeft" : "LeftTriggerToBase")) ParsePercent(value, 100, profile.base.weights.left);
    else if (EqualsIgnoreCase(key, throttle ? "RightTriggerToLeft" : "RightTriggerToBase")) ParsePercent(value, 100, profile.base.weights.right);
    else if (EqualsIgnoreCase(key, throttle ? "LowToRight" : "LowToGrip")) ParsePercent(value, 100, profile.grip.weights.low);
    else if (EqualsIgnoreCase(key, throttle ? "HighToRight" : "HighToGrip")) ParsePercent(value, 100, profile.grip.weights.high);
    else if (EqualsIgnoreCase(key, throttle ? "LeftTriggerToRight" : "LeftTriggerToGrip")) ParsePercent(value, 100, profile.grip.weights.left);
    else if (EqualsIgnoreCase(key, throttle ? "RightTriggerToRight" : "RightTriggerToGrip")) ParsePercent(value, 100, profile.grip.weights.right);
    else {
      const bool first = EqualsIgnoreCase(key.substr(0, 4), throttle ? "Left" : "Base");
      const unsigned prefix = throttle && !first ? 5 : 4;
      if (!first && !EqualsIgnoreCase(key.substr(0, prefix), throttle ? "Right" : "Grip")) return;
      auto& motor = first ? profile.base : profile.grip;
      key.remove_prefix(prefix);
      if (EqualsIgnoreCase(key, "Gain")) ParsePercent(value, 200, motor.gain);
      else if (EqualsIgnoreCase(key, "Minimum")) ParsePercent(value, 100, motor.minimum);
      else if (EqualsIgnoreCase(key, "Maximum")) ParsePercent(value, 100, motor.maximum);
      else if (EqualsIgnoreCase(key, "SmoothingMs")) {
        long ms = 0;
        if (ParseInt(value, ms)) motor.smoothing_ms = static_cast<float>(std::clamp(ms, 0L, 500L));
      }
    }
    return;
  }
  for (auto& base : config.ffb.bases) {
    if (!EqualsIgnoreCase(section, base.section)) continue;
    long hz = 0;
    if (EqualsIgnoreCase(key, "StrengthLimit")) ParsePercent(value, 100, base.limit);
    else if (EqualsIgnoreCase(key, "LowFrequencyHz") && ParseInt(value, hz))
      base.low_hz = ClampFfbFrequency(static_cast<float>(hz), kFfbMinLowHz, kFfbMaxLowHz, base.low_hz);
    else if (EqualsIgnoreCase(key, "HighFrequencyHz") && ParseInt(value, hz))
      base.high_hz = ClampFfbFrequency(static_cast<float>(hz), kFfbMinHighHz, kFfbMaxHighHz, base.high_hz);
    return;
  }
  if (EqualsIgnoreCase(section, "ForceFeedback")) {
    if (EqualsIgnoreCase(key, "Strength")) {
      ParsePercent(value, 100, config.ffb.strength);
    } else if (EqualsIgnoreCase(key, "LowFrequencyHz")) {
      long parsed = 0;
      if (ParseInt(value, parsed)) {
        config.ffb.low_hz = ClampFfbFrequency(static_cast<float>(parsed), kFfbMinLowHz, kFfbMaxLowHz, config.ffb.low_hz);
      }
    } else if (EqualsIgnoreCase(key, "HighFrequencyHz")) {
      long parsed = 0;
      if (ParseInt(value, parsed)) {
        config.ffb.high_hz = ClampFfbFrequency(static_cast<float>(parsed), kFfbMinHighHz, kFfbMaxHighHz, config.ffb.high_hz);
      }
    } else if (EqualsIgnoreCase(key, "MirrorDeviceId")) {
      config.ffb_mirror_device.fill('\0');
      if (value.empty() || EqualsIgnoreCase(value, "none") || EqualsIgnoreCase(value, "auto")) {
        constexpr std::string_view none = "none";
        std::copy(none.begin(), none.end(), config.ffb_mirror_device.begin());
      } else {
        const auto id = IsFfbControllerId(value) ? value : std::string_view("invalid");
        std::transform(id.begin(), id.end(), config.ffb_mirror_device.begin(), ControllerLower);
      }
    }
    return;
  }
  if (EqualsIgnoreCase(section, "Proxy")) {
    if (EqualsIgnoreCase(key, "ChainDll")) {
      config.proxy_chain_dll.fill('\0');
      if (value.empty() || EqualsIgnoreCase(value, "none")) {
        constexpr std::string_view none = "none";
        std::copy(none.begin(), none.end(), config.proxy_chain_dll.begin());
      } else {
        NormalizeProxyChainDllPath(value, config.proxy_chain_dll);
      }
    }
    return;
  }
  if (EqualsIgnoreCase(section, "Telemetry")) {
    if (EqualsIgnoreCase(key, "PublishEvents")) {
      ParseBool(value, config.telemetry_publish_events);
    }
  }
}

struct ParseState {
  std::array<char, 64> section_buf{};
  std::size_t section_len = 0;
  bool space_enabled_set = false, space_strength_set = false;
  bool srv_enabled_set = false, srv_strength_set = false;
};

void ProcessLine(std::string_view raw_line, ParseState& state, HapticsConfig& config) noexcept {
  const std::string_view line = Trim(raw_line);
  if (line.empty() || line[0] == ';' || line[0] == '#') return;
  if (line[0] == '[') {
    const std::size_t close = line.find(']');
    if (close != std::string_view::npos) {
      const std::string_view sec = Trim(line.substr(1, close - 1));
      const std::size_t n = std::min(sec.size(), state.section_buf.size());
      for (std::size_t i = 0; i < n; ++i) state.section_buf[i] = sec[i];
      state.section_len = n;
    } else {
      state.section_len = 0;
    }
    return;
  }
  const std::size_t eq = line.find('=');
  if (eq == std::string_view::npos) return;
  const std::string_view key = Trim(line.substr(0, eq));
  const std::string_view value = StripInlineComment(line.substr(eq + 1));
  const std::string_view current_section(state.section_buf.data(), state.section_len);
  if (!current_section.empty() && !key.empty()) {
    ApplyKeyValue(current_section, key, value, config,
                  state.space_enabled_set, state.space_strength_set,
                  state.srv_enabled_set, state.srv_strength_set);
  }
}

void FinalizeParse(const ParseState& state, HapticsConfig& config) noexcept {
  if (!state.space_enabled_set) config.space_enabled = config.onfoot_enabled;
  if (!state.space_strength_set) config.space_strength = config.onfoot_strength;
  if (!state.srv_enabled_set) config.srv_enabled = config.onfoot_enabled;
  if (!state.srv_strength_set) config.srv_strength = config.onfoot_strength;
}

void ParseLines(std::string_view text, HapticsConfig& config) noexcept {
  ParseState state{};
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    ProcessLine(text.substr(pos, end - pos), state, config);
    pos = end < text.size() ? end + 1 : text.size();
  }
  FinalizeParse(state, config);
}

void ParseUtf16LeLines(const char* data, std::size_t length, HapticsConfig& config) noexcept {
  ParseState state{};
  std::string line_buf;
  try {
    line_buf.resize(std::min<std::size_t>(length / 2, 32768));
  } catch (...) {
    FinalizeParse(state, config);
    return;
  }
  std::size_t line_len = 0;
  for (std::size_t i = 2; i + 1 < length; i += 2) {
    const unsigned char lo = static_cast<unsigned char>(data[i]);
    const unsigned char hi = static_cast<unsigned char>(data[i + 1]);
    const char ch = (hi == 0 && lo < 128) ? static_cast<char>(lo) : ' ';
    if (ch == '\n') {
      ProcessLine(std::string_view(line_buf.data(), line_len), state, config);
      line_len = 0;
    } else if (line_len < line_buf.size()) {
      line_buf[line_len++] = ch;
    }
  }
  if (line_len) ProcessLine(std::string_view(line_buf.data(), line_len), state, config);
  FinalizeParse(state, config);
}

float ClampScale(float value) noexcept {
  return !std::isfinite(value) ? 1.0f : value <= 0.0f ? 0.0f : value >= 2.0f ? 2.0f : value;
}

}  // namespace

HapticsConfig ParseHapticsConfigIni(const char* data, std::size_t length) noexcept {
  HapticsConfig config{};
  if (!data || !length) return config;

  // Handle UTF-8 BOM
  if (length >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
      static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
    data += 3;
    length -= 3;
  }
  // Handle UTF-16LE BOM (stream line-by-line so large files up to 256 KiB never truncate)
  if (length >= 2 && static_cast<unsigned char>(data[0]) == 0xFF &&
      static_cast<unsigned char>(data[1]) == 0xFE) {
    ParseUtf16LeLines(data, length, config);
    return config;
  }

  ParseLines(std::string_view(data, length), config);
  return config;
}

NativeMotionCategory ClassifyNativeMotionSound(std::uint32_t sound_id) noexcept {
  const auto it = std::lower_bound(
      kNativeMotionCategories.begin(), kNativeMotionCategories.end(), sound_id,
      [](const NativeCategoryEntry& entry, std::uint32_t needle) { return entry.sound_id < needle; });
  if (it != kNativeMotionCategories.end() && it->sound_id == sound_id) return it->category;
  return NativeMotionCategory::Other;
}

void SetNativeMotionCategoryScales(const NativeHapticsConfig& config) noexcept {
  for (std::size_t i = 0; i < g_native_category_scales.size(); ++i) {
    g_native_category_scales[i].store(ClampScale(config.categories[i]), std::memory_order_release);
  }
}

float NativeMotionCategoryScale(std::uint32_t sound_id) noexcept {
  const auto index = static_cast<std::size_t>(ClassifyNativeMotionSound(sound_id));
  if (index >= g_native_category_scales.size()) return 1.0f;
  return g_native_category_scales[index].load(std::memory_order_acquire);
}

void ResetNativeMotionCategoryScales() noexcept {
  for (auto& slot : g_native_category_scales) slot.store(1.0f, std::memory_order_release);
}

}  // namespace edtrace
