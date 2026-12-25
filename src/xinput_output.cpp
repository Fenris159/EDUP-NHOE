#include "edtrace/feedback_mix.hpp"
#include "edtrace/xinput_output.hpp"
#include "edtrace/motor_headroom.hpp"
#include "edtrace/motor_ownership.hpp"
#include "edtrace/gameinput_output.hpp"
#ifndef ED_CROSSOVER_COMPAT
#include "edtrace/dinput_ffb.hpp"
#include "edtrace/flight_stick.hpp"
#include "edtrace/steam_controller.hpp"
#endif
#include "edtrace/authored_triggers.hpp"
#include "MinHook.h"
#include "edtrace/output_slot_router.hpp"
#ifdef ED_CROSSOVER_COMPAT
#include "edtrace/mac_output.hpp"
#endif
#ifdef ED_VR_HAPTICS_MIRROR
#include "edtrace/vr_output.hpp"
#endif
#include <atomic>
#include <cmath>
#include <cstring>

namespace edtrace { namespace {
std::atomic<MotorBackend> original{nullptr};
#ifndef ED_CROSSOVER_COMPAT
std::atomic<MotorBackend> system_output{nullptr};
#endif
std::atomic<bool> installed{false}, ready{false};
bool shutdown_mute = false, wwise_original_active = false;
SRWLOCK original_slot_lock = SRWLOCK_INIT;
#ifdef ED_CROSSOVER_COMPAT
std::atomic<bool> require_scoped_wwise{false};
#endif
std::atomic<DWORD> error{ERROR_NOT_READY};
std::atomic<std::uint64_t> calls{0}, wwise_calls{0};
std::atomic<std::uint64_t> runtime_calls{0}, runtime_nonzero_calls{0};
std::atomic<DWORD> runtime_last_result{ERROR_NOT_READY};
std::uintptr_t main_image = 0;
std::size_t main_size = 0;
MotorReturnRvas active_return_rvas{};
#ifdef ED_CROSSOVER_COMPAT
constexpr bool use_slots = true;
#else
bool use_slots = false;
std::uintptr_t active_wwise_slot_rva = 0;
MotorBackend hooked_target_backend = nullptr;
#endif
thread_local bool selected_request_known = false;
thread_local XINPUT_VIBRATION selected_request{};
thread_local float selected_left = 0, selected_right = 0;
thread_local bool selected_override = false;
SRWLOCK mixer_lock = SRWLOCK_INIT;
XINPUT_VIBRATION authored_request{};
std::uint64_t authored_ms = 0;
float authored_left = 0, authored_right = 0;
HapticFrame onfoot_frame{};
#ifdef ED_CROSSOVER_COMPAT
std::uint64_t mixed_mac_generation=0;
#endif
bool gamepad_focused = true;
bool explicit_quiet_mode = false;
bool gain_active = false;
std::atomic<bool> fallback_active{false};
bool sampling = false;
routing::PulseWindow native_pulses;
std::atomic<float> native_main_scale{1.0f}, native_trigger_scale{1.0f};
std::atomic<bool> station_menu_muted{false};
std::atomic<bool> mute_menu_cameras_enabled{true};
std::atomic<CameraMuteMaskQuery> camera_mute_query{nullptr};
std::atomic<ComfortClock> comfort_clock{nullptr};
std::atomic<ComfortClock> authored_clock{nullptr};
// Standalone XInputOutput starts with comfort limiting disabled until runtime
// configuration applies [Comfort] from nhoe.ini via XInputOutputSetComfortConfig.
ComfortLimiter comfort_limiter{ComfortConfig{false, true, true, 0.85f, 0.32f, 0.18f, true}};
XINPUT_VIBRATION last_dispatched_main{};
float last_dispatched_left = 0, last_dispatched_right = 0;
bool last_dispatched_valid = false;
bool comfort_config_dirty = false;
bool last_mixed_menu_muted = false;

std::uint64_t ComfortNowMs() noexcept {
  const auto fn = comfort_clock.load(std::memory_order_acquire);
  return fn ? fn() : GetTickCount64();
}
std::uint64_t AuthoredNowMs() noexcept {
  const auto fn = authored_clock.load(std::memory_order_acquire);
  return fn ? fn() : GetTickCount64();
}
bool CameraMuted() noexcept {
  if (!mute_menu_cameras_enabled.load(std::memory_order_acquire)) return false;
  if (station_menu_muted.load(std::memory_order_acquire)) return true;
  const auto query = camera_mute_query.load(std::memory_order_acquire);
  return query && query() != 0u;
}

bool EffectiveMenuMuted() noexcept {
  const bool camera=CameraMuted();
  routing::camera_muted.store(camera);
  return camera || routing::paused;
}

WORD Word(float value) noexcept { return static_cast<WORD>(HapticUnit(value) * 65535.0f); }
WORD ScaleWord(WORD value, float scale) noexcept {
  if (scale == 1.0f) return value;
  if (!std::isfinite(scale) || scale <= 0.0f) return 0;
  const float scaled = static_cast<float>(value) * scale;
  return scaled >= 65535.0f ? 65535 : static_cast<WORD>(scaled + 0.5f);
}
struct Mixed { XINPUT_VIBRATION main{}; float left = 0, right = 0; bool override_output = false; };
Mixed Mix(std::uint64_t now_ms, bool menu_muted) noexcept {
  if (menu_muted) {
    comfort_limiter.Reset();
    const bool native_modified = authored_request.wLeftMotorSpeed != 0 ||
                                 authored_request.wRightMotorSpeed != 0 ||
                                 authored_left > 0.0f || authored_right > 0.0f;
    return {{0, 0}, 0.0f, 0.0f, HapticNonzero(onfoot_frame) || native_modified};
  }
  const float main_scale = native_main_scale.load(std::memory_order_acquire);
  const float trigger_scale = native_trigger_scale.load(std::memory_order_acquire);
  const WORD authored_low = ScaleWord(authored_request.wLeftMotorSpeed, main_scale);
  const WORD authored_high = ScaleWord(authored_request.wRightMotorSpeed, main_scale);
  const float authored_l = trigger_scale == 1.0f ? HapticUnit(authored_left) : HapticUnit(authored_left * trigger_scale);
  const float authored_r = trigger_scale == 1.0f ? HapticUnit(authored_right) : HapticUnit(authored_right * trigger_scale);
  const WORD low = Word(onfoot_frame.low), high = Word(onfoot_frame.high);
  const WORD raw_low = low > authored_low ? low : authored_low;
  const WORD raw_high = high > authored_high ? high : authored_high;
  const float raw_l = HapticUnit(onfoot_frame.left) > authored_l ? HapticUnit(onfoot_frame.left) : authored_l;
  const float raw_r = HapticUnit(onfoot_frame.right) > authored_r ? HapticUnit(onfoot_frame.right) : authored_r;
  WORD out_low = raw_low;
  WORD out_high = raw_high;
  float out_l = raw_l;
  float out_r = raw_r;
  if (comfort_limiter.Enabled()) {
    const HapticFrame authored_f{
        static_cast<float>(authored_low) / 65535.0f,
        static_cast<float>(authored_high) / 65535.0f,
        authored_l,
        authored_r,
    };
    const HapticFrame limited = comfort_limiter.Apply(authored_f, onfoot_frame, now_ms);
    const float raw_low_f = static_cast<float>(raw_low) / 65535.0f;
    const float raw_high_f = static_cast<float>(raw_high) / 65535.0f;
    out_low = limited.low < raw_low_f - 1e-6f ? Word(limited.low) : raw_low;
    out_high = limited.high < raw_high_f - 1e-6f ? Word(limited.high) : raw_high;
    out_l = limited.left;
    out_r = limited.right;
  }
  const bool native_modified = out_low != authored_request.wLeftMotorSpeed ||
                               out_high != authored_request.wRightMotorSpeed;
  return {{out_low, out_high}, out_l, out_r, HapticNonzero(onfoot_frame) || native_modified};
}

// Slot 1 can also be used by unrelated callers. Serialize its native writes
// separately from mixing so only the latest successful writer owns a stop.
DWORD ForwardOriginal(DWORD index, XINPUT_VIBRATION* vibration, bool authored) noexcept {
  const auto incoming = GetLastError();
  if (index == 1) AcquireSRWLockExclusive(&original_slot_lock);
  XINPUT_VIBRATION value{}; SIZE_T count = 0;
  const bool active = authored && vibration &&
    ReadProcessMemory(GetCurrentProcess(),vibration,&value,sizeof(value),&count) && count == sizeof(value) &&
    (value.wLeftMotorSpeed || value.wRightMotorSpeed);
  SetLastError(incoming);
  const auto result = original.load(std::memory_order_acquire)(index,vibration);
  const auto outgoing = GetLastError();
  if (index == 1) {
    if (result == ERROR_SUCCESS) wwise_original_active = active;
    ReleaseSRWLockExclusive(&original_slot_lock);
  }
  SetLastError(outgoing); return result;
}
DWORD WINAPI UnownedOriginal(DWORD index, XINPUT_VIBRATION* vibration) noexcept {
  return ForwardOriginal(index,vibration,false);
}
DWORD WINAPI AuthoredOriginal(DWORD index, XINPUT_VIBRATION* vibration) noexcept {
  return ForwardOriginal(index,vibration,true);
}
bool FallbackStopSettled(DWORD result) noexcept {
  return result == ERROR_SUCCESS || result == ERROR_DEVICE_NOT_CONNECTED;
}
DWORD ClearFallbackSlot0Locked() noexcept {
  if (!fallback_active.load(std::memory_order_acquire)) return ERROR_SUCCESS;
  const auto fn = XInputOutputNativeBackend();
  if (!fn) {
    fallback_active.store(false, std::memory_order_release);
    return ERROR_SUCCESS;
  }
  XINPUT_VIBRATION zero{};
  const DWORD result = fn(0, &zero);
  if (FallbackStopSettled(result)) fallback_active.store(false, std::memory_order_release);
  return result;
}
DWORD WINAPI ClearFallbackSlot0Callback(DWORD, XINPUT_VIBRATION*) noexcept {
  AcquireSRWLockExclusive(&original_slot_lock);
  const DWORD result = ClearFallbackSlot0Locked();
  ReleaseSRWLockExclusive(&original_slot_lock);
  return result;
}
DWORD ServiceShutdown() noexcept {
  auto outgoing = GetLastError();
  AcquireSRWLockExclusive(&original_slot_lock);
  DWORD result = ERROR_SUCCESS;
  if (wwise_original_active && original.load(std::memory_order_acquire)) {
    XINPUT_VIBRATION zero{};
    result = original.load(std::memory_order_acquire)(1,&zero);
    outgoing = GetLastError();
    if (result == ERROR_SUCCESS) wwise_original_active = false;
  }
  const DWORD slot0_result = ClearFallbackSlot0Locked();
  if (result == ERROR_SUCCESS && !FallbackStopSettled(slot0_result)) {
    result = slot0_result;
    outgoing = GetLastError();
  }
  ReleaseSRWLockExclusive(&original_slot_lock);
  SetLastError(outgoing); return result;
}

#ifndef ED_CROSSOVER_COMPAT
// Protected by mixer_lock. Push changes immediately and refresh sustained effects on the control tick.
SteamControllerOutput* steam_pad = nullptr;
void PublishSteam(HapticFrame frame) {
  if (steam_pad) steam_pad->Apply(routing::PadOutput(frame, steam_pad->MotorMask(), routing::pad_levels,
                                                   routing::pad_main, routing::pad_triggers), 100);
}
#endif

DWORD WINAPI SelectedOutput(DWORD index, XINPUT_VIBRATION* vibration) noexcept {
  const DWORD incoming = GetLastError();
  if (selected_request_known) {
    const HapticFrame frame{
        selected_request.wLeftMotorSpeed / 65535.0f,
        selected_request.wRightMotorSpeed / 65535.0f,
        selected_left,
        selected_right,
    };
#ifdef ED_CROSSOVER_COMPAT
    if(index==0&&MacOutputSubmit(frame)) {
      AcquireSRWLockExclusive(&original_slot_lock);
      ClearFallbackSlot0Locked();
      ReleaseSRWLockExclusive(&original_slot_lock);
      SetLastError(incoming);return ERROR_SUCCESS;
    }
#endif
#ifdef ED_VR_HAPTICS_MIRROR
    VrOutputPublish(frame);
#endif
    if (index == 0) {
      if (!routing::enabled.load()) GameInputOutputPublishFfb(frame);
#ifndef ED_CROSSOVER_COMPAT
      if (!routing::enabled.load()) { DInputFfbPublish(frame); FlightStickPublish(frame); PublishSteam(frame); }
#endif
    }
    // Independent outputs consume the unattenuated frame. GameInputOutputSubmit
    // and the XInput fallback below apply per-pad strength, trigger, and motor levels.
    if (index == 0 && sampling) { SetLastError(incoming); return ERROR_SUCCESS; }
    const auto outcome = GameInputOutputSubmit(index, selected_request, selected_left, selected_right);
    if (outcome != GameInputSubmission::NativeFallback) {
      // Stop any previously active slot-0 XInput fallback regardless of which
      // XInput slot the incoming GameInput/Elite device reports.
      if (index == 0) {
        AcquireSRWLockExclusive(&original_slot_lock);
        ClearFallbackSlot0Locked();
        ReleaseSRWLockExclusive(&original_slot_lock);
      }
      // SetRumbleState is void: this is accepted submission/quieting, not a
      // fabricated claim that a native XInput call reached physical motors.
      SetLastError(incoming); return ERROR_SUCCESS;
    }
    if (index == 0 && !gamepad_focused) {
      AcquireSRWLockExclusive(&original_slot_lock);
      ClearFallbackSlot0Locked();
      ReleaseSRWLockExclusive(&original_slot_lock);
      SetLastError(incoming); return ERROR_SUCCESS;
    }
  }
  if (selected_request_known && index == 0) {
    // Serialize slot-0 native writes and fallback_active updates with ServiceShutdown()
    // under original_slot_lock so an in-flight nonzero write can never outrace shutdown's zero.
    AcquireSRWLockExclusive(&original_slot_lock);
    const int mode = routing::context;
    const bool adjusted = routing::pad_main != 1 || routing::pad_triggers != 1 ||
                          routing::pad_levels.gain(mode, 0) != 1 ||
                          routing::pad_levels.gain(mode, 1) != 1 ||
                          selected_left > 0 || selected_right > 0;
    XINPUT_VIBRATION fallback = selected_request;
    if (adjusted) {
      // Generated effects already provide their two-motor envelope. Fold in
      // independent Wwise triggers without boosting a paired grip a second time.
      const float scale = native_trigger_scale.load(std::memory_order_acquire);
      const auto out = routing::PadOutput(
          {selected_request.wLeftMotorSpeed / 65535.f, selected_request.wRightMotorSpeed / 65535.f,
           onfoot_frame.low > 0 ? std::min(selected_left, authored_left * scale) : selected_left,
           onfoot_frame.high > 0 ? std::min(selected_right, authored_right * scale) : selected_right},
          3, routing::pad_levels, routing::pad_main, routing::pad_triggers);
      fallback = {Word(out.low), Word(out.high)};
    }
    SetLastError(incoming);
    const DWORD result = XInputOutputNativeBackend()(index, selected_override || adjusted ? &fallback : vibration);
    const DWORD outgoing = GetLastError();
    const bool nonzero = fallback.wLeftMotorSpeed || fallback.wRightMotorSpeed;
    if (result == ERROR_SUCCESS) fallback_active.store(nonzero, std::memory_order_release);
    else if (!nonzero && result == ERROR_DEVICE_NOT_CONNECTED) fallback_active.store(false, std::memory_order_release);
    ReleaseSRWLockExclusive(&original_slot_lock);
    SetLastError(outgoing);
    return result;
  }
  SetLastError(incoming);
  return XInputOutputNativeBackend()(index, selected_override ? &selected_request : vibration);
}

DWORD WINAPI Output(DWORD index, XINPUT_VIBRATION* vibration) noexcept {
  const DWORD incoming = GetLastError();
  const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  // GameInput has an asynchronous XInput provider. Its own output must reach
  // the original function without looping back or releasing Wwise's lease.
  if (GameInputOutputOwnsCaller(caller)) {
    XINPUT_VIBRATION value{}; SIZE_T count = 0;
    const bool known = vibration && ReadProcessMemory(GetCurrentProcess(), vibration, &value, sizeof(value), &count) && count == sizeof(value);
    SetLastError(incoming);
    const DWORD result = UnownedOriginal(index, vibration);
    const DWORD outgoing = GetLastError();
    runtime_calls.fetch_add(1, std::memory_order_relaxed);
    if (known && (value.wLeftMotorSpeed || value.wRightMotorSpeed)) runtime_nonzero_calls.fetch_add(1, std::memory_order_relaxed);
    runtime_last_result.store(result, std::memory_order_relaxed);
    SetLastError(outgoing); return result;
  }
  const bool inside = caller >= main_image && caller - main_image < main_size;
  const auto writer = Classify(true, inside, inside ? caller - main_image : 0, active_return_rvas);
  calls.fetch_add(1, std::memory_order_relaxed);
  if (writer == Writer::WwiseShared || writer == Writer::WwiseTerminationRetry)
    wwise_calls.fetch_add(1, std::memory_order_relaxed);
  XINPUT_VIBRATION snapshot{};
  SIZE_T bytes = 0;
  bool known = vibration && ReadProcessMemory(GetCurrentProcess(), vibration, &snapshot, sizeof(snapshot), &bytes) && bytes == sizeof(snapshot);
  const bool wwise = writer == Writer::WwiseShared || writer == Writer::WwiseTerminationRetry;
#ifdef ED_CROSSOVER_COMPAT
  XINPUT_VIBRATION quiet{};
  // The game may lose the frame-slot cap while the gain worker is still
  // restoring gain. Quiet any unscoped request that could carry motor output.
  if (wwise && require_scoped_wwise.load(std::memory_order_acquire) && !MotorSenderScope::Engaged() &&
      (!known || snapshot.wLeftMotorSpeed || snapshot.wRightMotorSpeed)) {
    snapshot = quiet;
    vibration = &quiet;
    known = true;
  }
#endif
  // Keep mixer updates and their backend submissions in one order. In
  // particular a delayed supplemental expiry cannot overtake an authored stop.
  if (wwise) AcquireSRWLockExclusive(&mixer_lock);
  if (wwise && shutdown_mute && (index == 0 || index == 1)) {
    // Muting discards the late request. Only retry a stop for a slot-1
    // command still owned by Wwise; another observed writer keeps its output.
    SetLastError(incoming);
    const auto result = index == 1 ? ServiceShutdown() : ERROR_SUCCESS;
    const auto outgoing = index == 1 && result != ERROR_SUCCESS ? GetLastError() : incoming;
    ReleaseSRWLockExclusive(&mixer_lock);
    SetLastError(outgoing);
    return result;
  }
  const bool enabled = ready.load(std::memory_order_acquire);
  if (wwise && RoutedIndex(true,writer,index) == 0 && (enabled || routing::seat_enabled.load(std::memory_order_relaxed))) {
    const auto grip = known && writer == Writer::WwiseShared && !EffectiveMenuMuted()
        ? std::max(snapshot.wLeftMotorSpeed,snapshot.wRightMotorSpeed) / 65535.f : 0.f;
    const auto time=GetTickCount64();
    if (grip>routing::seat_grip.Read(time,0)) routing::seat_onset.Record(time,grip);
    routing::seat_grip.Record(time, grip, true);
  }
  const bool nonzero = known && (snapshot.wLeftMotorSpeed || snapshot.wRightMotorSpeed);
  if (wwise && known && !enabled &&
      (!gamepad_focused || explicit_quiet_mode || (gain_active && nonzero)) &&
      RoutedIndex(true, writer, index) == 0) {
    ReleaseSRWLockExclusive(&mixer_lock); SetLastError(incoming); return ERROR_SUCCESS;
  }
  const bool saved_known = selected_request_known, saved_override = selected_override; const auto saved_request = selected_request;
  const float saved_left = selected_left, saved_right = selected_right;
  const auto trigger_frame = AuthoredTriggersCurrentFrame();
  Mixed mixed{snapshot, trigger_frame.valid ? trigger_frame.left : 0, trigger_frame.valid ? trigger_frame.right : 0, false};
  const bool managed = wwise && enabled && RoutedIndex(enabled,writer,index) == 0;
  if (managed && known) {
    // Preserve Frontier's native <= 0.05 converter noise floor so distant
    // sub-cutoff ambient/exterior NPC bleed stays silent when docked.
    const bool menu_muted = EffectiveMenuMuted();
    authored_request = snapshot;
    authored_ms = AuthoredNowMs();
    authored_left = mixed.left; authored_right = mixed.right;
    mixed = Mix(ComfortNowMs(), menu_muted);
    if (menu_muted) native_pulses={};
    else if (routing::enabled.load(std::memory_order_relaxed) || routing::vr_custom.load(std::memory_order_relaxed)) {
      const auto main=native_main_scale.load();
      const auto trigger=native_trigger_scale.load();
      native_pulses.Record({std::min(ScaleWord(snapshot.wLeftMotorSpeed,main),mixed.main.wLeftMotorSpeed)/65535.f,
                            std::min(ScaleWord(snapshot.wRightMotorSpeed,main),mixed.main.wRightMotorSpeed)/65535.f,
                            std::min(authored_left*trigger,mixed.left),std::min(authored_right*trigger,mixed.right)},
                           GetTickCount64());
    }
    last_mixed_menu_muted = menu_muted;
    last_dispatched_main = mixed.main;
    last_dispatched_left = mixed.left;
    last_dispatched_right = mixed.right;
    last_dispatched_valid = true;
    comfort_config_dirty = false;
  }
  selected_request_known = known; selected_request = mixed.main; selected_left = mixed.left; selected_right = mixed.right;
  selected_override = managed && known && mixed.override_output;
  const bool trigger_active = managed && (mixed.left > 0 || mixed.right > 0);
  SetLastError(incoming);
  const auto dispatched = DispatchOwnedMotor(managed ? &SelectedOutput : (wwise ? &AuthoredOriginal : &UnownedOriginal), enabled, enabled,
                                        writer, index, vibration, known, managed && known ? mixed.main : snapshot, nullptr, nullptr, trigger_active);
  const auto result = dispatched.result;
  const DWORD outgoing = GetLastError();
  selected_request_known = saved_known; selected_request = saved_request; selected_override = saved_override;
  selected_left = saved_left; selected_right = saved_right;
  if (wwise) ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(outgoing); return result;
}
}}

namespace edtrace {
#ifdef ED_CROSSOVER_COMPAT
void XInputOutputRequireScopedWwiseFrames() noexcept {
  require_scoped_wwise.store(true,std::memory_order_release);
}
#endif
DWORD XInputOutputStart(MotorBackend target, std::uintptr_t image, std::size_t size, bool verified,
                        MotorBackend dynamic_target, const MotorReturnRvas* return_rvas,
                        std::uintptr_t import_slot_rva, std::uintptr_t wwise_slot_rva) noexcept {
  const MotorReturnRvas resolved_returns = return_rvas ? *return_rvas : MotorReturnRvas{};
  const auto max_return_rva = resolved_returns.MaxReturnRva();
  if (!verified || !image || !max_return_rva || size <= max_return_rva || !target) return ERROR_REVISION_MISMATCH;
  if (original.load()) return ERROR_ALREADY_INITIALIZED;
  shutdown_mute = wwise_original_active = false;
  AcquireSRWLockExclusive(&mixer_lock);
  comfort_limiter.Reset();
  station_menu_muted.store(false, std::memory_order_release);
  mute_menu_cameras_enabled.store(comfort_limiter.MuteMenuCameras(), std::memory_order_release);
  last_mixed_menu_muted = false;
  last_dispatched_main = {}; last_dispatched_left = 0; last_dispatched_right = 0;
  last_dispatched_valid = false;
  comfort_config_dirty = false;
  ReleaseSRWLockExclusive(&mixer_lock);
  main_image = image; main_size = size;
  active_return_rvas = resolved_returns;
#ifndef ED_CROSSOVER_COMPAT
  use_slots = dynamic_target != nullptr;
  // Keep the game's import for pass-through calls. Our own rumble and stops use System32.
  system_output.store(dynamic_target, std::memory_order_release);
#endif
  // Capture the game caller before either verified XInput entry point forwards it.
  if (use_slots) {
    original.store(target, std::memory_order_release);
    const DWORD result = OutputSlotsStart(image, size, verified, target, dynamic_target ? dynamic_target : target, &Output,
                                          import_slot_rva ? import_slot_rva : kMotorImportSlotRva,
                                          wwise_slot_rva ? wwise_slot_rva : kMotorWwiseSlotRva);
    error.store(result);
    installed.store(result == ERROR_SUCCESS, std::memory_order_release);
    return result;
  }
#ifndef ED_CROSSOVER_COMPAT
  if (wwise_slot_rva && (wwise_slot_rva % alignof(void*) || wwise_slot_rva > size - sizeof(void*))) {
    error.store(ERROR_REVISION_MISMATCH); return ERROR_REVISION_MISMATCH;
  }
  active_wwise_slot_rva = wwise_slot_rva;
  hooked_target_backend = target;
  const auto initialization = MH_Initialize();
  if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED) return ERROR_NOT_SUPPORTED;
  void* trampoline = nullptr;
  if (MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&Output), &trampoline) != MH_OK) return ERROR_NOT_SUPPORTED;
  MotorBackend function = nullptr;
  static_assert(sizeof(function) == sizeof(trampoline));
  std::memcpy(&function, &trampoline, sizeof(function));
  original.store(function, std::memory_order_release);
  if (MH_EnableHook(reinterpret_cast<void*>(target)) != MH_OK) {
    error.store(ERROR_NOT_SUPPORTED); return ERROR_NOT_SUPPORTED;
  }
  installed.store(true, std::memory_order_release); error.store(ERROR_SUCCESS);
  return ERROR_SUCCESS;
#endif
}
bool XInputOutputRefresh() noexcept {
  if (!installed.load(std::memory_order_acquire)) return false;
  if (use_slots) {
    const bool result = OutputSlotsRefresh(); error.store(OutputSlotsError()); return result;
  }
#ifndef ED_CROSSOVER_COMPAT
  if (!active_wwise_slot_rva) return true;
  MotorBackend dynamic_slot = nullptr;
  SIZE_T copied = 0;
  if (!ReadProcessMemory(GetCurrentProcess(),
                         reinterpret_cast<const void*>(main_image + active_wwise_slot_rva),
                         &dynamic_slot, sizeof(dynamic_slot), &copied) ||
      copied != sizeof(dynamic_slot)) {
    error.store(ERROR_NOACCESS);
    return false;
  }
  // Wwise populates its dynamic XInputSetState slot on sink Init and clears it
  // on Term. If it bound a different XInput DLL than our hooked export, leave
  // restoration inactive rather than letting authored writes bypass routing.
  if (dynamic_slot != nullptr && dynamic_slot != hooked_target_backend) {
    error.store(ERROR_INVALID_FUNCTION);
    return false;
  }
  error.store(ERROR_SUCCESS);
  return true;
#endif
}
void XInputOutputSetReady(bool gain_enabled, bool controller_connected, bool focused, bool unique_gamepad,
                          bool explicit_quiet, bool allow_auto_rumble) noexcept {
  const DWORD incoming = GetLastError();
  AcquireSRWLockExclusive(&mixer_lock);
  const bool base_ready = installed.load(std::memory_order_acquire) && gain_enabled &&
                          (!use_slots || OutputSlotsReady());
  gamepad_focused = focused;
  explicit_quiet_mode = explicit_quiet;
  gain_active = base_ready;
#ifdef ED_CROSSOVER_COMPAT
  MacOutputSelect(base_ready && controller_connected && focused && unique_gamepad);
  const auto generation=MacOutputGetStats().generation;
  if(mixed_mac_generation!=generation) {
    mixed_mac_generation=generation;
    authored_request={};authored_left=0;authored_right=0;onfoot_frame={};
    comfort_limiter.Reset();
    last_dispatched_main={};last_dispatched_left=0;last_dispatched_right=0;last_dispatched_valid=false;
  }
  const bool mac_owned=MacOutputBlocksFallback();
  // Backend handoff and output submissions share the mixer's order. Native
  // Core Haptics must stop (or expire) before either fallback can resume.
  const bool gi_active = GameInputOutputPoll(base_ready && (controller_connected || explicit_quiet) && !mac_owned, focused);
  const bool enabled = base_ready && (controller_connected || gi_active);
  if(mac_owned&&fallback_active.load(std::memory_order_acquire)) {
    AcquireSRWLockExclusive(&original_slot_lock);
    ClearFallbackSlot0Locked();
    ReleaseSRWLockExclusive(&original_slot_lock);
  }
#else
  (void)unique_gamepad;
  const bool enabled = base_ready && controller_connected;
#endif
  ready.store(enabled, std::memory_order_release);
  if (!enabled || !focused) {
    native_pulses={};
    comfort_limiter.Reset();
    last_dispatched_main = {}; last_dispatched_left = 0; last_dispatched_right = 0;
    last_dispatched_valid = false;
    last_mixed_menu_muted = false;
    comfort_config_dirty = false;
  }
  if (!enabled) { authored_request = {}; authored_left = 0; authored_right = 0; onfoot_frame = {}; }
  // In forced XInput mode the game owns slot zero even while the installer has focus.
  const auto gameinput = GameInputOutputGetStats();
  const bool sample = routing::Pulsing("auto") && !explicit_quiet && unique_gamepad && controller_connected &&
                      !shutdown_mute && installed.load() &&
                      (!allow_auto_rumble || !gameinput.initialized || gameinput.matches != 1);
  if (sample) {
    const auto frame = routing::pulse.Pad(3);
    XINPUT_VIBRATION pulse{Word(frame.low), Word(frame.high)};
    AcquireSRWLockExclusive(&original_slot_lock);
    if (XInputOutputNativeBackend()(0,&pulse) == ERROR_SUCCESS) fallback_active.store(true);
    ReleaseSRWLockExclusive(&original_slot_lock);
  } else if ((!enabled || !focused || sampling) && fallback_active.load(std::memory_order_acquire)) {
    XINPUT_VIBRATION zero{};
    DispatchOwnedMotor(&ClearFallbackSlot0Callback, true, true, Writer::OnFoot, 0, &zero, true, zero);
  }
  sampling = sample;
  ReleaseSRWLockExclusive(&mixer_lock); SetLastError(incoming);
}
void XInputOutputMixRoutes(bool active, std::string_view gi_id, std::string_view di_id) noexcept {
  AcquireSRWLockExclusive(&mixer_lock);
  const float scale = native_main_scale.load();
  const float triggers = native_trigger_scale.load();
  const HapticFrame native{ScaleWord(authored_request.wLeftMotorSpeed,scale)/65535.f,
                           ScaleWord(authored_request.wRightMotorSpeed,scale)/65535.f,
                           HapticUnit(authored_left*triggers), HapticUnit(authored_right*triggers)};
  const HapticFrame ceiling{last_dispatched_main.wLeftMotorSpeed/65535.f,
                            last_dispatched_main.wRightMotorSpeed/65535.f,
                            last_dispatched_left,last_dispatched_right};
  const bool fresh = (comfort_clock.load(std::memory_order_acquire) && !authored_clock.load(std::memory_order_acquire)) ||
                     FfbSourceFresh(true, AuthoredNowMs(), authored_ms);
  const bool valid = active && (last_dispatched_valid || (ready.load() && routing::HasOverrides())) && !EffectiveMenuMuted();
  if (!valid || routing::paused || !fresh) native_pulses={};
  const auto current=fresh ? native : HapticFrame{};
  const auto captured=native_pulses.Take(current,GetTickCount64());
  const HapticFrame missed{captured.low>current.low ? captured.low : 0, captured.high>current.high ? captured.high : 0,
                           captured.left>current.left ? captured.left : 0, captured.right>current.right ? captured.right : 0};
  const auto raw=fresh ? HapticMaximum({authored_request.wLeftMotorSpeed/65535.f,authored_request.wRightMotorSpeed/65535.f,
                                        authored_left,authored_right},missed) : HapticFrame{};
  routing::Mix(captured,HapticMaximum(ceiling,missed),valid,&comfort_limiter.Config(),ComfortNowMs(),&raw,scale);
#ifndef ED_CROSSOVER_COMPAT
  if (!gi_id.empty()) GameInputOutputPublishFfb(routing::For(gi_id));
  if (!di_id.empty()) DInputFfbPublish(routing::For(di_id));
#else
  (void)gi_id;
  (void)di_id;
#endif
  ReleaseSRWLockExclusive(&mixer_lock);
}
void XInputOutputBeginShutdown() noexcept {
  const auto incoming = GetLastError();
  AcquireSRWLockExclusive(&mixer_lock);
  shutdown_mute = true;
  ServiceShutdown();
  ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(incoming);
}
DWORD XInputOutputServiceShutdown() noexcept {
  const auto incoming = GetLastError();
  const auto result = ServiceShutdown();
  SetLastError(incoming); return result;
}
void XInputOutputEndShutdown() noexcept {
  const auto incoming = GetLastError();
  AcquireSRWLockExclusive(&mixer_lock);
  shutdown_mute = false;
  ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(incoming);
}
XInputOutputStats XInputOutputGetStats() noexcept {
  return {error.load(), installed.load(std::memory_order_acquire), ready.load(std::memory_order_acquire), calls.load(), wwise_calls.load(),
          runtime_calls.load(), runtime_nonzero_calls.load(), runtime_last_result.load()};
}
static HapticFrame LastMixLocked() noexcept {
  return last_dispatched_valid && ready.load() ?
      HapticFrame{last_dispatched_main.wLeftMotorSpeed/65535.f, last_dispatched_main.wRightMotorSpeed/65535.f,
                  last_dispatched_left,last_dispatched_right} : HapticFrame{};
}
#ifndef ED_CROSSOVER_COMPAT
void XInputOutputRefreshSteam(SteamControllerOutput* pad) noexcept {
  AcquireSRWLockExclusive(&mixer_lock);
  if (steam_pad && !pad) steam_pad->Apply({}, 0);
  steam_pad = pad;
  if (pad) PublishSteam(LastMixLocked());
  ReleaseSRWLockExclusive(&mixer_lock);
}
#endif
HapticFrame XInputOutputLastMix() noexcept {
  AcquireSRWLockShared(&mixer_lock);
  auto frame = LastMixLocked();
  if (!routing::enabled.load(std::memory_order_relaxed) &&
      (routing::pad_main != 1 || routing::pad_triggers != 1 || routing::track_motors)) {
    frame = routing::PadOutput(frame, 15, routing::pad_levels, routing::pad_main, routing::pad_triggers);
  }
  ReleaseSRWLockShared(&mixer_lock);
  return frame;
}
void XInputOutputSetPadTuning(const MotorLevels& levels, float main, float triggers) noexcept {
  AcquireSRWLockExclusive(&mixer_lock);
  if (routing::pad_main!=main || routing::pad_triggers!=triggers || routing::pad_levels.activity!=levels.activity) {
    routing::pad_levels=levels;
    routing::pad_main=main;
    routing::pad_triggers=triggers;
    last_dispatched_valid=false;
    comfort_config_dirty=true;
  }
  ReleaseSRWLockExclusive(&mixer_lock);
}
MotorBackend XInputOutputNativeBackend() noexcept {
#ifndef ED_CROSSOVER_COMPAT
  if (const auto system = system_output.load(std::memory_order_acquire)) return system;
#endif
  return original.load(std::memory_order_acquire);
}
void XInputOutputSetOnFootFrame(HapticFrame frame, bool active) noexcept {
  const DWORD incoming = GetLastError();
  if (!installed.load(std::memory_order_acquire)) return;
  AcquireSRWLockExclusive(&mixer_lock);
  const bool route_ready = ready.load(std::memory_order_acquire);
  active = active && route_ready;
  const bool previous = HapticNonzero(onfoot_frame);
  onfoot_frame = active ? HapticScale(frame, 1) : HapticFrame{};
  // Supplemental disable/fault removes only its contribution. Global route
  // cancellation clears authored state in SetReady under this same lock.
  const bool current = HapticNonzero(onfoot_frame);
  const bool menu_muted = EffectiveMenuMuted();
  const bool mute_changed = route_ready && (menu_muted != last_mixed_menu_muted);
  const bool authored_active = authored_request.wLeftMotorSpeed || authored_request.wRightMotorSpeed ||
                               authored_left > 0 || authored_right > 0;
  const bool check_expiry = !comfort_clock.load(std::memory_order_acquire) ||
                            authored_clock.load(std::memory_order_acquire) != nullptr;
  const bool expired = route_ready && authored_active && check_expiry &&
                       !FfbSourceFresh(true, AuthoredNowMs(), authored_ms);
  if (expired) {
    authored_request = {};
    authored_left = authored_right = 0;
  }
  const bool comfort_refresh = route_ready && !menu_muted && authored_active &&
                               (comfort_config_dirty || (comfort_limiter.Enabled() && comfort_limiter.ApplyToNative()));
  if (!previous && !current && !comfort_refresh && !mute_changed && !expired) {
    comfort_config_dirty = false;
    ReleaseSRWLockExclusive(&mixer_lock);
    SetLastError(incoming);
    return;
  }
  Mixed mixed = route_ready ? Mix(ComfortNowMs(), menu_muted) : Mixed{};
  if (route_ready) last_mixed_menu_muted = menu_muted;
  comfort_config_dirty = false;
  if ((!previous && !current) || (route_ready && menu_muted)) {
    const bool changed = !last_dispatched_valid ||
                         mixed.main.wLeftMotorSpeed != last_dispatched_main.wLeftMotorSpeed ||
                         mixed.main.wRightMotorSpeed != last_dispatched_main.wRightMotorSpeed ||
                         std::fabs(mixed.left - last_dispatched_left) > 0.001f ||
                         std::fabs(mixed.right - last_dispatched_right) > 0.001f;
    if (!changed) {
      ReleaseSRWLockExclusive(&mixer_lock);
      SetLastError(incoming);
      return;
    }
  }
  last_dispatched_main = mixed.main;
  last_dispatched_left = mixed.left;
  last_dispatched_right = mixed.right;
  last_dispatched_valid = route_ready;
  const bool saved_known = selected_request_known, saved_override = selected_override;
  const auto saved_request = selected_request; const float saved_left = selected_left, saved_right = selected_right;
  selected_request_known = true; selected_override = true; selected_request = mixed.main;
  selected_left = mixed.left; selected_right = mixed.right;
  const bool triggers = mixed.left > 0 || mixed.right > 0;
  SetLastError(incoming);
  DispatchOwnedMotor(&SelectedOutput, true, true, Writer::OnFoot, 0, &mixed.main, true, mixed.main, nullptr, nullptr, triggers);
  selected_request_known = saved_known; selected_override = saved_override; selected_request = saved_request;
  selected_left = saved_left; selected_right = saved_right;
  ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(incoming);
}
void XInputOutputSetNativeStrength(float main_scale, float trigger_scale) noexcept {
  const auto clamp = [](float v) noexcept {
    return !std::isfinite(v) ? 1.0f : v <= 0.0f ? 0.0f : v >= 4.0f ? 4.0f : v;
  };
  native_main_scale.store(clamp(main_scale), std::memory_order_release);
  native_trigger_scale.store(clamp(trigger_scale), std::memory_order_release);
}
void XInputOutputSetComfortConfig(const ComfortConfig& config) noexcept {
  const DWORD incoming = GetLastError();
  AcquireSRWLockExclusive(&mixer_lock);
  comfort_limiter.SetConfig(config);
  mute_menu_cameras_enabled.store(comfort_limiter.MuteMenuCameras(), std::memory_order_release);
  comfort_config_dirty = true;
  ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(incoming);
}
ComfortConfig XInputOutputGetComfortConfig() noexcept {
  const DWORD incoming = GetLastError();
  AcquireSRWLockExclusive(&mixer_lock);
  const ComfortConfig copy = comfort_limiter.Config();
  ReleaseSRWLockExclusive(&mixer_lock);
  SetLastError(incoming);
  return copy;
}
void XInputOutputSetCameraMuteQuery(CameraMuteMaskQuery query) noexcept {
  camera_mute_query.store(query, std::memory_order_release);
}
void XInputOutputSetStationMenuMute(bool muted) noexcept {
  station_menu_muted.store(muted, std::memory_order_release);
}
bool XInputOutputCameraMuted() noexcept {
  return EffectiveMenuMuted();
}
void XInputOutputSetComfortClockForTest(ComfortClock clock) noexcept {
  comfort_clock.store(clock, std::memory_order_release);
}
void XInputOutputSetAuthoredClockForTest(ComfortClock clock) noexcept {
  authored_clock.store(clock, std::memory_order_release);
}
}
