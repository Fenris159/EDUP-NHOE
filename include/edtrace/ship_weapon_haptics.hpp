#pragma once

#include "edtrace/haptics_config.hpp"
#include "edtrace/onfoot_haptics.hpp"
#include "edtrace/ship_weapon_routes.hpp"

#include <array>
#include <cstdint>

namespace edtrace {
enum class ShipMotionResult { Deferred, Posted, Rejected };
using ShipMotionPost = ShipMotionResult (*)(std::uint32_t event, std::uint64_t object) noexcept;
using ShipMotionCancel = bool (*)(std::uint64_t object) noexcept;
struct ShipMotionDispatch {
  unsigned posted = 0, rejected = 0;
};
struct ShipHullGain {
  float low = 1.0f;
  float high = 1.0f;
};

// Shared weapon-vs-ship-hull scaling curve (spaceship_size_self 2581544578).
ShipHullGain ShipWeaponHullScale(ShipWeaponSize size, float ship_size) noexcept;
// Identifies the 6 native Motion195 ship weapon SoundIDs (Cannons S/M/L/H,
// Railguns S/M, Imperial Hammer, Guardian Gauss & Shard). Non-weapon SoundIDs
// return false so engine/collision/SRV cues are never altered.
bool NativeWeaponMotionDefaultSize(std::uint32_t sound_id, ShipWeaponSize& size) noexcept;
// Lock-free audio-thread lookup and planar AkAudioBuffer scaler for native
// Motion195 ship weapon voices (both _lod0 native and _lod1 relinked).
ShipHullGain NativeWeaponMotionGain(std::uint32_t sound_id, std::uint64_t game_object_id) noexcept;
// Combined per-voice gain for any native Motion195 source: multiplies the
// configured [Native.Categories] scale by NativeWeaponMotionGain (hull scaling).
ShipHullGain NativeMotionEffectiveGain(std::uint32_t sound_id, std::uint64_t game_object_id) noexcept;
bool ScaleNativeWeaponMotionBuffer(float* samples, std::uint32_t channel_count,
                                   std::uint16_t max_frames, std::uint16_t valid_frames,
                                   std::uint32_t sound_id, std::uint64_t game_object_id) noexcept;
bool ScaleNativeMotionBuffer(float* samples, std::uint32_t channel_count,
                             std::uint16_t max_frames, std::uint16_t valid_frames,
                             std::uint32_t sound_id, std::uint64_t game_object_id) noexcept;
void ResetNativeWeaponMotionHullState() noexcept;

// Lock-free dynamic cue/RTPC discovery fed from Wwise GetIDFromString for
// data-driven Law & Disorder (4.5.0.0) modules whose OVL event strings live
// inside encrypted packages: FSD Destabiliser / Large Mine Launchers (Mine
// feel) and Manifest Scan Neutraliser (ChargedModuleActivation 3-phase
// Shutdown-Neutraliser-inspired EM counter-field).
struct DynamicShipCueStats {
  std::uint32_t registered_cues = 0;
  std::uint32_t registered_rtpcs = 0;
  std::uint32_t cue_overflows = 0;
  std::uint32_t rtpc_overflows = 0;
};
bool ShipBoostStart(std::uint32_t id) noexcept;
bool RegisterDynamicShipCueName(const char* name, std::uint32_t id) noexcept;
bool IsDynamicShipRtpc(std::uint32_t id) noexcept;
DynamicShipCueStats GetDynamicShipCueStats() noexcept;
void ResetDynamicShipCueRegistry() noexcept;

// Share the event ingress and output mixer with the on-foot effects. Ship
// ownership uses a fresh registration and an explicit player attachment.
class ShipWeaponHaptics {
 public:
  static bool Observes(OnFootInputKind kind, std::uint32_t id) noexcept;
  void SetActive(bool active) noexcept;
  void SetNativeMotionScaling(bool enabled) noexcept;
  void SetScales(const ShipWeaponCategoryScales& scales) noexcept;
  void ResetShipSize() noexcept;
  float ShipSize() const noexcept { return ship_size_; }
  void SetMotionCancel(ShipMotionCancel cancel) noexcept { cancel_motion_ = cancel; }
  void Accept(const OnFootInput& input, bool permitted, bool overlapping) noexcept;
  using PendingCall = bool (*)(std::uint64_t object) noexcept;
  ShipMotionDispatch DispatchMotion(std::uint64_t now, ShipMotionPost post, PendingCall pending) noexcept;
  HapticFrame Sample(std::uint64_t now, PendingCall pending = nullptr, SeatEffects* seat = nullptr, fx::Sources* sources = nullptr) noexcept;
  bool Overflowed() const noexcept { return overflowed_; }

 private:
  struct Voice {
    std::uint32_t group_id = 0;
    ShipWeaponFamily family = ShipWeaponFamily::Beam;
    ShipWeaponSize size = ShipWeaponSize::Medium;
    std::uint8_t phase = 0;
    std::uint64_t cue = 0, deadline = 0;
    bool active = false;
    bool fired = false;
    std::uint32_t event = 0, playing = 0;
    bool has_charge = false;
    float charge = 0.0f;
  };
  struct Actor {
    std::uint64_t object = 0;
    bool attached = false;
    bool owned_motion = false;
    std::uint64_t motion_quiet_until = 0;
    Voice voice{};
    struct Motion {
      std::uint32_t event = 0;
      std::uint64_t cue = 0;
      bool pending = false, native = false, paired = false;
      std::uint32_t source_event = 0, source_playing = 0;
    };
    std::array<Motion, 8> motions{};
  };
  Actor* Find(std::uint64_t object) noexcept;
  void CancelMotion(Actor& actor) noexcept;
  void Register(std::uint64_t object, Actor* existing) noexcept;
  static HapticFrame SampleVoice(Actor& actor, std::uint64_t now, float ship_size,
                                 const ShipWeaponCategoryScales& scales) noexcept;

  std::array<Actor, 1024> actors_{};
  bool active_ = false, overflowed_ = false, publish_native_scale_ = false;
  float ship_size_ = 0.0f;
  ShipWeaponCategoryScales scales_{};
  ShipMotionCancel cancel_motion_ = nullptr;
};
}  // namespace edtrace
