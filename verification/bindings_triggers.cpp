#include "edtrace/bindings_triggers.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    ++g_failures;
  }
}

void TestStartPresetParsing() {
  using namespace edtrace;

  const auto empty = ParseStartPresetText("");
  Check(!empty.Valid(), "empty StartPreset is invalid");

  const auto one_line = ParseStartPresetText("\xEF\xBB\xBF  Custom  \r\n");
  Check(one_line.Valid() && one_line.General() == "Custom" && one_line.Ship() == "Custom" &&
            one_line.Srv() == "Custom" && one_line.OnFoot() == "Custom",
        "1-line StartPreset propagates to all 4 categories and strips BOM/whitespace");

  const auto four_same = ParseStartPresetText("XboxElite\nXboxElite\nXboxElite\nXboxElite");
  Check(four_same.Valid() && four_same.Ship() == "XboxElite" && four_same.Srv() == "XboxElite" &&
            four_same.OnFoot() == "XboxElite",
        "4-line StartPreset without trailing newline parses cleanly");

  const auto four_split = ParseStartPresetText(
      "GeneralPreset\r\nFlightStick\r\nXboxSrv\r\nSouthpawFoot\r\n");
  Check(four_split.General() == "GeneralPreset" && four_split.Ship() == "FlightStick" &&
            four_split.Srv() == "XboxSrv" && four_split.OnFoot() == "SouthpawFoot",
        "4-line split StartPreset preserves distinct General/Ship/SRV/OnFoot names");

  const auto blank_srv = ParseStartPresetText("GeneralPreset\r\nFlightStick\r\n\r\nSouthpawFoot\r\n");
  Check(blank_srv.General() == "GeneralPreset" && blank_srv.Ship() == "FlightStick" &&
            blank_srv.Srv() == "GeneralPreset" && blank_srv.OnFoot() == "SouthpawFoot",
        "blank interior SRV line preserves OnFoot position and falls SRV back to General");

  const auto unsafe = ParseStartPresetText("../escape\nvalid\nfoo\\bar\nC:bad");
  Check(unsafe.General().empty() && unsafe.Ship() == "valid" && unsafe.Srv().empty() &&
            unsafe.OnFoot().empty(),
        "unsafe preset names with path separators, colons, or traversal are rejected");
  Check(!IsSafePresetName(".") && !IsSafePresetName("..") && !IsSafePresetName("a..b") &&
            IsSafePresetName("BestXbox4.2"),
        "IsSafePresetName allows single dots in preset names but rejects traversal");
}

void TestFilenameVersionMatching() {
  using namespace edtrace;

  const auto unv = MatchPresetBindsFilename("BestXbox", "BestXbox.binds");
  const auto v41 = MatchPresetBindsFilename("BestXbox", "BestXbox.4.1.binds");
  const auto v42 = MatchPresetBindsFilename("BestXbox", "bestxbox.4.2.BINDS");
  const auto v410 = MatchPresetBindsFilename("BestXbox", "BestXbox.4.10.binds");
  const auto v30 = MatchPresetBindsFilename("BestXbox", "BestXbox.3.0.binds");
  Check(unv.matches && !unv.versioned, "unversioned preset matches");
  Check(v41.matches && v41.versioned && v41.major == 4 && v41.minor == 1, "4.1 matches");
  Check(v42.matches && v42.versioned && v42.major == 4 && v42.minor == 2, "case-insensitive 4.2 matches");
  Check(v410.matches && v410.major == 4 && v410.minor == 10, "4.10 matches");
  Check(BetterPresetBindsVersion(v30, unv), "3.0 beats unversioned");
  Check(BetterPresetBindsVersion(v41, v30), "4.1 beats 3.0");
  Check(BetterPresetBindsVersion(v42, v41), "4.2 beats 4.1");
  Check(BetterPresetBindsVersion(v410, v42), "4.10 beats 4.2 numerically");
  Check(!BetterPresetBindsVersion(v41, v42), "4.1 does not beat 4.2");

  // Preset name containing a dot vs shorter prefix
  const auto dotted_ok = MatchPresetBindsFilename("BestXbox4.2", "BestXbox4.2.4.2.binds");
  const auto prefix_bad = MatchPresetBindsFilename("BestXbox", "BestXbox4.2.4.2.binds");
  Check(dotted_ok.matches && dotted_ok.major == 4 && dotted_ok.minor == 2,
        "preset name containing dot matches its own versioned file");
  Check(!prefix_bad.matches, "shorter prefix preset does not match BestXbox4.2.4.2.binds");

  // Reject backups & malformed suffixes
  Check(!MatchPresetBindsFilename("Custom", "Custom.4.2.binds.bak").matches, "rejects .bak");
  Check(!MatchPresetBindsFilename("Custom", "Custom.4.2.binds.1192481502.backup").matches,
        "rejects timestamped .backup");
  Check(!MatchPresetBindsFilename("Custom", "Custom2.4.2.binds").matches, "rejects different prefix");
  Check(!MatchPresetBindsFilename("Custom", "Custom.4.binds").matches, "rejects single-component version");
  Check(!MatchPresetBindsFilename("Custom", "Custom.4.2.1.binds").matches, "rejects 3-component version");
}

void TestRootHeaderParsing() {
  using namespace edtrace;
  std::array<char, kPresetNameCapacity> name{};
  BindsFileVersion ver{};
  const std::string_view xml =
      "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\r\n"
      "<!-- leading comment -->\r\n"
      "<Root PresetName=\"BestXbox4.1\" MajorVersion=\"4\" MinorVersion=\"1\">\r\n";
  Check(ParseBindsRootHeader(xml, name, ver) &&
            std::string_view(name.data()) == "BestXbox4.1" &&
            ver.matches && ver.versioned && ver.major == 4 && ver.minor == 1,
        "ParseBindsRootHeader extracts PresetName and version past BOM/prolog/comment");

  const std::string_view unsafe_xml = "<Root PresetName=\"../bad\" MajorVersion=\"4\" MinorVersion=\"2\">";
  Check(!ParseBindsRootHeader(unsafe_xml, name, ver), "ParseBindsRootHeader rejects unsafe PresetName");

  // Malformed stray '/' inside an attribute list must terminate without hanging.
  const std::string_view stray_slash = "<Root / PresetName=\"BestXbox\" MajorVersion=\"4\" MinorVersion=\"2\">";
  Check(ParseBindsRootHeader(stray_slash, name, ver) &&
            std::string_view(name.data()) == "BestXbox" && ver.major == 4 && ver.minor == 2,
        "ExtractXmlAttribute advances past stray '/' without looping forever");
}

void TestKeyClassification() {
  using namespace edtrace;
  Check(ClassifyBindingKey("GamePad", "Pos_GamePad_LTrigger") == TriggerSide::Left, "Pos_GamePad_LTrigger -> Left");
  Check(ClassifyBindingKey("GamePad", "GamePad_LBumper") == TriggerSide::Left, "GamePad_LBumper -> Left");
  Check(ClassifyBindingKey("XB360 Pad", "Pad_LTrigger") == TriggerSide::Left, "Pad_LTrigger -> Left");
  Check(ClassifyBindingKey("GamePad", "Pos_Pad_RTrigger") == TriggerSide::Right, "Pos_Pad_RTrigger -> Right");
  Check(ClassifyBindingKey("GamePad", "GamePad_RBumper") == TriggerSide::Right, "GamePad_RBumper -> Right");
  Check(ClassifyBindingKey("OculusTouch", "Pos_OculusTouch_IndexTriggerLeft") == TriggerSide::Left,
        "OculusTouch left trigger -> Left");
  Check(ClassifyBindingKey("OculusTouch", "OculusTouch_HandTriggerRight") == TriggerSide::Right,
        "OculusTouch right grip trigger -> Right");

  // Thumbsticks only when include_thumbsticks == true (melee)
  Check(ClassifyBindingKey("GamePad", "GamePad_LThumb", false) == TriggerSide::Unknown,
        "GamePad_LThumb ignored when include_thumbsticks is false");
  Check(ClassifyBindingKey("GamePad", "GamePad_LThumb", true) == TriggerSide::Left,
        "GamePad_LThumb -> Left when include_thumbsticks is true");
  Check(ClassifyBindingKey("GamePad", "GamePad_RThumb", true) == TriggerSide::Right,
        "GamePad_RThumb -> Right when include_thumbsticks is true");

  // Sony DualShock 4 / DualSense vs generic HOTAS (RX/RY = L2/R2 analog; Z/RZ = right stick)
  Check(ClassifyBindingKey("DualShock4", "Pos_Joy_RXAxis") == TriggerSide::Left, "DS4 L2 axis -> Left");
  Check(ClassifyBindingKey("DualShock4", "Pos_Joy_RYAxis") == TriggerSide::Right, "DS4 R2 axis -> Right");
  Check(ClassifyBindingKey("DualShock4", "Pos_Joy_ZAxis") == TriggerSide::Unknown &&
            ClassifyBindingKey("DualShock4", "Pos_Joy_RZAxis") == TriggerSide::Unknown,
        "DS4 right-stick Z/RZ axes stay Unknown");
  Check(ClassifyBindingKey("054C0CE6", "Joy_7") == TriggerSide::Left, "DualSense L2 button -> Left");
  Check(ClassifyBindingKey("054C0DF2", "Joy_6") == TriggerSide::Right, "DualSense Edge R1 -> Right");
  Check(ClassifyBindingKey("SaitekX52", "Joy_5") == TriggerSide::Unknown, "HOTAS Joy_5 stays Unknown");
  Check(ClassifyBindingKey("044FB10A", "Pos_Joy_RXAxis") == TriggerSide::Unknown, "HOTAS RX axis stays Unknown");

  // Non-trigger gamepad keys & keyboard/mouse
  Check(ClassifyBindingKey("GamePad", "GamePad_FaceLeft") == TriggerSide::Unknown, "Face button stays Unknown");
  Check(ClassifyBindingKey("Mouse", "Mouse_1") == TriggerSide::Unknown, "Mouse stays Unknown");
  Check(ClassifyBindingKey("Keyboard", "Key_Space") == TriggerSide::Unknown, "Keyboard stays Unknown");
  Check(ClassifyBindingKey("{NoDevice}", "") == TriggerSide::Unknown, "NoDevice stays Unknown");
}

void TestXmlParsingAndRouting() {
  using namespace edtrace;

  // 1) Stock ControlPad-style right-handed bindings (Mouse primary, GamePad secondary on PrimaryFire)
  const std::string_view right_xml = R"xml(<?xml version="1.0" encoding="UTF-8" ?>
<Root PresetName="ControlPad" MajorVersion="4" MinorVersion="2">
  <!-- <HumanoidPrimaryFireButton><Primary Device="GamePad" Key="Pos_GamePad_LTrigger" /></HumanoidPrimaryFireButton> -->
  <PrimaryFire>
    <Primary Device="Mouse" Key="Mouse_1" />
    <Secondary Device="GamePad" Key="Pos_Pad_RTrigger" />
  </PrimaryFire>
  <BuggyPrimaryFireButton>
    <Primary Device="GamePad" Key="Pad_RBumper" />
    <Secondary Device="{NoDevice}" Key="" />
  </BuggyPrimaryFireButton>
  <BuggySecondaryFireButton>
    <Primary Device="GamePad" Key="Pad_LBumper" />
    <Secondary Device="{NoDevice}" Key="" />
  </BuggySecondaryFireButton>
  <HumanoidPrimaryFireButton>
    <Primary Device="GamePad" Key="Pos_GamePad_RTrigger" />
    <Secondary Device="{NoDevice}" Key="" />
  </HumanoidPrimaryFireButton>
  <HumanoidZoomButton>
    <Primary Device="GamePad" Key="Pos_GamePad_LTrigger" />
    <Secondary Device="{NoDevice}" Key="" />
  </HumanoidZoomButton>
  <HumanoidThrowGrenadeButton>
    <Primary Device="GamePad" Key="GamePad_RBumper" />
    <Secondary Device="{NoDevice}" Key="" />
  </HumanoidThrowGrenadeButton>
  <HumanoidMeleeButton>
    <Primary Device="GamePad" Key="GamePad_RThumb" />
    <Secondary Device="{NoDevice}" Key="" />
  </HumanoidMeleeButton>
  <HumanoidReloadButton>
    <Primary Device="GamePad" Key="GamePad_FaceLeft">
      <Modifier Device="GamePad" Key="GamePad_RBumper" />
    </Primary>
    <Secondary Device="{NoDevice}" Key="" />
  </HumanoidReloadButton>
</Root>)xml";

  ParsedBindingSides right_sides{};
  Check(ParseBindsXmlSides(right_xml, right_sides), "right-handed XML parses cleanly");
  Check(right_sides.ship_primary_fire == TriggerSide::Right, "Secondary GamePad key read when Primary is Mouse");
  Check(right_sides.onfoot_primary_fire == TriggerSide::Right, "commented-out left fire ignored");
  Check(right_sides.onfoot_ads == TriggerSide::Left, "ADS is Left");
  Check(right_sides.onfoot_grenade == TriggerSide::Right, "Grenade is Right");
  Check(right_sides.onfoot_melee == TriggerSide::Right, "Melee RThumb is Right");
  Check(right_sides.onfoot_reload == TriggerSide::Unknown, "Reload FaceLeft ignores RBumper <Modifier>");
  Check(right_sides.srv_primary_fire == TriggerSide::Right &&
            right_sides.srv_secondary_fire == TriggerSide::Left,
        "SRV primary/secondary right/left");
  Check(ResolveTriggerRouting(TriggerHandedness::Auto, right_sides).ToMask() == 0u,
        "Auto routing for standard right-handed preset has zero swaps");
  Check(ResolveTriggerRouting(TriggerHandedness::Left, right_sides).ToMask() == 0xFFu,
        "Left override swaps all 8 slots regardless of right-handed .binds");

  // 2) Southpaw bindings with nested Modifier on Primary fire
  const std::string_view southpaw_xml = R"xml(
<Root PresetName="Southpaw" MajorVersion="4" MinorVersion="2">
  <PrimaryFire>
    <Primary Device="GamePad" Key="Pos_GamePad_LTrigger" />
  </PrimaryFire>
  <BuggyPrimaryFireButton>
    <Primary Device="GamePad" Key="GamePad_LBumper" />
  </BuggyPrimaryFireButton>
  <BuggySecondaryFireButton>
    <Primary Device="GamePad" Key="GamePad_RBumper" />
  </BuggySecondaryFireButton>
  <HumanoidPrimaryFireButton>
    <Primary Device="GamePad" Key="Pos_GamePad_LTrigger">
      <Modifier Device="GamePad" Key="GamePad_RBumper" />
    </Primary>
  </HumanoidPrimaryFireButton>
  <HumanoidZoomButton>
    <Primary Device="GamePad" Key="Pos_GamePad_RTrigger" />
  </HumanoidZoomButton>
  <HumanoidThrowGrenadeButton>
    <Primary Device="GamePad" Key="GamePad_LBumper" />
  </HumanoidThrowGrenadeButton>
  <HumanoidMeleeButton>
    <Primary Device="GamePad" Key="GamePad_LThumb" />
  </HumanoidMeleeButton>
  <HumanoidReloadButton>
    <Primary Device="GamePad" Key="GamePad_FaceLeft" />
  </HumanoidReloadButton>
</Root>)xml";

  ParsedBindingSides sp_sides{};
  Check(ParseBindsXmlSides(southpaw_xml, sp_sides), "southpaw XML parses cleanly");
  const auto sp_auto = ResolveTriggerRouting(TriggerHandedness::Auto, sp_sides);
  Check(sp_auto.ToMask() == 0xFFu,
        "Auto routing swaps all 8 slots for full southpaw preset (including face-button reload mirroring off-hand)");
  Check(ResolveTriggerRouting(TriggerHandedness::Right, sp_sides).ToMask() == 0u,
        "Right override disables all swaps even for southpaw .binds");

  // 3) Partial swap: only On-Foot primary fire & ADS swapped, grenade/melee left on right hand,
  //    explicit reload bound to Left bumper stays Left!
  ParsedBindingSides partial{};
  partial.onfoot_primary_fire = TriggerSide::Left;
  partial.onfoot_ads = TriggerSide::Right;
  partial.onfoot_grenade = TriggerSide::Right;
  partial.onfoot_melee = TriggerSide::Right;
  partial.onfoot_reload = TriggerSide::Left;
  const auto p_auto = ResolveTriggerRouting(TriggerHandedness::Auto, partial);
  Check(p_auto.swap_onfoot_primary && p_auto.swap_onfoot_ads &&
            !p_auto.swap_onfoot_grenade && !p_auto.swap_onfoot_melee &&
            !p_auto.swap_onfoot_reload && !p_auto.swap_srv_primary &&
            !p_auto.swap_srv_secondary && !p_auto.swap_dss_probe,
        "Auto routing swaps strictly the actions actually moved to the opposite side");

  // 3b) Unbound/non-trigger ADS mirrors off-hand opposite southpaw primary fire,
  //     while explicit Left ADS stays on Left trigger.
  ParsedBindingSides unbound_ads{};
  unbound_ads.onfoot_primary_fire = TriggerSide::Left;
  unbound_ads.onfoot_ads = TriggerSide::Unknown;
  const auto ua_auto = ResolveTriggerRouting(TriggerHandedness::Auto, unbound_ads);
  Check(ua_auto.swap_onfoot_primary && ua_auto.swap_onfoot_ads && ua_auto.swap_onfoot_reload,
        "unbound ADS mirrors off-hand opposite southpaw primary fire");
  unbound_ads.onfoot_ads = TriggerSide::Left;
  const auto explicit_left_ads = ResolveTriggerRouting(TriggerHandedness::Auto, unbound_ads);
  Check(explicit_left_ads.swap_onfoot_primary && !explicit_left_ads.swap_onfoot_ads,
        "explicit Left ADS binding is honored even under southpaw primary fire");

  // 4) Category masks keep split Ship / SRV / On-Foot presets isolated
  ParsedBindingSides split{};
  Check(ParseBindsXmlSides(right_xml, split, kBindsCategoryShip), "ship-only parse");
  Check(ParseBindsXmlSides(southpaw_xml, split, kBindsCategorySrv), "srv-only parse");
  Check(ParseBindsXmlSides(right_xml, split, kBindsCategoryOnFoot), "onfoot-only parse");
  const auto split_auto = ResolveTriggerRouting(TriggerHandedness::Auto, split);
  Check(!split_auto.swap_dss_probe && !split_auto.swap_onfoot_primary &&
            split_auto.swap_srv_primary && split_auto.swap_srv_secondary,
        "Category masks isolate Ship, SRV, and On-Foot presets cleanly");

  // 5) SwapTriggersIf swaps only triggers and preserves low/high grips
  const HapticFrame base{0.40f, 0.25f, 0.10f, 0.60f};
  const HapticFrame unchanged = SwapTriggersIf(base, false);
  const HapticFrame swapped = SwapTriggersIf(base, true);
  Check(unchanged.low == 0.40f && unchanged.high == 0.25f &&
            unchanged.left == 0.10f && unchanged.right == 0.60f,
        "SwapTriggersIf(false) preserves all channels");
  Check(swapped.low == 0.40f && swapped.high == 0.25f &&
            swapped.left == 0.60f && swapped.right == 0.10f,
        "SwapTriggersIf(true) swaps left/right triggers without touching low/high grips");
}

}  // namespace

int main() {
  TestStartPresetParsing();
  TestFilenameVersionMatching();
  TestRootHeaderParsing();
  TestKeyClassification();
  TestXmlParsingAndRouting();
  if (g_failures) {
    std::fprintf(stderr, "FAILED %d check(s)\n", g_failures);
    return 1;
  }
  std::puts("PASS bindings_triggers StartPreset, version matching, XML parsing, key classification & routing");
  return 0;
}
