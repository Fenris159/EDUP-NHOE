#pragma once
#include <windows.h>
#include <xinput.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include "edtrace/ffb_mapping.hpp"
#include "edtrace/motor_dispatch.hpp"

namespace edtrace {
enum class GameInputSubmission { NativeFallback, Submitted, Quiet };
using GameInputFactory = HRESULT (WINAPI*)(REFIID, void**);
using GameInputVrFocusQuery = bool (*)() noexcept;
struct GameInputOutputStats {
  DWORD error = ERROR_NOT_READY;
  bool initialized = false, selected = false, foreground = false;
  unsigned matches = 0;
  std::uint64_t submissions = 0, stops = 0;
  DWORD supported_motors = 0;
  std::uint64_t trigger_submissions = 0;
  bool ffb_active = false;
  DWORD ffb_error = ERROR_NOT_READY;
  unsigned ffb_motors = 0, ffb_effects = 0;
  std::uint64_t ffb_submissions = 0, ffb_stops = 0;
};
struct GameInputDeviceRoute {
  unsigned connection = 0;
  std::uint16_t vendor = 0, product = 0;
  int xinput_slot = -1;
  DWORD motor_mask = 0;
  bool selected = false;
  unsigned ffb_motors = 0;
  bool ffb_selected = false;
};
struct GameInputRoutingSnapshot {
  static constexpr std::size_t device_capacity = 16;
  std::array<GameInputDeviceRoute, device_capacity> devices{};
  bool initialized = false, overflowed = false;
  unsigned matches = 0;
  bool explicit_choice = false, steam_virtual_fallback = false, vid_pid_fallback = false;
  bool linux_output = false, linux_direct_hid = false;
  unsigned linux_motors = 0, linux_backend_error = 0;
  DWORD linux_error = ERROR_SUCCESS;
  bool ffb_configured = false, ffb_primary = false, ffb_active = false, ffb_vid_pid_fallback = false;
  unsigned ffb_matches = 0, ffb_effects = 0;
  DWORD ffb_error = ERROR_NOT_READY;
};
void GameInputOutputConfigure(std::string_view controller_id, const std::wstring& directory);
void GameInputOutputConfigureFfb(std::string_view mirror_id, const ForceFeedbackConfig& config,
                                 bool allow_auto_rumble = true);
void GameInputOutputSetFfbConfig(const ForceFeedbackConfig& config) noexcept;
void GameInputOutputPublishFfb(HapticFrame frame) noexcept;
bool GameInputOutputFfbActive() noexcept;
void GameInputOutputSetVrFocusQuery(GameInputVrFocusQuery query) noexcept;
DWORD GameInputOutputStart(const std::wstring& path, MotorBackend native_output) noexcept;
bool GameInputOutputPoll(bool enabled, bool foreground, unsigned connected_slots = 1) noexcept;
GameInputSubmission GameInputOutputSubmit(DWORD index, const XINPUT_VIBRATION& vibration,
                                          float left_trigger = 0, float right_trigger = 0) noexcept;
bool GameInputOutputOwnsCaller(std::uintptr_t caller) noexcept;
bool GameInputRouteConnected(unsigned index) noexcept;
bool GameInputPollRoutes(bool active, DWORD di_product) noexcept;
void GameInputRouteOutputs() noexcept;
void GameInputOutputStop() noexcept;
GameInputOutputStats GameInputOutputGetStats() noexcept;
GameInputRoutingSnapshot GameInputOutputGetRoutingSnapshot() noexcept;
// Owned test factory only. Not exported by the production proxy.
DWORD GameInputOutputStartControlled(GameInputFactory factory) noexcept;
}
