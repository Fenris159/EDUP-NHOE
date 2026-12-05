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
bool explicit_choice = false, linux_output = false;
bool linux_direct_hid = false;
#ifndef ED_CROSSOVER_COMPAT
std::wstring linux_directory;
bool linux_running = false;
std::uint64_t linux_retry_at = 0;
#endif
unsigned linux_motors = 0, linux_backend_error = 0;
DWORD linux_error = ERROR_SUCCESS;
std::uint64_t submissions = 0, stops = 0;
std::uint64_t trigger_submissions = 0;

void StopSelected() noexcept {
  if (!selected) return;
  const gi::GameInputRumbleParams zero{};
  selected->SetRumbleState(&zero); ++stops;
  std::uint32_t index = 99;
  if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned && selected->IsConnected() &&
      selected->GetXInputDeviceIndex(&index) && index == 0) {
    XINPUT_VIBRATION native_zero{}; native_output(0, &native_zero);
  }
  selected->Release(); selected = nullptr;
}
gi::IGameInputDevice* Unique() noexcept {
  matches = 0;
  if (overflowed) return nullptr;
  if (explicit_choice) {
    gi::IGameInputDevice* candidate = nullptr;
    for (const auto& entry : devices) {
      if (!entry.device || entry.id != selection || !entry.device->IsConnected()) continue;
      ++matches;
      if (entry.device->GetSupportedRumbleMotors() & 3u) candidate = entry.device;
    }
    return matches == 1 ? candidate : nullptr;
  }
  // Use the matching controller when the independently verified Xbox HID
  // transport is active. The compatibility policy owns any secondary-slot
  // exception for an Elite displaced by a virtual controller.
  if (auto* compat = static_cast<gi::IGameInputDevice*>(GameInputCompatSelectedDevice()); compat && connected_slots) {
    for (const auto& entry : devices) {
      auto* device = entry.device;
      if (device == compat && device->IsConnected() && (device->GetSupportedRumbleMotors() & 15) == 15) {
        matches = 1;
        return device;
      }
    }
  }
  // An enumerated controller is only an ordinary output target when it
  // belongs to Elite's live primary XInput slot.
  if (!(connected_slots & 1u)) return nullptr;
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
  return matches == 1 ? candidate : nullptr;
}
void CALLBACK Device(gi::GameInputCallbackToken, void*, gi::GameInputDeviceEvent event, gi::IGameInputDevice* device) noexcept {
  AcquireSRWLockExclusive(&cache_lock);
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
    for (auto& slot : devices) if (slot.device == device) { slot = {}; device->Release(); }
  }
  ReleaseSRWLockExclusive(&cache_lock);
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
#ifndef ED_CROSSOVER_COMPAT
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
  AcquireSRWLockExclusive(&cache_lock);
#ifndef ED_CROSSOVER_COMPAT
  if (linux_output && !stopped) {
    const auto now = GetTickCount64();
    if (!linux_running && linux_error != ERROR_NOT_SUPPORTED && now >= linux_retry_at) {
      try { linux_error = StartLinuxControllerOutput(linux_directory, selection); }
      catch (...) { linux_error = ERROR_NOT_ENOUGH_MEMORY; }
      linux_running = linux_error == ERROR_SUCCESS;
      linux_retry_at = now + 10000;
    }
    const auto status = PollLinuxControllerOutput(requested && focused && !stopped);
    linux_motors = status.motors;
    linux_backend_error = status.error;
    linux_direct_hid = status.direct_hid;
    if (status.timed_out) {
      StopLinuxControllerOutput();
      linux_running = false;
      linux_error = ERROR_TIMEOUT;
    }
  }
#endif
  enabled = requested && initialized.load(std::memory_order_acquire) && !stopped;
  foreground = focused;
  connected_slots = slots;
  auto* candidate = enabled ? Unique() : nullptr;
  if (!foreground) candidate = nullptr;
  if (!enabled) matches = 0;
  if (candidate != selected) {
    StopSelected();
    if (candidate) {
      std::uint32_t index = 99;
      if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned &&
          candidate->GetXInputDeviceIndex(&index) && index == 0) {
        XINPUT_VIBRATION zero{}; native_output(0, &zero);
      }
      candidate->AddRef(); selected = candidate;
    }
  }
  const bool active = selected != nullptr || (linux_motors && requested && focused);
  ReleaseSRWLockExclusive(&cache_lock);
  return active;
}
GameInputSubmission GameInputOutputSubmit(DWORD index, const XINPUT_VIBRATION& vibration, float left, float right) noexcept {
  AcquireSRWLockExclusive(&cache_lock);
  GameInputSubmission result = GameInputSubmission::NativeFallback;
  if (index == 0 && explicit_choice) result = GameInputSubmission::Quiet;
#ifndef ED_CROSSOVER_COMPAT
  if (index == 0 && linux_output) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool focused = pid == GetCurrentProcessId();
    PublishLinuxControllerOutput(focused ?
      HapticFrame{vibration.wLeftMotorSpeed / 65535.f, vibration.wRightMotorSpeed / 65535.f, left, right} : HapticFrame{});
    if (focused && linux_motors) result = GameInputSubmission::Submitted;
  }
#endif
  if (enabled && index == 0) {
    if (!controlled) { DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); foreground = pid == GetCurrentProcessId(); }
    if (!foreground) { StopSelected(); result = GameInputSubmission::Quiet; }
    else if (selected && Unique() == selected) {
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
    } else StopSelected();
  }
  ReleaseSRWLockExclusive(&cache_lock); return result;
}
bool GameInputOutputOwnsCaller(std::uintptr_t caller) noexcept {
  const auto base = runtime_base.load(std::memory_order_acquire);
  return base && caller >= base && caller - base < runtime_size.load(std::memory_order_acquire);
}
void GameInputOutputStop() noexcept {
  GameInputCompatStop();
  // Unregister waits for callbacks only when called outside a callback. Never
  // hold cache_lock while waiting for a callback that needs that same lock.
  AcquireSRWLockExclusive(&cache_lock);
  stopped = true; enabled = false; StopSelected();
#ifndef ED_CROSSOVER_COMPAT
  if (linux_output) StopLinuxControllerOutput();
#endif
  linux_motors = 0;
  ReleaseSRWLockExclusive(&cache_lock);
  if (input && initialized.load(std::memory_order_acquire)) input->UnregisterCallback(token);
  AcquireSRWLockExclusive(&cache_lock);
  for (auto& entry : devices) if (entry.device) { entry.device->Release(); entry = {}; }
  if (input) { input->Release(); input = nullptr; }
  initialized.store(false, std::memory_order_release); matches = 0;
  ReleaseSRWLockExclusive(&cache_lock);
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
