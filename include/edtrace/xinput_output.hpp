#pragma once
#include "edtrace/motor_dispatch.hpp"
#include "edtrace/haptic_frame.hpp"
#include "edtrace/runtime_targets.hpp"
#include <cstddef>
#include <cstdint>

namespace edtrace {
struct XInputOutputStats {
  DWORD error;
  bool installed;
  bool ready;
  std::uint64_t calls;
  std::uint64_t wwise_calls;
  std::uint64_t runtime_calls, runtime_nonzero_calls;
  DWORD runtime_last_result;
};
// Private to the DLL/helper. The caller resolves and verifies the game targets
// and that import and dynamic lookups match their expected output addresses.
// CrossOver may use distinct interop thunks; that profile binds only game slots.
DWORD XInputOutputStart(MotorBackend target, std::uintptr_t image, std::size_t image_size, bool verified,
                       MotorBackend dynamic_target = nullptr,
                       const MotorReturnRvas* return_rvas = nullptr,
                       std::uintptr_t import_slot_rva = 0,
                       std::uintptr_t wwise_slot_rva = 0) noexcept;
bool XInputOutputRefresh() noexcept;
#ifdef ED_CROSSOVER_COMPAT
void XInputOutputRequireScopedWwiseFrames() noexcept;
#endif
// gain_enabled includes the chosen haptic route's focus. Gamepad focus is
// passed separately so callers can keep gamepad output active during a focused
// VR session or quiet XInput fallback independently.
void XInputOutputSetReady(bool gain_enabled, bool controller_connected, bool gamepad_focused = true,
                         bool unique_gamepad = true, bool explicit_quiet = false) noexcept;
// Keep the verified authored writer quiet on both original and routed slots
// until native gain restoration completes. Other callers retain forwarding.
void XInputOutputBeginShutdown() noexcept;
DWORD XInputOutputServiceShutdown() noexcept;
// Call only once gain restoration and output binding restoration succeeded.
void XInputOutputEndShutdown() noexcept;
XInputOutputStats XInputOutputGetStats() noexcept;
MotorBackend XInputOutputNativeBackend() noexcept;
// Supplemental output is mixed per motor with the latest authored frame.
// ready=false removes only supplemental output. Global route cancellation
// uses SetReady and also discards cached authored motion.
void XInputOutputSetOnFootFrame(HapticFrame frame, bool ready) noexcept;
// Scales native Frontier Wwise rumble independently of added haptics (1.0 = unmodified).
void XInputOutputSetNativeStrength(float main_scale, float trigger_scale) noexcept;
}
