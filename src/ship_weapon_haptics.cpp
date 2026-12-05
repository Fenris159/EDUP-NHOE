#include "edtrace/ship_weapon_haptics.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace edtrace {
namespace {
constexpr std::uint32_t kAttachedToPlayer = 1497268741;
constexpr std::uint32_t kSpaceshipSizeSelf = 2581544578;
constexpr std::uint64_t kHeldTimeoutMs = 20000;
constexpr std::uint64_t kChaffTimeoutMs = 4000;
constexpr std::uint64_t kNeutraliserTimeoutMs = 8000;
constexpr std::uint64_t kDuplicateMs = 20;
constexpr std::uint64_t kMotionExpiryMs = 100;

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

struct Shape {
  std::uint32_t duration_ms, attack_ms;
  HapticFrame onset, sustain;
};
// The supplemental weapons use symmetric trigger kick. The firing cue does
// not identify a trigger, and the pulse follows the same envelope as the grips.
constexpr Shape kShapes[] = {
    {0, 60, {.15f,.25f,.25f,.25f}, {.09f,.15f,.12f,.12f}}, // Beam
    {76, 0, {.36f,.28f,.45f,.45f}, {}},                    // Multicannon
    {65, 0, {.10f,.32f,.30f,.30f}, {}},                    // Pulse laser
    {85, 0, {.15f,.35f,.35f,.35f}, {}},                    // Burst laser
    {135, 0, {.43f,.33f,.60f,.60f}, {}},                   // Plasma accelerator
    {70, 0, {.16f,.32f,.35f,.35f}, {}},                    // Plasma repeater
    {120, 24, {.33f,.25f,.40f,.40f}, {}},                  // Missile
    {195, 38, {.49f,.24f,.55f,.55f}, {}},                  // Torpedo
    {92, 0, {.28f,.23f,.45f,.45f}, {}},                    // Flak
    {105, 0, {.45f,.36f,.55f,.55f}, {}},                   // Fragment cannon
    {115, 18, {.23f,.15f,.30f,.30f}, {}},                  // Mine
    {0, 65, {.08f,.14f,.12f,.12f}, {.04f,.08f,.06f,.06f}}, // Mining laser
    {100, 14, {.27f,.23f,.40f,.40f}, {}},                  // Seismic charge launcher
    {220, 18, {.24f,.42f,.18f,.18f}, {}},                  // Heat Sink Launcher (cryo vent + canister eject)
    {240, 20, {.28f,.40f,.24f,.24f}, {}},                  // Caustic Sink Launcher (acid purge + eject)
    {0, 40, {.12f,.32f,.10f,.10f}, {.08f,.22f,.06f,.06f}}, // Chaff Launcher (held metallic foil burst)
    {320, 22, {.34f,.62f,.32f,.32f}, {}},                  // Electronic Countermeasure (EM shockwave)
    {0, 75, {.24f,.38f,.18f,.18f}, {.18f,.28f,.14f,.14f}}, // Shutdown Field / Thargoid Pulse Neutraliser
    {55, 0, {.10f,.24f}, {}},                              // Point Defence Turret (rapid hull chatter)
};
constexpr std::uint32_t kSizePercent[] = {65, 80, 100, 120, 140};
const Shape& Pattern(const ShipWeaponProfile& profile) noexcept {
  return kShapes[static_cast<std::size_t>(profile.family)];
}
std::uint32_t SizePercent(const ShipWeaponProfile& profile) noexcept {
  return kSizePercent[static_cast<std::size_t>(profile.size)];
}
std::uint64_t PulseDuration(const ShipWeaponProfile& profile) noexcept {
  return Pattern(profile).duration_ms * SizePercent(profile) / 100;
}
std::uint64_t HeldWatchdog(const ShipWeaponProfile& profile) noexcept {
  if (profile.family == ShipWeaponFamily::Chaff) return kChaffTimeoutMs;
  if (profile.family == ShipWeaponFamily::ShutdownNeutraliser) return kNeutraliserTimeoutMs;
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
ShipHullGain ShipHullScale(const ShipWeaponProfile& profile, float ship_size) noexcept {
  if (!std::isfinite(ship_size) || ship_size <= 0.5f) return {1.0f, 1.0f};
  const float hull = ClampScale(ship_size, 8.0f, 110.0f);
  switch (profile.family) {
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
    case ShipWeaponFamily::ShutdownNeutraliser: {
      // Ship-wide electromagnetic / power-grid discharge felt across the whole cockpit.
      const float r = 42.0f / hull;
      const float s = ClampScale(std::pow(r, 0.18f), 0.82f, 1.08f);
      return {s, s};
    }
    default:
      return ShipWeaponHullScale(profile.size, ship_size);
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
    case ShipWeaponFamily::ShutdownNeutraliser: return scales.ecm_and_neutraliser;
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

bool ShipWeaponHaptics::Observes(OnFootInputKind kind, std::uint32_t id) noexcept {
  switch (kind) {
    case OnFootInputKind::Register:
    case OnFootInputKind::Unregister:
      return true;
    case OnFootInputKind::Parameter:
      return id == kAttachedToPlayer || id == kSpaceshipSizeSelf;
    case OnFootInputKind::Post:
      return FindCue(id) || FindMotionLink(id);
    case OnFootInputKind::StopPlayedEvent: {
      if (FindMotionLink(id)) return true;
      const auto* cue = FindCue(id);
      return cue && cue->role == CueRole::Start && Pattern(*cue->profile).duration_ms == 0;
    }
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
      }
      return;
    case OnFootInputKind::Post:
      break;
    case OnFootInputKind::StopPlayedEvent:
      if (actor && input.result == 1 && input.playing) {
        if (actor->voice.event == input.id && actor->voice.playing == input.playing) actor->voice = {};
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
  const auto* cue = FindCue(input.id);
  if (!cue) return;
  const auto& profile = *cue->profile;
  if (cue->role == CueRole::Stop) {
    if (voice.profile == &profile) voice = {};
    return;
  }
  if (!active_ || !permitted || !actor->attached) return;
  const auto now = input.milliseconds;
  const auto span = PulseDuration(profile);
  const bool current = voice.profile == &profile && now < voice.deadline;
  if (!span && current && now >= voice.cue) {
    // A close/distant alias can change the playing instance while the same
    // beam holds. Update cancellation identity without replaying the onset.
    voice.event = input.id;
    voice.playing = input.playing;
    return;
  }
  if (current && (now < voice.cue || (voice.fired && now - voice.cue < kDuplicateMs))) return;
  if (profile.family == ShipWeaponFamily::Multicannon) {
    if (cue->role == CueRole::Start) {
      if (voice.profile != &profile) voice = {&profile, now, 0, false};
    } else if (voice.profile == &profile) {
      voice = {&profile, now, Deadline(now, span), true};
    }
    return;
  }
  voice = {&profile, now, Deadline(now, span ? span : HeldWatchdog(profile)), true, input.id, input.playing};
}

HapticFrame ShipWeaponHaptics::SampleVoice(Voice& voice, std::uint64_t now, float ship_size,
                                           const ShipWeaponCategoryScales& scales) noexcept {
  if (!voice.fired || now < voice.cue) return {};
  if (now >= voice.deadline) {
    if (voice.profile->family == ShipWeaponFamily::Multicannon) voice.fired = false;
    else voice = {};
    return {};
  }
  const auto& profile = *voice.profile;
  const float aspect_scale = ClampScale(FamilyAspectScale(profile.family, scales), 0.0f, 2.0f);
  const float master_scale = ClampScale(scales.master_scale, 0.0f, 1.0f);
  const float config_gain = aspect_scale * master_scale;
  if (config_gain <= 0.0f) return {};
  const auto& shape = Pattern(profile);
  const auto elapsed = now - voice.cue;
  const auto base_gain = SizePercent(profile) / 100.0f;
  const auto hull = scales.hull_size_scaling ? ShipHullScale(profile, ship_size) : ShipHullGain{1.0f, 1.0f};
  const auto low_gain = base_gain * hull.low * config_gain;
  const auto high_gain = base_gain * hull.high * config_gain;
  const auto trigger_gain = high_gain * (profile.family <= ShipWeaponFamily::MiningCharge
      ? ClampScale(scales.trigger_strength, 0.0f, 3.0f) : 1.0f);
  const auto duration = PulseDuration(profile);
  if (!duration) {
    const auto balance = static_cast<float>(std::min<std::uint64_t>(elapsed, shape.attack_ms)) / shape.attack_ms;
    return ToMotors(shape.onset, shape.sustain, balance, low_gain, high_gain, trigger_gain);
  }
  if (elapsed >= duration) return {};
  const auto attack = shape.attack_ms * SizePercent(profile) / 100;
  if (elapsed < attack)
    return ToMotors({}, shape.onset, static_cast<float>(elapsed) / attack, low_gain, high_gain, trigger_gain);
  return ToMotors(shape.onset, {}, static_cast<float>(elapsed - attack) / (duration - attack),
                  low_gain, high_gain, trigger_gain);
}

HapticFrame ShipWeaponHaptics::Sample(std::uint64_t now, PendingCall pending) noexcept {
  if (!active_) return {};
  HapticFrame frame{};
  for (auto& actor : actors_)
    if (actor.voice.profile && (!pending || !pending(actor.object)))
      frame = HapticMaximum(frame, SampleVoice(actor.voice, now, ship_size_, scales_));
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
