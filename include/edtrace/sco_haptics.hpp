#pragma once

#include "edtrace/haptic_frame.hpp"
#include "edtrace/haptics_config.hpp"
#include "edtrace/onfoot_haptics.hpp"
#include <cstdint>

namespace edtrace {

// Pure native Wwise SCO policy (zero Status.json file polling).
// Driven directly by EliteDangerous64.exe's SupercruiseAudioSelf hooks:
//   - Switch SCOBoost (1615599055): Idle (1874288895), Warmup (2077084437),
//     Engage (418248564), Disengage (2458256566) [0x14419806a..0x14419812c]
//   - Global RTPC Supercruise_SCOInterference (1582950663) [0x144198045]
//   - Cancellation on Unregister(emitter), hyperdrive_jump (1436387846),
//     supercruise_manual_exit (4169532219), and PlayerVesselShutdown = ShutDown.
class ScoHaptics {
 public:
  static bool Observes(OnFootInputKind kind, std::uint32_t id) noexcept;
  void SetActive(bool active) noexcept;
  void SetScales(const ScoCategoryScales& scales) noexcept { scales_ = scales; }
  void Accept(const OnFootInput& input, bool permitted = true) noexcept;
  void Reset() noexcept;
  HapticFrame Sample(std::uint64_t now, HapticFrame* raw_frame = nullptr) noexcept;

 private:
  enum class Phase : std::uint8_t { Idle, Active, Disengaging };
  enum class Pulse : std::uint8_t { None, Engage, Disengage };

  Phase phase_ = Phase::Idle;
  Pulse pulse_ = Pulse::None;
  std::uint64_t sco_object_ = 0;
  std::uint64_t pulse_start_ = 0;
  std::uint64_t active_start_ = 0;
  std::uint64_t active_deadline_ = 0;
  float interference_ = 0.0f;
  bool interference_percent_scale_ = false;
  bool active_ = false;
  ScoCategoryScales scales_{};
};

}  // namespace edtrace
