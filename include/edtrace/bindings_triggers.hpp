#pragma once
#include "edtrace/haptic_frame.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace edtrace {

enum class TriggerHandedness : std::uint8_t {
  Auto = 0,
  Right = 1,
  Left = 2,
};

enum class TriggerSide : std::uint8_t {
  Unknown = 0,
  Left = 1,
  Right = 2,
};

enum class TriggerSlot : std::uint8_t {
  None = 0,
  OnFootPrimary,
  OnFootAds,
  OnFootGrenade,
  OnFootMelee,
  OnFootReload,
  SrvPrimary,
  SrvSecondary,
  DssProbe,
};

inline constexpr const char* TriggerHandednessName(TriggerHandedness mode) noexcept {
  switch (mode) {
    case TriggerHandedness::Right: return "right";
    case TriggerHandedness::Left: return "left";
    case TriggerHandedness::Auto:
    default:
      return "auto";
  }
}

inline constexpr HapticFrame SwapTriggersIf(HapticFrame frame, bool swap) noexcept {
  if (!swap) return frame;
  return {frame.low, frame.high, frame.right, frame.left};
}

// Per-action trigger swap flags for asymmetric cues in OnFootHaptics (On-Foot,
// SRV turrets/missiles, and DSS/Composition Scanner). Ship hardpoint weapons
// (ShipWeaponHaptics) remain intentionally symmetric and are never routed here.
struct TriggerRouting {
  bool swap_onfoot_primary = false;
  bool swap_onfoot_ads = false;
  bool swap_onfoot_grenade = false;
  bool swap_onfoot_melee = false;
  bool swap_onfoot_reload = false;
  bool swap_srv_primary = false;
  bool swap_srv_secondary = false;
  bool swap_dss_probe = false;

  constexpr bool Swaps(TriggerSlot slot) const noexcept {
    switch (slot) {
      case TriggerSlot::OnFootPrimary: return swap_onfoot_primary;
      case TriggerSlot::OnFootAds: return swap_onfoot_ads;
      case TriggerSlot::OnFootGrenade: return swap_onfoot_grenade;
      case TriggerSlot::OnFootMelee: return swap_onfoot_melee;
      case TriggerSlot::OnFootReload: return swap_onfoot_reload;
      case TriggerSlot::SrvPrimary: return swap_srv_primary;
      case TriggerSlot::SrvSecondary: return swap_srv_secondary;
      case TriggerSlot::DssProbe: return swap_dss_probe;
      case TriggerSlot::None:
      default:
        return false;
    }
  }

  constexpr std::uint8_t ToMask() const noexcept {
    std::uint8_t mask = 0u;
    if (swap_onfoot_primary) mask |= static_cast<std::uint8_t>(1u << 0);
    if (swap_onfoot_ads) mask |= static_cast<std::uint8_t>(1u << 1);
    if (swap_onfoot_grenade) mask |= static_cast<std::uint8_t>(1u << 2);
    if (swap_onfoot_melee) mask |= static_cast<std::uint8_t>(1u << 3);
    if (swap_onfoot_reload) mask |= static_cast<std::uint8_t>(1u << 4);
    if (swap_srv_primary) mask |= static_cast<std::uint8_t>(1u << 5);
    if (swap_srv_secondary) mask |= static_cast<std::uint8_t>(1u << 6);
    if (swap_dss_probe) mask |= static_cast<std::uint8_t>(1u << 7);
    return mask;
  }

  static constexpr TriggerRouting FromMask(std::uint8_t mask) noexcept {
    TriggerRouting out{};
    out.swap_onfoot_primary = (mask & (1u << 0)) != 0;
    out.swap_onfoot_ads = (mask & (1u << 1)) != 0;
    out.swap_onfoot_grenade = (mask & (1u << 2)) != 0;
    out.swap_onfoot_melee = (mask & (1u << 3)) != 0;
    out.swap_onfoot_reload = (mask & (1u << 4)) != 0;
    out.swap_srv_primary = (mask & (1u << 5)) != 0;
    out.swap_srv_secondary = (mask & (1u << 6)) != 0;
    out.swap_dss_probe = (mask & (1u << 7)) != 0;
    return out;
  }

  constexpr bool operator==(const TriggerRouting& other) const noexcept {
    return ToMask() == other.ToMask();
  }
  constexpr bool operator!=(const TriggerRouting& other) const noexcept {
    return ToMask() != other.ToMask();
  }
};

struct ParsedBindingSides {
  TriggerSide onfoot_primary_fire = TriggerSide::Unknown;
  TriggerSide onfoot_ads = TriggerSide::Unknown;
  TriggerSide onfoot_grenade = TriggerSide::Unknown;
  TriggerSide onfoot_melee = TriggerSide::Unknown;
  TriggerSide onfoot_reload = TriggerSide::Unknown;
  TriggerSide srv_primary_fire = TriggerSide::Unknown;
  TriggerSide srv_secondary_fire = TriggerSide::Unknown;
  TriggerSide ship_primary_fire = TriggerSide::Unknown;
};

inline constexpr TriggerRouting ResolveTriggerRouting(TriggerHandedness mode,
                                                      const ParsedBindingSides& sides) noexcept {
  if (mode == TriggerHandedness::Right) return {};
  if (mode == TriggerHandedness::Left) return TriggerRouting::FromMask(0xFFu);

  TriggerRouting out{};
  out.swap_onfoot_primary = (sides.onfoot_primary_fire == TriggerSide::Left);
  if (sides.onfoot_ads == TriggerSide::Right) {
    out.swap_onfoot_ads = true;
  } else if (sides.onfoot_ads == TriggerSide::Left) {
    out.swap_onfoot_ads = false;
  } else {
    // Unbound/non-trigger ADS (e.g. stick click or keyboard) mirrors off-hand
    // opposite primary fire so southpaw fire does not stack ADS on the fire trigger.
    out.swap_onfoot_ads = out.swap_onfoot_primary;
  }
  out.swap_onfoot_grenade = (sides.onfoot_grenade == TriggerSide::Left);
  out.swap_onfoot_melee = (sides.onfoot_melee == TriggerSide::Left);
  if (sides.onfoot_reload == TriggerSide::Right) {
    out.swap_onfoot_reload = true;
  } else if (sides.onfoot_reload == TriggerSide::Left) {
    out.swap_onfoot_reload = false;
  } else {
    // Reload is usually on a face button (Unknown trigger side): keep it on the
    // off-hand trigger opposite primary fire so southpaw fire naturally pairs
    // with right-trigger off-hand weapon handling.
    out.swap_onfoot_reload = out.swap_onfoot_primary;
  }
  out.swap_srv_primary = (sides.srv_primary_fire == TriggerSide::Left);
  out.swap_srv_secondary = (sides.srv_secondary_fire == TriggerSide::Right);
  out.swap_dss_probe = (sides.ship_primary_fire == TriggerSide::Left);
  return out;
}

constexpr std::size_t kPresetNameCapacity = 128;

struct StartPresetNames {
  std::array<char, kPresetNameCapacity> general{};
  std::array<char, kPresetNameCapacity> ship{};
  std::array<char, kPresetNameCapacity> srv{};
  std::array<char, kPresetNameCapacity> onfoot{};

  std::string_view General() const noexcept { return std::string_view(general.data()); }
  std::string_view Ship() const noexcept { return std::string_view(ship.data()); }
  std::string_view Srv() const noexcept { return std::string_view(srv.data()); }
  std::string_view OnFoot() const noexcept { return std::string_view(onfoot.data()); }
  bool Valid() const noexcept {
    return general[0] != '\0' || ship[0] != '\0' || srv[0] != '\0' || onfoot[0] != '\0';
  }
};

struct BindsFileVersion {
  bool matches = false;
  bool versioned = false;
  std::uint32_t major = 0;
  std::uint32_t minor = 0;
};

constexpr std::uint8_t kBindsCategoryShip = 1u << 0;
constexpr std::uint8_t kBindsCategorySrv = 1u << 1;
constexpr std::uint8_t kBindsCategoryOnFoot = 1u << 2;
constexpr std::uint8_t kBindsCategoryAll =
    kBindsCategoryShip | kBindsCategorySrv | kBindsCategoryOnFoot;

// Validates a preset name parsed from StartPreset.4.start (rejects path
// traversal, separators, colons, control chars, or oversized names).
bool IsSafePresetName(std::string_view name) noexcept;

// Parses StartPreset.4.start (supports 1-line or 4-line files, UTF-8 BOM, CRLF/LF).
StartPresetNames ParseStartPresetText(std::string_view text) noexcept;

// Matches "<preset>.binds" or "<preset>.<major>.<minor>.binds" (case-insensitive)
// while rejecting backups (".bak", ".backup") and similarly prefixed presets.
BindsFileVersion MatchPresetBindsFilename(std::string_view preset_name,
                                          std::string_view filename) noexcept;

// Returns true when candidate is a newer version than current.
bool BetterPresetBindsVersion(const BindsFileVersion& candidate,
                              const BindsFileVersion& current) noexcept;

// Extracts <Root PresetName="..." MajorVersion="..." MinorVersion="..."> header
// metadata from the beginning of a .binds XML file for renamed-file fallback.
bool ParseBindsRootHeader(std::string_view xml_prefix,
                          std::array<char, kPresetNameCapacity>& preset_name_out,
                          BindsFileVersion& version_out) noexcept;

// Classifies a gamepad/VR trigger or bumper binding key (and optionally thumbstick
// click for melee) into Left, Right, or Unknown. Never guesses generic HOTAS axes.
TriggerSide ClassifyBindingKey(std::string_view device, std::string_view key,
                               bool include_thumbsticks = false) noexcept;

// Pure, allocation-free, noexcept XML parser for Elite Dangerous .binds files.
// Reads only the actions enabled by category_mask into `out`, ignoring <Modifier>
// children and XML comments. Returns true if valid .binds XML structure was seen.
bool ParseBindsXmlSides(std::string_view xml, ParsedBindingSides& out,
                        std::uint8_t category_mask = kBindsCategoryAll) noexcept;

}  // namespace edtrace
