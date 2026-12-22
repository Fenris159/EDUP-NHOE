#include "edtrace/ship_weapon_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <string_view>

namespace edtrace {
namespace {
std::array<std::atomic<std::uint32_t>, 64> boost_events{};
constexpr std::uint32_t kAttachedToPlayer = 1497268741;
constexpr std::uint32_t kSpaceshipSizeSelf = 2581544578;
constexpr std::uint64_t kHeldTimeoutMs = 20000;
constexpr std::uint64_t kChaffTimeoutMs = 4000;
constexpr std::uint64_t kNeutraliserTimeoutMs = 8000;
constexpr std::uint64_t kManifestChargeTimeoutMs = 12000;
constexpr std::uint64_t kManifestActiveTimeoutMs = 15000;
constexpr std::uint64_t kManifestCooldownTimeoutMs = 4000;
constexpr std::uint64_t kManifestChargeFallbackMs = 1400;
constexpr std::uint64_t kManifestCooldownFallbackMs = 450;
constexpr std::uint64_t kDuplicateMs = 20;
constexpr std::uint64_t kMotionExpiryMs = 100;
constexpr std::uint8_t kManifestPhaseCharge = 1;
constexpr std::uint8_t kManifestPhaseActive = 2;
constexpr std::uint8_t kManifestPhaseCooldown = 3;

const ShipMotionLink* FindMotionLink(std::uint32_t id) noexcept {
  if (!id) return nullptr;
  for (const auto& link : kShipMotionLinks)
    if (id == link.firing || (link.native_firing && id == link.native_firing)) return &link;
  return nullptr;
}

enum class CueRole { Start, Stop, Shot };
struct Cue {
  std::uint32_t id = 0;
  const ShipWeaponProfile* profile = nullptr;
  CueRole role = CueRole::Start;
};
struct CueIndex {
  std::array<Cue, std::size(kShipWeaponProfiles) * 6> entries{};
  std::size_t count = 0;
  bool unique = true;

  constexpr void Add(std::uint32_t id, const ShipWeaponProfile& profile, CueRole role) noexcept {
    if (!id) return;
    auto index = count++;
    while (index && entries[index - 1].id > id) {
      entries[index] = entries[index - 1];
      --index;
    }
    if (index && entries[index - 1].id == id) unique = false;
    entries[index] = {id, &profile, role};
  }
};
constexpr CueIndex BuildCueIndex() noexcept {
  CueIndex index{};
  for (const auto& profile : kShipWeaponProfiles)
    for (const auto& cues : profile.cues) {
      index.Add(cues.start, profile, CueRole::Start);
      index.Add(cues.stop, profile, CueRole::Stop);
      index.Add(cues.shot, profile, CueRole::Shot);
    }
  return index;
}
constexpr auto kCueIndex = BuildCueIndex();
static_assert(kCueIndex.unique, "Ship weapon cue IDs must have one meaning");

const Cue* FindCue(std::uint32_t id) noexcept {
  const auto end = kCueIndex.entries.begin() + kCueIndex.count;
  const auto found = std::lower_bound(kCueIndex.entries.begin(), end, id,
                                     [](const Cue& cue, std::uint32_t needle) { return cue.id < needle; });
  return found != end && found->id == id ? found : nullptr;
}

struct ResolvedCue {
  std::uint32_t group_id = 0;
  ShipWeaponFamily family = ShipWeaponFamily::Beam;
  ShipWeaponSize size = ShipWeaponSize::Medium;
  CueRole role = CueRole::Start;
  std::uint8_t phase = 0;
};

static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
              std::atomic<std::uint32_t>::is_always_lock_free,
              "Dynamic ship cue registry requires lock-free atomics");
constexpr std::size_t kDynamicMineStartCapacity = 64;
constexpr std::size_t kDynamicMineStopCapacity = 64;
constexpr std::size_t kDynamicNeutraliserStartCapacity = 32;
constexpr std::size_t kDynamicNeutraliserStopCapacity = 32;
constexpr std::size_t kDynamicRtpcCapacity = 16;

// Partition Mine/FSD-Destabiliser and Manifest-Neutraliser tables, and isolate
// Start vs Stop slots 1:1 so firing variants cannot crowd out neutraliser cues
// and start saturation can never drop a matching stop cue.
std::array<std::atomic<std::uint64_t>, kDynamicMineStartCapacity> g_dynamic_mine_starts{};
std::array<std::atomic<std::uint64_t>, kDynamicMineStopCapacity> g_dynamic_mine_stops{};
std::array<std::atomic<std::uint64_t>, kDynamicNeutraliserStartCapacity> g_dynamic_neutraliser_starts{};
std::array<std::atomic<std::uint64_t>, kDynamicNeutraliserStopCapacity> g_dynamic_neutraliser_stops{};
std::array<std::atomic<std::uint32_t>, kDynamicRtpcCapacity> g_dynamic_rtpcs{};

std::atomic<std::uint32_t> g_dynamic_cues_registered{0};
std::atomic<std::uint32_t> g_dynamic_rtpcs_registered{0};
std::atomic<std::uint32_t> g_dynamic_cue_overflows{0};
std::atomic<std::uint32_t> g_dynamic_rtpc_overflows{0};

constexpr std::uint64_t PackDynamicCue(std::uint32_t id, ShipWeaponFamily family, ShipWeaponSize size,
                                       CueRole role, std::uint8_t phase) noexcept {
  return static_cast<std::uint64_t>(id) |
         (static_cast<std::uint64_t>(static_cast<std::uint8_t>(family)) << 32) |
         (static_cast<std::uint64_t>(static_cast<std::uint8_t>(size)) << 40) |
         (static_cast<std::uint64_t>(static_cast<std::uint8_t>(role)) << 48) |
         (static_cast<std::uint64_t>(phase) << 56);
}

template <std::size_t N>
bool FindPackedInTable(const std::array<std::atomic<std::uint64_t>, N>& table,
                       std::uint32_t id, std::uint64_t& packed_out) noexcept {
  for (const auto& slot : table) {
    const auto cur = slot.load(std::memory_order_acquire);
    if (cur != 0 && static_cast<std::uint32_t>(cur) == id) {
      packed_out = cur;
      return true;
    }
  }
  return false;
}

bool FindPackedDynamicCue(std::uint32_t id, std::uint64_t& packed_out) noexcept {
  return FindPackedInTable(g_dynamic_mine_starts, id, packed_out) ||
         FindPackedInTable(g_dynamic_mine_stops, id, packed_out) ||
         FindPackedInTable(g_dynamic_neutraliser_starts, id, packed_out) ||
         FindPackedInTable(g_dynamic_neutraliser_stops, id, packed_out);
}

template <std::size_t N>
bool InsertIntoCueTable(std::array<std::atomic<std::uint64_t>, N>& table,
                        std::uint32_t id, std::uint64_t packed) noexcept {
  for (auto& slot : table) {
    const auto cur = slot.load(std::memory_order_acquire);
    if (cur != 0 && static_cast<std::uint32_t>(cur) == id) return true;
  }
  for (auto& slot : table) {
    std::uint64_t expected = 0;
    if (slot.compare_exchange_strong(expected, packed, std::memory_order_acq_rel,
                                     std::memory_order_acquire)) {
      g_dynamic_cues_registered.fetch_add(1, std::memory_order_release);
      return true;
    }
    if (static_cast<std::uint32_t>(expected) == id) return true;
  }
  g_dynamic_cue_overflows.fetch_add(1, std::memory_order_release);
  return false;
}

bool InsertDynamicCue(std::uint32_t id, ShipWeaponFamily family, ShipWeaponSize size,
                      CueRole role, std::uint8_t phase) noexcept {
  if (!id) return false;
  std::uint64_t existing = 0;
  if (FindPackedDynamicCue(id, existing)) return true;
  const std::uint64_t packed = PackDynamicCue(id, family, size, role, phase);
  if (family == ShipWeaponFamily::ManifestNeutraliser) {
    return role == CueRole::Stop
        ? InsertIntoCueTable(g_dynamic_neutraliser_stops, id, packed)
        : InsertIntoCueTable(g_dynamic_neutraliser_starts, id, packed);
  }
  return role == CueRole::Stop
      ? InsertIntoCueTable(g_dynamic_mine_stops, id, packed)
      : InsertIntoCueTable(g_dynamic_mine_starts, id, packed);
}

bool InsertDynamicRtpc(std::uint32_t id) noexcept {
  if (!id) return false;
  for (auto& slot : g_dynamic_rtpcs) {
    if (slot.load(std::memory_order_acquire) == id) return true;
  }
  for (auto& slot : g_dynamic_rtpcs) {
    std::uint32_t expected = 0;
    if (slot.compare_exchange_strong(expected, id, std::memory_order_acq_rel,
                                     std::memory_order_acquire)) {
      g_dynamic_rtpcs_registered.fetch_add(1, std::memory_order_release);
      return true;
    }
    if (expected == id) return true;
  }
  g_dynamic_rtpc_overflows.fetch_add(1, std::memory_order_release);
  return false;
}

bool LookupDynamicCue(std::uint32_t id, ResolvedCue& out) noexcept {
  if (!id || g_dynamic_cues_registered.load(std::memory_order_acquire) == 0) return false;
  std::uint64_t packed = 0;
  if (!FindPackedDynamicCue(id, packed)) return false;
  const auto family = static_cast<ShipWeaponFamily>((packed >> 32) & 0xffu);
  const auto size = static_cast<ShipWeaponSize>((packed >> 40) & 0xffu);
  const auto role = static_cast<CueRole>((packed >> 48) & 0xffu);
  const auto phase = static_cast<std::uint8_t>((packed >> 56) & 0xffu);
  out = {0x80000000u | (static_cast<std::uint32_t>(family) << 8) |
             (static_cast<std::uint32_t>(size) << 4) | static_cast<std::uint32_t>(phase),
         family, size, role, phase};
  return true;
}

bool FindResolvedCue(std::uint32_t id, ResolvedCue& out) noexcept {
  if (const auto* cue = FindCue(id)) {
    const auto index = static_cast<std::uint32_t>(cue->profile - std::begin(kShipWeaponProfiles));
    out = {index + 1u, cue->profile->family, cue->profile->size, cue->role, 0u};
    return true;
  }
  return LookupDynamicCue(id, out);
}

char AsciiLower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool StartsWithICase(std::string_view text, std::string_view prefix) noexcept {
  if (text.size() < prefix.size()) return false;
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    if (AsciiLower(text[i]) != AsciiLower(prefix[i])) return false;
  }
  return true;
}

bool EndsWithICase(std::string_view text, std::string_view suffix) noexcept {
  if (text.size() < suffix.size()) return false;
  const std::size_t offset = text.size() - suffix.size();
  for (std::size_t i = 0; i < suffix.size(); ++i) {
    if (AsciiLower(text[offset + i]) != AsciiLower(suffix[i])) return false;
  }
  return true;
}

bool ContainsICase(std::string_view text, std::string_view needle) noexcept {
  if (needle.empty() || needle.size() > text.size()) return false;
  for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
    bool match = true;
    for (std::size_t j = 0; j < needle.size(); ++j) {
      if (AsciiLower(text[i + j]) != AsciiLower(needle[j])) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

ShipWeaponSize ParseSizeFromCueName(std::string_view text) noexcept {
  if (ContainsICase(text, "_fighter") || ContainsICase(text, "_slf")) return ShipWeaponSize::Fighter;
  if (ContainsICase(text, "_small") || ContainsICase(text, "_tiny")) return ShipWeaponSize::Small;
  if (ContainsICase(text, "_large")) return ShipWeaponSize::Large;
  if (ContainsICase(text, "_huge")) return ShipWeaponSize::Huge;
  return ShipWeaponSize::Medium;
}

// Strip the ChargedModule[Activation] module-class stem before inspecting phase
// or RTPC keywords so "ChargedModule_Active_b" does not match "Charge" and
// unrelated "ChargedModule_State" strings do not register as a charge RTPC.
std::string_view ScrubChargedModuleStem(std::string_view text, char (&buf)[160]) noexcept {
  constexpr std::string_view kStems[] = {
      "ChargedModuleActivation",
      "Charged_Module_Activation",
      "ChargedModule",
      "Charged_Module",
  };
  std::size_t out = 0;
  std::size_t i = 0;
  while (i < text.size() && out < sizeof(buf)) {
    std::size_t matched = 0;
    for (const auto stem : kStems) {
      if (i + stem.size() <= text.size() && StartsWithICase(text.substr(i), stem)) {
        matched = stem.size();
        break;
      }
    }
    if (matched) {
      buf[out++] = '_';
      i += matched;
    } else {
      buf[out++] = text[i++];
    }
  }
  return std::string_view(buf, out);
}

struct Shape {
  std::uint32_t duration_ms, attack_ms;
  HapticFrame onset, sustain;
};
// The supplemental weapons use symmetric trigger kick. The firing cue does
// not identify a trigger, and the pulse follows the same envelope as the grips.
constexpr Shape kShapes[] = {
    {0, 60, {.15f,.25f,.25f,.25f}, {.09f,.15f,.12f,.12f}}, // Beam
    {76, 0, {.32f,.24f,.34f,.34f}, {}},                    // Multicannon
    {65, 0, {.10f,.32f,.30f,.30f}, {}},                    // Pulse laser
    {85, 0, {.15f,.35f,.35f,.35f}, {}},                    // Burst laser
    {135, 0, {.40f,.30f,.46f,.46f}, {}},                   // Plasma accelerator
    {70, 0, {.16f,.32f,.35f,.35f}, {}},                    // Plasma repeater
    {120, 24, {.33f,.25f,.40f,.40f}, {}},                  // Missile
    {195, 38, {.46f,.24f,.46f,.46f}, {}},                  // Torpedo
    {92, 0, {.28f,.23f,.45f,.45f}, {}},                    // Flak
    {105, 0, {.42f,.32f,.44f,.44f}, {}},                   // Fragment cannon
    {115, 18, {.23f,.15f,.30f,.30f}, {}},                  // Mine (incl. FSD Destabiliser)
    {0, 65, {.08f,.14f,.12f,.12f}, {.04f,.08f,.06f,.06f}}, // Mining laser
    {100, 14, {.27f,.23f,.40f,.40f}, {}},                  // Seismic charge launcher
    {220, 18, {.24f,.42f,.18f,.18f}, {}},                  // Heat Sink Launcher (cryo vent + canister eject)
    {240, 20, {.28f,.40f,.24f,.24f}, {}},                  // Caustic Sink Launcher (acid purge + eject)
    {0, 40, {.12f,.32f,.10f,.10f}, {.08f,.22f,.06f,.06f}}, // Chaff Launcher (held metallic foil burst)
    {320, 22, {.30f,.50f,.26f,.26f}, {}},                  // Electronic Countermeasure (EM shockwave)
    {0, 75, {.22f,.34f,.16f,.16f}, {.15f,.22f,.10f,.10f}}, // Shutdown Field / Thargoid Pulse Neutraliser
    {0, 75, {.22f,.34f,.16f,.16f}, {.15f,.22f,.10f,.10f}}, // Manifest Scan Neutraliser (3-phase EM field)
    {55, 0, {.10f,.24f}, {}},                              // Point Defence Turret (rapid hull chatter)
};
static_assert(std::size(kShapes) == static_cast<std::size_t>(ShipWeaponFamily::PointDefence) + 1u,
              "kShapes must align with ShipWeaponFamily");
constexpr std::uint32_t kSizePercent[] = {65, 80, 100, 120, 140};
const Shape& Pattern(ShipWeaponFamily family) noexcept {
  return kShapes[static_cast<std::size_t>(family)];
}
std::uint32_t SizePercent(ShipWeaponSize size) noexcept {
  return kSizePercent[static_cast<std::size_t>(size)];
}
std::uint64_t PulseDuration(ShipWeaponFamily family, ShipWeaponSize size) noexcept {
  return Pattern(family).duration_ms * SizePercent(size) / 100;
}
std::uint64_t HeldWatchdog(ShipWeaponFamily family, std::uint8_t phase) noexcept {
  if (family == ShipWeaponFamily::Chaff) return kChaffTimeoutMs;
  if (family == ShipWeaponFamily::ShutdownNeutraliser) return kNeutraliserTimeoutMs;
  if (family == ShipWeaponFamily::ManifestNeutraliser) {
    if (phase == kManifestPhaseCharge) return kManifestChargeTimeoutMs;
    if (phase == kManifestPhaseCooldown) return kManifestCooldownTimeoutMs;
    return kManifestActiveTimeoutMs;
  }
  return kHeldTimeoutMs;
}
std::uint64_t Deadline(std::uint64_t now, std::uint64_t duration) noexcept {
  const auto maximum = std::numeric_limits<std::uint64_t>::max();
  return now > maximum - duration ? maximum : now + duration;
}
float ClampScale(float value, float lo, float hi) noexcept {
  return !std::isfinite(value) ? 1.0f : value < lo ? lo : value > hi ? hi : value;
}
float ClampSignedUnit(float value) noexcept {
  return !std::isfinite(value) ? 0.0f : value < -1.0f ? -1.0f : value > 1.0f ? 1.0f : value;
}

// Lock-free state shared with the Wwise audio thread's CAkMotionGenerator::Execute
// hook so Frontier's 6 native Motion195 ship weapon presets scale by
// spaceship_size_self identically to synthesized ShipWeaponHaptics profiles.
// Packed per-hardpoint overrides let Guardian Gauss Small & Guardian Shard
// Fighter (which reuse Medium Cannon 145170506) scale by their true class.
struct NativeWeaponSlot {
  std::atomic<std::uint64_t> object{0};
  std::atomic<std::uint32_t> size{0};  // 0 = unset, otherwise 1 + static_cast<uint32_t>(ShipWeaponSize)
};
std::atomic<bool> g_native_scale_active{false};
std::atomic<bool> g_native_hull_scaling{true};
std::atomic<float> g_native_ship_size{0.0f};
std::array<NativeWeaponSlot, 32> g_native_emitter_sizes{};
std::atomic<std::uint32_t> g_native_next_slot{0};

void ClearAllNativeEmitterSizes() noexcept {
  for (auto& slot : g_native_emitter_sizes) {
    slot.size.store(0, std::memory_order_release);
    slot.object.store(0, std::memory_order_release);
  }
  g_native_next_slot.store(0, std::memory_order_relaxed);
}
void RecordNativeEmitterSize(std::uint64_t object, ShipWeaponSize size) noexcept {
  if (!object || object == std::numeric_limits<std::uint64_t>::max()) return;
  const auto encoded = static_cast<std::uint32_t>(size) + 1u;
  for (auto& slot : g_native_emitter_sizes) {
    if (slot.object.load(std::memory_order_acquire) == object) {
      slot.size.store(encoded, std::memory_order_release);
      return;
    }
  }
  for (auto& slot : g_native_emitter_sizes) {
    if (slot.object.load(std::memory_order_acquire) == 0) {
      slot.object.store(object, std::memory_order_release);
      slot.size.store(encoded, std::memory_order_release);
      return;
    }
  }
  const auto idx = g_native_next_slot.fetch_add(1, std::memory_order_relaxed) % g_native_emitter_sizes.size();
  g_native_emitter_sizes[idx].size.store(0, std::memory_order_release);
  g_native_emitter_sizes[idx].object.store(object, std::memory_order_release);
  g_native_emitter_sizes[idx].size.store(encoded, std::memory_order_release);
}
void EraseNativeEmitterSize(std::uint64_t object) noexcept {
  if (!object) return;
  for (auto& slot : g_native_emitter_sizes) {
    if (slot.object.load(std::memory_order_acquire) == object) {
      slot.size.store(0, std::memory_order_release);
      slot.object.store(0, std::memory_order_release);
    }
  }
}
bool LookupNativeEmitterSize(std::uint64_t object, ShipWeaponSize& size) noexcept {
  if (!object) return false;
  for (const auto& slot : g_native_emitter_sizes) {
    if (slot.object.load(std::memory_order_acquire) != object) continue;
    const auto encoded = slot.size.load(std::memory_order_acquire);
    if (slot.object.load(std::memory_order_acquire) != object) continue;
    if (encoded >= 1u && encoded <= static_cast<std::uint32_t>(ShipWeaponSize::Huge) + 1u) {
      size = static_cast<ShipWeaponSize>(encoded - 1u);
      return true;
    }
  }
  return false;
}

// Native Wwise RTPC spaceship_size_self (2581544578) reports player ship bounding
// radius (~8..10 SLF, ~12..26 Small, ~30..52 Medium, ~55..110 Large). When unknown
// (<= 0.5), returns {1, 1} so baseline behavior stays unchanged. When known, small
// weapons and hull-mounted utilities on large hulls feel lighter and more insulated
// (low hull shake damps faster than high mechanical texture), while oversized
// weapons on compact hulls kick harder for a physical sense of scale.
ShipHullGain ShipHullScale(ShipWeaponFamily family, ShipWeaponSize size, float ship_size) noexcept {
  if (!std::isfinite(ship_size) || ship_size <= 0.5f) return {1.0f, 1.0f};
  const float hull = ClampScale(ship_size, 8.0f, 110.0f);
  switch (family) {
    case ShipWeaponFamily::PointDefence: {
      // Tiny exterior utility turret: strong on small hulls, faint chatter on huge hulls.
      const float r = 16.0f / hull;
      if (r < 1.0f) {
        return {ClampScale(std::pow(r, 0.72f), 0.25f, 1.0f),
                ClampScale(std::pow(r, 0.54f), 0.35f, 1.0f)};
      }
      return {ClampScale(std::pow(r, 0.28f), 1.0f, 1.15f),
              ClampScale(std::pow(r, 0.22f), 1.0f, 1.12f)};
    }
    case ShipWeaponFamily::HeatSink:
    case ShipWeaponFamily::CausticSink:
    case ShipWeaponFamily::Chaff: {
      // Hull-mounted mechanical ejectors: moderately damped through larger superstructures.
      const float r = 30.0f / hull;
      if (r < 1.0f) {
        return {ClampScale(std::pow(r, 0.45f), 0.55f, 1.0f),
                ClampScale(std::pow(r, 0.32f), 0.65f, 1.0f)};
      }
      return {ClampScale(std::pow(r, 0.20f), 1.0f, 1.15f),
              ClampScale(std::pow(r, 0.16f), 1.0f, 1.12f)};
    }
    case ShipWeaponFamily::Ecm:
    case ShipWeaponFamily::ShutdownNeutraliser:
    case ShipWeaponFamily::ManifestNeutraliser: {
      // Ship-wide electromagnetic / power-grid discharge felt across the whole cockpit.
      const float r = 42.0f / hull;
      const float s = ClampScale(std::pow(r, 0.18f), 0.82f, 1.08f);
      return {s, s};
    }
    default:
      return ShipWeaponHullScale(size, ship_size);
  }
}
HapticFrame ToMotors(HapticFrame from, HapticFrame to, float balance,
                    float low_gain, float high_gain, float trigger_gain) noexcept {
  return {HapticUnit((from.low + balance * (to.low - from.low)) * low_gain),
          HapticUnit((from.high + balance * (to.high - from.high)) * high_gain),
          HapticUnit((from.left + balance * (to.left - from.left)) * trigger_gain),
          HapticUnit((from.right + balance * (to.right - from.right)) * trigger_gain)};
}
float FamilyAspectScale(ShipWeaponFamily family, const ShipWeaponCategoryScales& scales) noexcept {
  switch (family) {
    case ShipWeaponFamily::Beam: return scales.beam_lasers;
    case ShipWeaponFamily::Pulse:
    case ShipWeaponFamily::Burst: return scales.pulse_and_burst_lasers;
    case ShipWeaponFamily::Multicannon: return scales.multicannons;
    case ShipWeaponFamily::Plasma:
    case ShipWeaponFamily::Repeater: return scales.plasma_and_repeaters;
    case ShipWeaponFamily::Fragment:
    case ShipWeaponFamily::Flak: return scales.fragment_and_flak;
    case ShipWeaponFamily::Missile:
    case ShipWeaponFamily::Torpedo:
    case ShipWeaponFamily::Mine: return scales.missiles_torpedoes_mines;
    case ShipWeaponFamily::MiningLaser:
    case ShipWeaponFamily::MiningCharge: return scales.mining_tools;
    case ShipWeaponFamily::HeatSink:
    case ShipWeaponFamily::CausticSink: return scales.heat_and_caustic_sinks;
    case ShipWeaponFamily::Chaff:
    case ShipWeaponFamily::PointDefence: return scales.chaff_and_point_defence;
    case ShipWeaponFamily::Ecm:
    case ShipWeaponFamily::ShutdownNeutraliser:
    case ShipWeaponFamily::ManifestNeutraliser: return scales.ecm_and_neutraliser;
    default: return 1.0f;
  }
}
bool ScaleMotionBufferByGain(float* samples, std::uint32_t channel_count,
                             std::uint16_t max_frames, std::uint16_t valid_frames,
                             ShipHullGain gain) noexcept {
  if (!samples || !channel_count || channel_count > 4 || !max_frames || max_frames > 4096 ||
      !valid_frames || valid_frames > max_frames) {
    return false;
  }
  if (gain.low == 1.0f && gain.high == 1.0f) return false;
  for (std::uint32_t ch = 0; ch < channel_count; ++ch) {
    const float factor = (ch == 0) ? gain.low : gain.high;
    float* plane = samples + static_cast<std::size_t>(ch) * max_frames;
    for (std::uint16_t frame = 0; frame < valid_frames; ++frame) {
      if (std::isfinite(plane[frame])) plane[frame] = ClampSignedUnit(plane[frame] * factor);
    }
  }
  return true;
}
}  // namespace

ShipHullGain ShipWeaponHullScale(ShipWeaponSize size, float ship_size) noexcept {
  if (!std::isfinite(ship_size) || ship_size <= 0.5f) return {1.0f, 1.0f};
  const float hull = ClampScale(ship_size, 8.0f, 110.0f);
  static constexpr float kNominalShipSize[] = {10.0f, 18.0f, 42.0f, 64.0f, 88.0f};
  const float r = kNominalShipSize[static_cast<std::size_t>(size)] / hull;
  if (r < 1.0f) {
    return {ClampScale(std::pow(r, 0.72f), 0.22f, 1.0f),
            ClampScale(std::pow(r, 0.54f), 0.30f, 1.0f)};
  }
  return {ClampScale(std::pow(r, 0.30f), 1.0f, 1.25f),
          ClampScale(std::pow(r, 0.22f), 1.0f, 1.18f)};
}

bool NativeWeaponMotionDefaultSize(std::uint32_t sound_id, ShipWeaponSize& size) noexcept {
  switch (sound_id) {
    case 665334483u:  // Small Cannon
    case 188469293u:  // Small Railgun
      size = ShipWeaponSize::Small;
      return true;
    case 145170506u:  // Medium Cannon, Guardian Gauss S/M, Guardian Shard M/SLF
    case 533395630u:  // Medium Railgun & Imperial Hammer
      size = ShipWeaponSize::Medium;
      return true;
    case 961804955u:  // Large Cannon & Guardian Shard Large
      size = ShipWeaponSize::Large;
      return true;
    case 79406934u:   // Huge Cannon
      size = ShipWeaponSize::Huge;
      return true;
    default:
      return false;
  }
}

ShipHullGain NativeWeaponMotionGain(std::uint32_t sound_id, std::uint64_t game_object_id) noexcept {
  if (!g_native_scale_active.load(std::memory_order_acquire) ||
      !g_native_hull_scaling.load(std::memory_order_acquire)) return {1.0f, 1.0f};
  ShipWeaponSize size = ShipWeaponSize::Medium;
  if (!NativeWeaponMotionDefaultSize(sound_id, size)) return {1.0f, 1.0f};
  const float ship_size = g_native_ship_size.load(std::memory_order_acquire);
  if (!std::isfinite(ship_size) || ship_size <= 0.5f) return {1.0f, 1.0f};
  ShipWeaponSize override_size = size;
  if (LookupNativeEmitterSize(game_object_id, override_size)) size = override_size;
  return ShipWeaponHullScale(size, ship_size);
}

ShipHullGain NativeMotionEffectiveGain(std::uint32_t sound_id, std::uint64_t game_object_id) noexcept {
  const float category = NativeMotionCategoryScale(sound_id);
  const auto weapon = NativeWeaponMotionGain(sound_id, game_object_id);
  return {category * weapon.low, category * weapon.high};
}

bool ScaleNativeWeaponMotionBuffer(float* samples, std::uint32_t channel_count,
                                   std::uint16_t max_frames, std::uint16_t valid_frames,
                                   std::uint32_t sound_id, std::uint64_t game_object_id) noexcept {
  return ScaleMotionBufferByGain(samples, channel_count, max_frames, valid_frames,
                                 NativeWeaponMotionGain(sound_id, game_object_id));
}

bool ScaleNativeMotionBuffer(float* samples, std::uint32_t channel_count,
                             std::uint16_t max_frames, std::uint16_t valid_frames,
                             std::uint32_t sound_id, std::uint64_t game_object_id) noexcept {
  return ScaleMotionBufferByGain(samples, channel_count, max_frames, valid_frames,
                                 NativeMotionEffectiveGain(sound_id, game_object_id));
}

void ResetNativeWeaponMotionHullState() noexcept {
  g_native_scale_active.store(false, std::memory_order_release);
  g_native_hull_scaling.store(true, std::memory_order_release);
  g_native_ship_size.store(0.0f, std::memory_order_release);
  ClearAllNativeEmitterSizes();
}

bool IsDynamicShipRtpc(std::uint32_t id) noexcept {
  if (!id || g_dynamic_rtpcs_registered.load(std::memory_order_acquire) == 0) return false;
  for (const auto& slot : g_dynamic_rtpcs) {
    if (slot.load(std::memory_order_acquire) == id) return true;
  }
  return false;
}

DynamicShipCueStats GetDynamicShipCueStats() noexcept {
  return {
      g_dynamic_cues_registered.load(std::memory_order_acquire),
      g_dynamic_rtpcs_registered.load(std::memory_order_acquire),
      g_dynamic_cue_overflows.load(std::memory_order_acquire),
      g_dynamic_rtpc_overflows.load(std::memory_order_acquire),
  };
}

bool ShipBoostStart(std::uint32_t id) noexcept {
  if (id == 1419221116u || id == 3234920723u) return true; // boost_firing, boost_firing_b
  for (auto& entry : boost_events) {
    const auto value = entry.load(std::memory_order_relaxed);
    if (!value) break;
    if (value == id) return true;
  }
  return false;
}

void ResetDynamicShipCueRegistry() noexcept {
  for (auto& slot : boost_events) slot.store(0, std::memory_order_relaxed);
  for (auto& slot : g_dynamic_mine_starts) slot.store(0, std::memory_order_release);
  for (auto& slot : g_dynamic_mine_stops) slot.store(0, std::memory_order_release);
  for (auto& slot : g_dynamic_neutraliser_starts) slot.store(0, std::memory_order_release);
  for (auto& slot : g_dynamic_neutraliser_stops) slot.store(0, std::memory_order_release);
  for (auto& slot : g_dynamic_rtpcs) slot.store(0, std::memory_order_release);
  g_dynamic_cues_registered.store(0, std::memory_order_release);
  g_dynamic_rtpcs_registered.store(0, std::memory_order_release);
  g_dynamic_cue_overflows.store(0, std::memory_order_release);
  g_dynamic_rtpc_overflows.store(0, std::memory_order_release);
}

bool RegisterDynamicShipCueName(const char* name, std::uint32_t id) noexcept {
  if (!name || !*name || !id) return false;
  std::size_t len = 0;
  while (len < 160u && name[len] != '\0') ++len;
  if (len == 0 || len >= 160u) return false;
  const std::string_view sv(name, len);
  // Wwise can suffix the boost start with the vessel-specific emitter name.
  if (StartsWithICase(sv, "boost_firing_b_")) {
    for (auto& slot : boost_events) {
      std::uint32_t empty = 0;
      if (slot.compare_exchange_strong(empty,id,std::memory_order_relaxed) || empty == id) break;
    }
    return false;
  }

  // Never shadow verified static weapon routes, native Motion195 relinks, or
  // the 6 exact Manifest Scan HUD events + scan_progress RTPC handled in OnFootHaptics.
  if (FindCue(id) || FindMotionLink(id) ||
      id == odyssey::kEvManifestScanLoop ||
      id == odyssey::kEvManifestScanComplete ||
      id == odyssey::kEvManifestScanOutOfRangeStart ||
      id == odyssey::kEvManifestScanOutOfRangeStop ||
      id == odyssey::kEvManifestScanEvaded ||
      id == odyssey::kEvManifestJamSuccess ||
      id == odyssey::kRtpcManifestScanProgress) {
    return false;
  }

  // 1. FSD Destabiliser Mine Launcher (S/M/L) & Large Mine Launcher:
  //    WeaponFirer formats Firing_[b_|e_]<HardpointName>_lod<0|1>. Replicate the
  //    existing Mine Launcher feel scaled by hardpoint size and hull size.
  if (StartsWithICase(sv, "Firing_")) {
    const bool is_destabiliser =
        ContainsICase(sv, "FSDDestabiliser") || ContainsICase(sv, "FSDDestabilizer") ||
        ContainsICase(sv, "FSDMine") || ContainsICase(sv, "MassLockMine") ||
        ((ContainsICase(sv, "Destabiliser") || ContainsICase(sv, "Destabilizer")) &&
         (ContainsICase(sv, "Hpt_") || ContainsICase(sv, "Mine") || ContainsICase(sv, "FSD")));
    const bool is_mine_launcher = ContainsICase(sv, "MineLauncher");
    if (is_destabiliser || is_mine_launcher) {
      const bool is_stop = StartsWithICase(sv, "Firing_e_") ||
                           EndsWithICase(sv, "_e") ||
                           EndsWithICase(sv, "_e_lod0") ||
                           EndsWithICase(sv, "_e_lod1");
      const auto size = ParseSizeFromCueName(sv);
      return InsertDynamicCue(id, ShipWeaponFamily::Mine, size,
                              is_stop ? CueRole::Stop : CueRole::Start, 0u);
    }
  }

  // 2. Manifest Scan Neutraliser (ChargedModuleActivation 0x2fadbb0 / 0x2f25bf0):
  //    Exclude static Shutdown Neutraliser, Chaff, and dialogue/UI literals without
  //    prefix-blocking underscore forms like Manifest_ScanNeutraliser_* or Manifest_Jam_*.
  if (ContainsICase(sv, "AntiUnknownShutdown") || ContainsICase(sv, "ScannerJammerDetected") ||
      ContainsICase(sv, "ManifestScanBlockSuccessful") || ContainsICase(sv, "JammerActivated") ||
      ContainsICase(sv, "Chaff")) {
    return false;
  }

  const bool is_manifest_neutraliser =
      ContainsICase(sv, "ScanNeutraliser") || ContainsICase(sv, "ScanNeutralizer") ||
      ContainsICase(sv, "ScanJammer") || ContainsICase(sv, "CargoScanJammer") ||
      ContainsICase(sv, "CargoJammer") || ContainsICase(sv, "AntiManifestScan") ||
      ContainsICase(sv, "ChargedModule") ||
      (ContainsICase(sv, "Manifest") &&
       (ContainsICase(sv, "Neutralis") || ContainsICase(sv, "Neutraliz") ||
        ContainsICase(sv, "Jam")));
  if (!is_manifest_neutraliser) return false;

  char scrubbed_buf[160]{};
  const std::string_view phase_sv = ScrubChargedModuleStem(sv, scrubbed_buf);

  const bool is_begin_suffix = EndsWithICase(sv, "_b") || EndsWithICase(sv, "_b_lod0") ||
                               EndsWithICase(sv, "_b_lod1") || StartsWithICase(sv, "Firing_b_");
  const bool is_end_suffix = EndsWithICase(sv, "_e") || EndsWithICase(sv, "_e_lod0") ||
                             EndsWithICase(sv, "_e_lod1") || StartsWithICase(sv, "Firing_e_");
  if (is_begin_suffix || is_end_suffix || StartsWithICase(sv, "Firing_")) {
    // Parse phase tokens separately from the ChargedModule[Activation] stem:
    // Cooldown/Discharge first (since "Discharge" contains "Charge"), then
    // explicit Active tokens, then Charging tokens, defaulting to Active.
    std::uint8_t phase = is_end_suffix ? 0 : kManifestPhaseActive;
    if (ContainsICase(phase_sv, "Cooldown") || ContainsICase(phase_sv, "Cool_Down") ||
        ContainsICase(phase_sv, "Discharge") || ContainsICase(phase_sv, "Decharge") ||
        ContainsICase(phase_sv, "WindDown") || ContainsICase(phase_sv, "Wind_Down") ||
        ContainsICase(phase_sv, "PowerDown") || ContainsICase(phase_sv, "Power_Down") ||
        ContainsICase(phase_sv, "Release") || ContainsICase(phase_sv, "Decay")) {
      phase = kManifestPhaseCooldown;
    } else if (ContainsICase(phase_sv, "Active") || ContainsICase(phase_sv, "Sustain") ||
               ContainsICase(phase_sv, "Hold") || ContainsICase(phase_sv, "Engaged")) {
      phase = kManifestPhaseActive;
    } else if (ContainsICase(phase_sv, "Charge") || ContainsICase(phase_sv, "Charging") ||
               ContainsICase(phase_sv, "Warmup") || ContainsICase(phase_sv, "Warm_Up") ||
               ContainsICase(phase_sv, "Windup") || ContainsICase(phase_sv, "Wind_Up") ||
               ContainsICase(phase_sv, "Build") || ContainsICase(phase_sv, "Ramp") ||
               ContainsICase(phase_sv, "Spool")) {
      phase = kManifestPhaseCharge;
    }
    return InsertDynamicCue(id, ShipWeaponFamily::ManifestNeutraliser, ShipWeaponSize::Medium,
                            is_end_suffix ? CueRole::Stop : CueRole::Start, phase);
  }

  // Non-begin/end parameter string for the 0..1 charge RTPC (+0x50 in 0x2fadbb0).
  if (ContainsICase(phase_sv, "Charge") || ContainsICase(phase_sv, "Progress") ||
      ContainsICase(phase_sv, "Level") || ContainsICase(phase_sv, "Power") ||
      ContainsICase(phase_sv, "Prop")) {
    return InsertDynamicRtpc(id);
  }
  return false;
}

bool ShipWeaponHaptics::Observes(OnFootInputKind kind, std::uint32_t id) noexcept {
  switch (kind) {
    case OnFootInputKind::Register:
    case OnFootInputKind::Unregister:
      return true;
    case OnFootInputKind::Parameter:
      return id == kAttachedToPlayer || id == kSpaceshipSizeSelf || IsDynamicShipRtpc(id);
    case OnFootInputKind::Post: {
      if (FindMotionLink(id)) return true;
      ResolvedCue cue{};
      return FindResolvedCue(id, cue);
    }
    case OnFootInputKind::StopPlayedEvent: {
      if (FindMotionLink(id)) return true;
      ResolvedCue cue{};
      return FindResolvedCue(id, cue) && cue.role == CueRole::Start &&
             Pattern(cue.family).duration_ms == 0;
    }
    case OnFootInputKind::State:
      return id == odyssey::kStPlayerVesselShutdown;
    default:
      return false;
  }
}

void ShipWeaponHaptics::SetActive(bool active) noexcept {
  if (active_ && !active) {
    if (cancel_motion_) cancel_motion_(0);
    for (auto& actor : actors_) {
      actor.voice = {};
      actor.motions = {};
      actor.owned_motion = false;
      actor.motion_quiet_until = 0;
    }
  }
  active_ = active;
  if (publish_native_scale_) {
    g_native_scale_active.store(active_, std::memory_order_release);
    if (active_) g_native_ship_size.store(ship_size_, std::memory_order_release);
  }
}

void ShipWeaponHaptics::SetNativeMotionScaling(bool enabled) noexcept {
  publish_native_scale_ = enabled;
  if (enabled) {
    g_native_ship_size.store(ship_size_, std::memory_order_release);
    g_native_hull_scaling.store(scales_.hull_size_scaling, std::memory_order_release);
    g_native_scale_active.store(active_, std::memory_order_release);
  } else {
    ResetNativeWeaponMotionHullState();
  }
}

void ShipWeaponHaptics::SetScales(const ShipWeaponCategoryScales& scales) noexcept {
  scales_ = scales;
  if (publish_native_scale_) {
    g_native_hull_scaling.store(scales_.hull_size_scaling, std::memory_order_release);
  }
}

void ShipWeaponHaptics::ResetShipSize() noexcept {
  ship_size_ = 0.0f;
  if (publish_native_scale_) ResetNativeWeaponMotionHullState();
}

ShipWeaponHaptics::Actor* ShipWeaponHaptics::Find(std::uint64_t object) noexcept {
  for (auto& actor : actors_)
    if (actor.object == object) return &actor;
  return nullptr;
}

void ShipWeaponHaptics::CancelMotion(Actor& actor) noexcept {
  if (actor.owned_motion && cancel_motion_) cancel_motion_(actor.object);
  actor.owned_motion = false;
  actor.motions = {};
  actor.motion_quiet_until = 0;
}
void ShipWeaponHaptics::Register(std::uint64_t object, Actor* existing) noexcept {
  if (existing) CancelMotion(*existing);
  auto* actor = existing ? existing : Find(0);
  if (actor) *actor = {object};
  else overflowed_ = true;
}

void ShipWeaponHaptics::Accept(const OnFootInput& input, bool permitted, bool overlapping) noexcept {
  if (input.kind == OnFootInputKind::State) {
    if (!overlapping && input.result == 1 && input.id == odyssey::kStPlayerVesselShutdown &&
        input.state == odyssey::kStShutDown) {
      if (cancel_motion_) cancel_motion_(0);
      for (auto& actor : actors_) {
        actor.voice = {};
        actor.motions = {};
        actor.owned_motion = false;
        actor.motion_quiet_until = 0;
      }
    }
    return;
  }
  if (input.kind == OnFootInputKind::Parameter && input.id == kSpaceshipSizeSelf &&
      input.object == std::numeric_limits<std::uint64_t>::max()) {
    if (!overlapping && input.result == 1 && std::isfinite(input.value)) {
      ship_size_ = input.value > 0.5f ? input.value : 0.0f;
      if (publish_native_scale_) g_native_ship_size.store(ship_size_, std::memory_order_release);
    }
    return;
  }
  if (!input.object || input.object == std::numeric_limits<std::uint64_t>::max()) return;
  auto* actor = Find(input.object);
  switch (input.kind) {
    case OnFootInputKind::Register:
      if (overlapping) {
        if (actor) {
          if (publish_native_scale_) EraseNativeEmitterSize(actor->object);
          CancelMotion(*actor);
          *actor = {};
        }
      } else if (input.result == 1) {
        if (publish_native_scale_) EraseNativeEmitterSize(input.object);
        Register(input.object, actor);
      }
      return;
    case OnFootInputKind::Unregister:
      if (actor && (overlapping || input.result == 1)) {
        if (publish_native_scale_) EraseNativeEmitterSize(actor->object);
        CancelMotion(*actor);
        *actor = {};
      }
      return;
    case OnFootInputKind::Parameter:
      if (actor && input.id == kAttachedToPlayer && (overlapping || input.result == 1)) {
        actor->attached = !overlapping && input.value == 1;
        if (!actor->attached) {
          if (publish_native_scale_) EraseNativeEmitterSize(actor->object);
          CancelMotion(*actor);
          actor->voice = {};
          actor->motions = {};
        }
      } else if (actor && IsDynamicShipRtpc(input.id)) {
        if (actor->voice.active && actor->voice.family == ShipWeaponFamily::ManifestNeutraliser) {
          if (overlapping) {
            actor->voice.has_charge = false;
            actor->voice.charge = 0.0f;
          } else if (input.result == 1 && std::isfinite(input.value)) {
            const float raw = input.value > 1.05f ? input.value * 0.01f : input.value;
            actor->voice.charge = ClampScale(raw, 0.0f, 1.0f);
            actor->voice.has_charge = true;
            if (actor->attached) {
              if (actor->voice.phase == kManifestPhaseCharge && actor->voice.charge > 0.0f) {
                actor->voice.deadline = Deadline(input.milliseconds, kManifestChargeTimeoutMs);
              } else if (actor->voice.phase == kManifestPhaseActive && actor->voice.charge > 0.5f) {
                actor->voice.deadline = Deadline(input.milliseconds, kManifestActiveTimeoutMs);
              }
            }
          }
        }
      }
      return;
    case OnFootInputKind::Post:
      break;
    case OnFootInputKind::StopPlayedEvent:
      if (actor && input.result == 1 && input.playing) {
        if (actor->voice.active && actor->voice.event == input.id && actor->voice.playing == input.playing)
          actor->voice = {};
        for (auto& motion : actor->motions) {
          if (motion.pending && motion.source_event == input.id && motion.source_playing == input.playing) {
            motion = {};
          }
        }
      }
      return;
    default:
      return;
  }
  if (!actor) return;
  auto& voice = actor->voice;
  if (overlapping) {
    CancelMotion(*actor);
    voice = {};
    actor->motions = {};
    return;
  }
  if (!input.playing) return;
  if (const auto* link = FindMotionLink(input.id)) {
    if (!active_ || !permitted || !actor->attached) return;
    if (publish_native_scale_) RecordNativeEmitterSize(actor->object, link->size);
    if (ClampScale(scales_.master_scale, 0.0f, 1.0f) <= 0.0f) return;
    const auto now = input.milliseconds;
    if (now < actor->motion_quiet_until) return;
    const bool native = input.id == link->native_firing;
    Actor::Motion* paired = nullptr;
    auto closest = kDuplicateMs;
    for (auto& motion : actor->motions) {
      const auto retention = motion.pending ? kMotionExpiryMs : kDuplicateMs;
      if (motion.event && now >= motion.cue && now - motion.cue >= retention) motion = {};
      if (motion.event != link->motion) continue;
      const auto distance = now >= motion.cue ? now - motion.cue : motion.cue - now;
      if (distance >= kDuplicateMs) continue;
      if (!native && !motion.native) return;  // Duplicate audio-only alias.
      if (motion.native != native && !motion.paired && distance < closest) {
        paired = &motion;
        closest = distance;
      }
    }
    if (paired) {
      paired->paired = true;
      paired->pending = false;
      if (native) return;  // This alternate belongs to exactly one audio shot.
    }
    for (auto& motion : actor->motions) {
      if (!motion.event) {
        motion = {link->motion, now, !native && !paired, native, paired != nullptr, input.id, input.playing};
        return;
      }
    }
    // Saturation quiets this emitter briefly. Dropped native-pair history must
    // never let an alias inject duplicate output or fault unrelated feedback.
    actor->motions = {};
    actor->motion_quiet_until = Deadline(now,kDuplicateMs);
    return;
  }
  ResolvedCue cue{};
  if (!FindResolvedCue(input.id, cue)) return;
  if (cue.role == CueRole::Stop) {
    if (voice.active && (voice.group_id == cue.group_id ||
        (cue.family == ShipWeaponFamily::ManifestNeutraliser &&
         voice.family == ShipWeaponFamily::ManifestNeutraliser && cue.phase == 0))) {
      voice = {};
    }
    return;
  }
  if (!active_ || !permitted || !actor->attached) return;
  const auto now = input.milliseconds;
  const auto span = PulseDuration(cue.family, cue.size);
  const bool current = voice.active && voice.group_id == cue.group_id && now < voice.deadline;
  if (!span && current && now >= voice.cue) {
    // A close/distant alias can change the playing instance while the same
    // beam holds. Update cancellation identity without replaying the onset.
    voice.event = input.id;
    voice.playing = input.playing;
    return;
  }
  if (current && (now < voice.cue || (voice.fired && now - voice.cue < kDuplicateMs))) return;
  if (cue.family == ShipWeaponFamily::Multicannon) {
    if (cue.role == CueRole::Start) {
      if (!voice.active || voice.group_id != cue.group_id)
        voice = {cue.group_id, cue.family, cue.size, cue.phase, now, 0, true, false};
    } else if (voice.active && voice.group_id == cue.group_id) {
      voice = {cue.group_id, cue.family, cue.size, cue.phase, now, Deadline(now, span), true, true};
    }
    return;
  }
  voice = {cue.group_id, cue.family, cue.size, cue.phase, now,
           Deadline(now, span ? span : HeldWatchdog(cue.family, cue.phase)),
           true, true, input.id, input.playing};
}

HapticFrame ShipWeaponHaptics::SampleVoice(Actor& actor, std::uint64_t now, float ship_size,
                                           const ShipWeaponCategoryScales& scales) noexcept {
  auto& voice = actor.voice;
  if (!voice.active || !voice.fired || now < voice.cue) return {};
  if (now >= voice.deadline) {
    if (voice.family == ShipWeaponFamily::Multicannon) voice.fired = false;
    else voice = {};
    return {};
  }
  const float aspect_scale = ClampScale(FamilyAspectScale(voice.family, scales), 0.0f, 2.0f);
  const float master_scale = ClampScale(scales.master_scale, 0.0f, 1.0f);
  const float config_gain = aspect_scale * master_scale;
  if (config_gain <= 0.0f) return {};
  const auto& shape = Pattern(voice.family);
  const auto elapsed = now - voice.cue;
  const auto base_gain = SizePercent(voice.size) / 100.0f;
  const auto hull = scales.hull_size_scaling ? ShipHullScale(voice.family, voice.size, ship_size)
                                             : ShipHullGain{1.0f, 1.0f};
  const auto low_gain = base_gain * hull.low * config_gain;
  const auto high_gain = base_gain * hull.high * config_gain;
  const auto trigger_gain = high_gain * (voice.family <= ShipWeaponFamily::MiningCharge
      ? ClampScale(scales.trigger_strength, 0.0f, 3.0f) : 1.0f);
  if (voice.family == ShipWeaponFamily::ManifestNeutraliser) {
    if (voice.phase == kManifestPhaseCharge) {
      // Press-and-hold EM charge spool-up: ramps smoothly into Shutdown-Neutraliser tension.
      constexpr HapticFrame kChargeFloor{0.08f, 0.13f, 0.05f, 0.05f};
      constexpr HapticFrame kChargePeak{0.20f, 0.31f, 0.15f, 0.15f};
      const float progress = voice.has_charge
          ? ClampScale(voice.charge, 0.0f, 1.0f)
          : std::min(1.0f, static_cast<float>(elapsed) / static_cast<float>(kManifestChargeFallbackMs));
      return ToMotors(kChargeFloor, kChargePeak, progress, low_gain, high_gain, trigger_gain);
    }
    if (voice.phase == kManifestPhaseCooldown) {
      // Post-release EM field wind-down tracking falling 1->0 charge RTPC or 450 ms fallback.
      constexpr HapticFrame kCooldownPeak{0.14f, 0.20f, 0.09f, 0.09f};
      if (voice.has_charge) {
        const float level = ClampScale(voice.charge, 0.0f, 1.0f);
        if (level <= 0.005f) return {};
        return ToMotors({}, kCooldownPeak, level, low_gain, high_gain, trigger_gain);
      }
      if (elapsed >= kManifestCooldownFallbackMs) {
        voice = {};
        return {};
      }
      const float balance = static_cast<float>(elapsed) / static_cast<float>(kManifestCooldownFallbackMs);
      return ToMotors(kCooldownPeak, {}, balance, low_gain, high_gain, trigger_gain);
    }
    // Active phase (State 2): crisp 75 ms lock-in onset settling into held Shutdown-Neutraliser hum.
    const auto balance = static_cast<float>(std::min<std::uint64_t>(elapsed, shape.attack_ms)) / shape.attack_ms;
    return ToMotors(shape.onset, shape.sustain, balance, low_gain, high_gain, trigger_gain);
  }
  const auto duration = PulseDuration(voice.family, voice.size);
  if (!duration) {
    const auto balance = static_cast<float>(std::min<std::uint64_t>(elapsed, shape.attack_ms)) / shape.attack_ms;
    return ToMotors(shape.onset, shape.sustain, balance, low_gain, high_gain, trigger_gain);
  }
  if (elapsed >= duration) return {};
  const auto attack = shape.attack_ms * SizePercent(voice.size) / 100;
  if (elapsed < attack)
    return ToMotors({}, shape.onset, static_cast<float>(elapsed) / attack, low_gain, high_gain, trigger_gain);
  return ToMotors(shape.onset, {}, static_cast<float>(elapsed - attack) / (duration - attack),
                  low_gain, high_gain, trigger_gain);
}

HapticFrame ShipWeaponHaptics::Sample(std::uint64_t now, PendingCall pending, SeatEffects* seat, fx::Sources* sources) noexcept {
  if (!active_) return {};
  HapticFrame frame{};
  for (auto& actor : actors_) {
    if ((!seat && !actor.voice.active) || !actor.attached || (pending && pending(actor.object))) continue;
    if (seat) {
      for (const auto& shot : actor.motions) {
        if (shot.event && now >= shot.cue && now-shot.cue < 120)
          seat->weapons = std::max(seat->weapons, .85f*(1-(now-shot.cue)/120.0f));
      }
    }
    if (!actor.voice.active) continue;
    const auto family = actor.voice.family;
    const auto voice = SampleVoice(actor, now, ship_size_, scales_);
    frame = HapticMaximum(frame, voice);
    const bool weapon = family < ShipWeaponFamily::MiningLaser || family == ShipWeaponFamily::PointDefence;
    if (sources) {
      ShipWeaponCategoryScales raw{};
      raw.hull_size_scaling=scales_.hull_size_scaling;
      raw.trigger_strength=scales_.trigger_strength;
      sources->Add(2,weapon ? fx::Weapons : fx::Equipment,voice,SampleVoice(actor,now,ship_size_,raw));
    }
    if (seat) {
      auto& level = weapon ? seat->weapons : seat->equipment;
      level = std::max(level,HapticUnit(std::max(voice.low,voice.high)*1.6f));
    }
  }
  return frame;
}

ShipMotionDispatch ShipWeaponHaptics::DispatchMotion(std::uint64_t now, ShipMotionPost post,
                                                      PendingCall pending) noexcept {
  ShipMotionDispatch result{};
  if (!active_ || ClampScale(scales_.master_scale, 0.0f, 1.0f) <= 0.0f) return result;
  for (auto& actor : actors_) {
    for (auto& motion : actor.motions) {
      if (!motion.pending) continue;
      if (!post) { motion = {}; continue; }
      if (now < motion.cue) continue;
      const auto elapsed = now - motion.cue;
      if (elapsed >= kMotionExpiryMs) { motion = {}; continue; }
      // Pairing uses cue timestamps, independent of worker cadence.
      if (elapsed < kDuplicateMs || (pending && pending(actor.object))) continue;
      const auto submitted = post(motion.event,actor.object);
      if (submitted == ShipMotionResult::Deferred) continue;
      motion.pending = false;
      if (submitted == ShipMotionResult::Posted) {
        actor.owned_motion = true;
        ++result.posted;
      } else ++result.rejected;
    }
  }
  return result;
}
}  // namespace edtrace
