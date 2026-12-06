#include "edtrace/gameinput_output.hpp"
#include "edtrace/haptic_frame.hpp"
#include "edtrace/gameinput_compat.hpp"
#include "edtrace/gameinput_controller_id.hpp"
#ifndef ED_CROSSOVER_COMPAT
#include "edtrace/linux_controller_output.hpp"
#endif
#include <GameInput.h>
#include <array>
#include <atomic>
#include <cstring>

namespace gi = GameInput::v4;
namespace edtrace { namespace {
SRWLOCK cache_lock = SRWLOCK_INIT;
struct ConnectedDevice {
  gi::IGameInputDevice* device = nullptr;
  unsigned connection = 0;
  std::string id;
};
std::array<ConnectedDevice, GameInputRoutingSnapshot::device_capacity> devices{};
unsigned next_connection = 0;
gi::IGameInput* input = nullptr;
gi::IGameInputDevice* selected = nullptr;  // Separate owned reference.
gi::GameInputCallbackToken token = 0;
std::atomic<DWORD> error{ERROR_NOT_READY};
std::atomic<bool> initialized{false};
std::atomic<std::uintptr_t> runtime_base{0};
std::atomic<std::size_t> runtime_size{0};
bool enabled = false, foreground = false, stopped = false;
bool controlled = false;
bool overflowed = false;
unsigned connected_slots = 1;
MotorBackend native_output = nullptr;
unsigned matches = 0;
std::string selection = "auto";
bool explicit_choice = false, steam_virtual_fallback = false;
#ifndef ED_CROSSOVER_COMPAT
bool windows_choice = false;
#endif
bool linux_output = false;
bool linux_direct_hid = false;
#ifndef ED_CROSSOVER_COMPAT
SRWLOCK linux_lock = SRWLOCK_INIT;
std::wstring linux_directory;
bool linux_running = false, linux_ever_polled = false;
unsigned linux_launch_attempts = 0;
std::uint64_t linux_retry_at = 0;
DWORD linux_last_error = ERROR_SUCCESS;
std::atomic<unsigned> linux_motors_active{0};
#endif
std::atomic<bool> stopping_flag{false};
unsigned linux_motors = 0, linux_backend_error = 0;
DWORD linux_error = ERROR_SUCCESS;
std::uint64_t submissions = 0, stops = 0;
std::uint64_t trigger_submissions = 0;

void DetachSelected(gi::IGameInputDevice*& prev, bool& zero_native) noexcept {
  prev = selected;
  selected = nullptr;
  steam_virtual_fallback = false;
  zero_native = false;
  if (!prev) return;
  std::uint32_t index = 99;
  if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned && prev->IsConnected() &&
      prev->GetXInputDeviceIndex(&index) && index == 0) {
    zero_native = true;
  }
}
void FinalizeStopSelected(gi::IGameInputDevice* prev, bool zero_native) noexcept {
  if (!prev) return;
  const gi::GameInputRumbleParams zero{};
  prev->SetRumbleState(&zero);
  if (zero_native && native_output) {
    XINPUT_VIBRATION native_zero{};
    native_output(0, &native_zero);
  }
  prev->Release();
}
struct UniqueMatch {
  gi::IGameInputDevice* device = nullptr;
  bool steam_virtual = false;
};
UniqueMatch Unique() noexcept {
  matches = 0;
  if (overflowed) return {};
  if (explicit_choice) {
    gi::IGameInputDevice* candidate = nullptr;
#ifndef ED_CROSSOVER_COMPAT
    unsigned connected_count = 0;
    gi::IGameInputDevice* sole_device = nullptr;
#endif
    for (const auto& entry : devices) {
      if (!entry.device || !entry.device->IsConnected()) continue;
#ifndef ED_CROSSOVER_COMPAT
      ++connected_count;
      sole_device = entry.device;
#endif
      if (entry.id != selection) continue;
      ++matches;
      if (entry.device->GetSupportedRumbleMotors() & 3u) candidate = entry.device;
    }
    if (matches == 1) return {candidate, false};
    if (matches > 1) return {};
#ifndef ED_CROSSOVER_COMPAT
    // On Windows, Steam Input can hide a saved physical controller from the game
    // and present only Valve's virtual gamepad (28de:11ff) on XInput slot 0.
    if (!linux_output && windows_choice && connected_count == 1 && connected_slots == 1u && sole_device) {
      std::uint32_t index = 99;
      if (sole_device->GetVendorId() == 0x28de && sole_device->GetProductId() == 0x11ff &&
          sole_device->GetXInputDeviceIndex(&index) && index == 0 &&
          (sole_device->GetSupportedRumbleMotors() & 3u) == 3u) {
        matches = 1;
        return {sole_device, true};
      }
    }
#endif
    return {};
  }
  // Use the matching controller when the independently verified Xbox HID
  // transport is active. The compatibility policy owns any secondary-slot
  // exception for an Elite displaced by a virtual controller.
  if (auto* compat = static_cast<gi::IGameInputDevice*>(GameInputCompatSelectedDevice()); compat && connected_slots) {
    for (const auto& entry : devices) {
      auto* device = entry.device;
      if (device == compat && device->IsConnected() && (device->GetSupportedRumbleMotors() & 15) == 15) {
        matches = 1;
        return {device, false};
      }
    }
  }
  // An enumerated controller is only an ordinary output target when it
  // belongs to Elite's live primary XInput slot.
  if (!(connected_slots & 1u)) return {};
  gi::IGameInputDevice* candidate = nullptr;
  for (const auto& entry : devices) {
    auto* device = entry.device;
    if (!device || !device->IsConnected()) continue;
    std::uint32_t index = 99;
    if (!device->GetXInputDeviceIndex(&index) || index != 0) continue;
    ++matches;
    if ((device->GetSupportedRumbleMotors() & 3u) == 3u) candidate = device;
  }
  // A motor capability difference cannot resolve two devices claiming one slot.
  return {matches == 1 ? candidate : nullptr, false};
}
void CALLBACK Device(gi::GameInputCallbackToken, void*, gi::GameInputDeviceEvent event, gi::IGameInputDevice* device) noexcept {
  gi::IGameInputDevice* released = nullptr;
  AcquireSRWLockExclusive(&cache_lock);
  if (!stopped) {
    if (event == gi::GameInputDeviceEventConnected) {
      bool found = false; for (const auto& item : devices) if (item.device == device) found = true;
      if (!found) {
        bool added = false;
        for (auto& slot : devices) {
          if (slot.device) continue;
          std::string id;
          if (explicit_choice) {
            try { id = GameInputControllerId(*device); } catch (...) { overflowed = true; }
          }
          device->AddRef(); slot = {device, ++next_connection, std::move(id)}; added = true; break;
        }
        if (!added) overflowed = true;  // Untracked duplicates must never look unique.
      }
    } else if (event == gi::GameInputDeviceEventDisconnected) {
      for (auto& slot : devices) if (slot.device == device) { released = slot.device; slot = {}; break; }
    }
  }
  ReleaseSRWLockExclusive(&cache_lock);
  if (released) released->Release();
}
DWORD Start(GameInputFactory factory) noexcept {
  if (input || initialized.load()) return ERROR_ALREADY_INITIALIZED;
  if (!factory) { error.store(ERROR_PROC_NOT_FOUND); return ERROR_PROC_NOT_FOUND; }
  void* object = nullptr;
  const HRESULT result = factory(gi::IID_IGameInput, &object);
  if (FAILED(result) || !object) {
    if (object) static_cast<gi::IGameInput*>(object)->Release();
    const DWORD failure = FAILED(result) ? static_cast<DWORD>(result) : ERROR_INVALID_DATA;
    error.store(failure); return failure;
  }
  input = static_cast<gi::IGameInput*>(object);
  const HRESULT registration = input->RegisterDeviceCallback(nullptr, gi::GameInputKindGamepad, nullptr, Device, &token);
  if (FAILED(registration)) {
    input->Release(); input = nullptr;
    error.store(static_cast<DWORD>(registration)); return static_cast<DWORD>(registration);
  }
  initialized.store(true, std::memory_order_release); error.store(ERROR_SUCCESS);
  return ERROR_SUCCESS;
}
}}

namespace edtrace {
void GameInputOutputConfigure(std::string_view id, const std::wstring& directory) {
  // Configuration precedes callback registration and is fixed for this session.
  selection = id;
  explicit_choice = id != "auto";
  steam_virtual_fallback = false;
#ifndef ED_CROSSOVER_COMPAT
  windows_choice = id.substr(0, kWindowsControllerPrefix.size()) == kWindowsControllerPrefix && IsControllerId(id);
  linux_output = id.substr(0, kLinuxControllerPrefix.size()) == kLinuxControllerPrefix && IsControllerId(id);
  if (linux_output) linux_directory = directory;
#else
  (void)directory;
#endif
}

DWORD GameInputOutputStart(const std::wstring& path, MotorBackend original) noexcept {
  native_output = original;
  // The host verifies the exact provided runtime/helper SHA-256 before this.
  HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module) { const auto failure = GetLastError(); error.store(failure); return failure; }
  const auto base = reinterpret_cast<std::uintptr_t>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  runtime_size.store(nt->OptionalHeader.SizeOfImage, std::memory_order_release);
  runtime_base.store(base, std::memory_order_release);
  const auto raw = GetProcAddress(module, "GameInputInitialize"); GameInputFactory factory{};
  std::memcpy(&factory, &raw, sizeof(factory));
  // Keep the runtime loaded through process exit: its own asynchronous output
  // workers can still call the original XInput path after callback removal.
  const DWORD result = Start(factory);
  if (!result && !explicit_choice) GameInputCompatStart(module, input);
  return result;
}
DWORD GameInputOutputStartControlled(GameInputFactory factory) noexcept { controlled = true; return Start(factory); }
bool GameInputOutputPoll(bool requested, bool focused, unsigned slots) noexcept {
  if (!explicit_choice) GameInputCompatPoll();
#ifndef ED_CROSSOVER_COMPAT
  unsigned polled_linux_motors = 0, polled_linux_backend_error = 0;
  bool polled_linux_direct_hid = false;
  DWORD polled_linux_error = ERROR_SUCCESS;
  bool has_linux_update = false;
  if (linux_output && !stopping_flag.load(std::memory_order_acquire)) {
    AcquireSRWLockExclusive(&linux_lock);
    if (!stopping_flag.load(std::memory_order_acquire)) {
      const auto now = GetTickCount64();
      const unsigned attempt_limit = linux_ever_polled ? 20u : 3u;
      if (!linux_running && linux_last_error != ERROR_NOT_SUPPORTED && now >= linux_retry_at &&
          linux_launch_attempts < attempt_limit) {
        ++linux_launch_attempts;
        try { linux_last_error = StartLinuxControllerOutput(linux_directory, selection); }
        catch (...) { linux_last_error = ERROR_NOT_ENOUGH_MEMORY; }
        linux_running = linux_last_error == ERROR_SUCCESS;
        linux_retry_at = now + 10000;
      }
      polled_linux_error = linux_last_error;
      const auto status = PollLinuxControllerOutput(requested && focused && !stopping_flag.load(std::memory_order_acquire));
      if (status.polled) linux_ever_polled = true;
      polled_linux_motors = status.motors;
      polled_linux_backend_error = status.error;
      polled_linux_direct_hid = status.direct_hid;
      if (status.timed_out) {
        StopLinuxControllerOutput();
        linux_running = false;
        linux_last_error = ERROR_TIMEOUT;
        polled_linux_error = linux_last_error;
        linux_retry_at = now + 10000;
      }
      linux_motors_active.store(polled_linux_motors, std::memory_order_release);
      has_linux_update = true;
    }
    ReleaseSRWLockExclusive(&linux_lock);
  }
#endif
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  bool new_zero_native = false;
  AcquireSRWLockExclusive(&cache_lock);
#ifndef ED_CROSSOVER_COMPAT
  if (has_linux_update && !stopped) {
    linux_motors = polled_linux_motors;
    linux_backend_error = polled_linux_backend_error;
    linux_direct_hid = polled_linux_direct_hid;
    linux_error = polled_linux_error;
  }
#endif
  enabled = requested && initialized.load(std::memory_order_acquire) && !stopped;
  foreground = focused;
  connected_slots = slots;
  const auto match = enabled ? Unique() : UniqueMatch{};
  auto* candidate = foreground ? match.device : nullptr;
  if (!enabled) matches = 0;
  if (candidate != selected) {
    DetachSelected(prev_selected, prev_zero_native);
    if (prev_selected) ++stops;
    if (candidate) {
      std::uint32_t index = 99;
      if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned &&
          candidate->GetXInputDeviceIndex(&index) && index == 0) {
        new_zero_native = true;
      }
      candidate->AddRef(); selected = candidate;
    }
  }
  steam_virtual_fallback = selected != nullptr && match.steam_virtual;
  const bool active = selected != nullptr || (linux_motors && requested && focused);
  ReleaseSRWLockExclusive(&cache_lock);
  FinalizeStopSelected(prev_selected, prev_zero_native);
  if (new_zero_native && native_output) {
    XINPUT_VIBRATION zero{};
    native_output(0, &zero);
  }
  return active;
}
GameInputSubmission GameInputOutputSubmit(DWORD index, const XINPUT_VIBRATION& vibration, float left, float right) noexcept {
#ifndef ED_CROSSOVER_COMPAT
  if (index == 0 && linux_output) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool focused = pid == GetCurrentProcessId();
    PublishLinuxControllerOutput(focused ?
      HapticFrame{vibration.wLeftMotorSpeed / 65535.f, vibration.wRightMotorSpeed / 65535.f, left, right} : HapticFrame{});
    return (focused && linux_motors_active.load(std::memory_order_acquire))
               ? GameInputSubmission::Submitted
               : GameInputSubmission::Quiet;
  }
#endif
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  AcquireSRWLockExclusive(&cache_lock);
  GameInputSubmission result = GameInputSubmission::NativeFallback;
  if (index == 0 && explicit_choice) result = GameInputSubmission::Quiet;
  if (enabled && index == 0) {
    if (!controlled) { DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); foreground = pid == GetCurrentProcessId(); }
    if (!foreground) {
      DetachSelected(prev_selected, prev_zero_native);
      if (prev_selected) ++stops;
      result = GameInputSubmission::Quiet;
    }
    else if (selected) {
      const auto match = Unique();
      if (match.device == selected) {
        steam_virtual_fallback = match.steam_virtual;
        const auto motors = selected->GetSupportedRumbleMotors();
        const bool left_supported = (motors & gi::GameInputRumbleLeftTrigger) != 0;
        const bool right_supported = (motors & gi::GameInputRumbleRightTrigger) != 0;
        const gi::GameInputRumbleParams value{
          !(motors & gi::GameInputRumbleLowFrequency) ? 0.f :
              vibration.wLeftMotorSpeed || left_supported ? vibration.wLeftMotorSpeed / 65535.0f : HapticTriggerFallback(left),
          !(motors & gi::GameInputRumbleHighFrequency) ? 0.f :
              vibration.wRightMotorSpeed || right_supported ? vibration.wRightMotorSpeed / 65535.0f : HapticTriggerFallback(right),
          left_supported ? HapticUnit(left) : 0.0f,
          right_supported ? HapticUnit(right) : 0.0f,
        };
        if (value.leftTrigger || value.rightTrigger) ++trigger_submissions;
        selected->SetRumbleState(&value); ++submissions;
        if (!value.lowFrequency && !value.highFrequency && !value.leftTrigger && !value.rightTrigger) ++stops;
        result = GameInputSubmission::Submitted;
      } else {
        DetachSelected(prev_selected, prev_zero_native);
        if (prev_selected) ++stops;
      }
    }
  }
  ReleaseSRWLockExclusive(&cache_lock);
  FinalizeStopSelected(prev_selected, prev_zero_native);
  return result;
}
bool GameInputOutputOwnsCaller(std::uintptr_t caller) noexcept {
  const auto base = runtime_base.load(std::memory_order_acquire);
  return base && caller >= base && caller - base < runtime_size.load(std::memory_order_acquire);
}
void GameInputOutputStop() noexcept {
  stopping_flag.store(true, std::memory_order_release);
  GameInputCompatStop();
  // Unregister waits for callbacks only when called outside a callback. Never
  // hold cache_lock while waiting for a callback that needs that same lock.
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  gi::IGameInput* runtime = nullptr;
  bool had_init = false;
  AcquireSRWLockExclusive(&cache_lock);
  stopped = true; enabled = false;
  DetachSelected(prev_selected, prev_zero_native);
  if (prev_selected) ++stops;
  runtime = input;
  had_init = initialized.load(std::memory_order_acquire);
  linux_motors = 0;
  ReleaseSRWLockExclusive(&cache_lock);
#ifndef ED_CROSSOVER_COMPAT
  linux_motors_active.store(0, std::memory_order_release);
  if (linux_output) {
    AcquireSRWLockExclusive(&linux_lock);
    StopLinuxControllerOutput();
    linux_running = false;
    ReleaseSRWLockExclusive(&linux_lock);
  }
#endif
  FinalizeStopSelected(prev_selected, prev_zero_native);
  const bool unregistered = !runtime || !had_init || runtime->UnregisterCallback(token);
  std::array<ConnectedDevice, GameInputRoutingSnapshot::device_capacity> released{};
  gi::IGameInput* released_input = nullptr;
  AcquireSRWLockExclusive(&cache_lock);
  if (unregistered) {
    released = std::move(devices);
    devices = {};
    released_input = input;
    input = nullptr;
  } else {
    error.store(ERROR_OPERATION_ABORTED, std::memory_order_release);
  }
  initialized.store(false, std::memory_order_release); matches = 0; steam_virtual_fallback = false;
  ReleaseSRWLockExclusive(&cache_lock);
  for (auto& entry : released) if (entry.device) entry.device->Release();
  if (released_input) released_input->Release();
}
GameInputOutputStats GameInputOutputGetStats() noexcept {
  AcquireSRWLockShared(&cache_lock);
  const GameInputOutputStats stats{error.load(), initialized.load(), selected != nullptr, foreground, matches, submissions, stops,
                                  selected ? static_cast<DWORD>(selected->GetSupportedRumbleMotors()) : 0, trigger_submissions};
  ReleaseSRWLockShared(&cache_lock); return stats;
}
GameInputRoutingSnapshot GameInputOutputGetRoutingSnapshot() noexcept {
  GameInputRoutingSnapshot result{};
  AcquireSRWLockShared(&cache_lock);
  result.initialized = initialized.load(std::memory_order_acquire);
  result.overflowed = overflowed;
  result.matches = matches;
  result.explicit_choice = explicit_choice;
  result.steam_virtual_fallback = steam_virtual_fallback;
  result.linux_output = linux_output;
  result.linux_direct_hid = linux_direct_hid;
  result.linux_motors = linux_motors;
  result.linux_backend_error = linux_backend_error;
  result.linux_error = linux_error;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& entry = devices[i];
    auto* device = entry.device;
    if (!device || !device->IsConnected()) continue;
    std::uint32_t slot = 0;
    const bool has_slot = device->GetXInputDeviceIndex(&slot) && slot < 4;
    result.devices[i] = {entry.connection, device->GetVendorId(), device->GetProductId(),
                         has_slot ? static_cast<int>(slot) : -1,
                         static_cast<DWORD>(device->GetSupportedRumbleMotors()), device == selected};
  }
  ReleaseSRWLockShared(&cache_lock);
  return result;
}
}
