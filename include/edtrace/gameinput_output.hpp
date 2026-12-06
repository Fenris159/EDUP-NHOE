#pragma once
#include <windows.h>
#include <xinput.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "edtrace/motor_dispatch.hpp"

namespace edtrace {
enum class GameInputSubmission { NativeFallback, Submitted, Quiet };
using GameInputFactory = HRESULT (WINAPI*)(REFIID, void**);
struct GameInputOutputStats {
  DWORD error = ERROR_NOT_READY;
  bool initialized = false, selected = false, foreground = false;
  unsigned matches = 0;
  std::uint64_t submissions = 0, stops = 0;
  DWORD supported_motors = 0;
  std::uint64_t trigger_submissions = 0;
};
struct GameInputDeviceRoute {
  unsigned connection = 0;
  std::uint16_t vendor = 0, product = 0;
  int xinput_slot = -1;
  DWORD motor_mask = 0;
  bool selected = false;
};
struct GameInputRoutingSnapshot {
  static constexpr std::size_t device_capacity = 16;
  std::array<GameInputDeviceRoute, device_capacity> devices{};
  bool initialized = false, overflowed = false;
  unsigned matches = 0;
  bool explicit_choice = false, steam_virtual_fallback = false;
  bool linux_output = false, linux_direct_hid = false;
  unsigned linux_motors = 0, linux_backend_error = 0;
  DWORD linux_error = ERROR_SUCCESS;
};
void GameInputOutputConfigure(std::string_view controller_id, const std::wstring& directory);
DWORD GameInputOutputStart(const std::wstring& path, MotorBackend native_output) noexcept;
bool GameInputOutputPoll(bool enabled, bool foreground, unsigned connected_slots = 1) noexcept;
GameInputSubmission GameInputOutputSubmit(DWORD index, const XINPUT_VIBRATION& vibration,
                                          float left_trigger = 0, float right_trigger = 0) noexcept;
bool GameInputOutputOwnsCaller(std::uintptr_t caller) noexcept;
void GameInputOutputStop() noexcept;
GameInputOutputStats GameInputOutputGetStats() noexcept;
GameInputRoutingSnapshot GameInputOutputGetRoutingSnapshot() noexcept;
// Owned test factory only. Not exported by the production proxy.
DWORD GameInputOutputStartControlled(GameInputFactory factory) noexcept;
}
