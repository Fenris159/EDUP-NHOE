#pragma once

#include "edtrace/controller_choice.hpp"
#include <GameInput.h>
#include <algorithm>
#include <array>
#include <cstdint>

namespace edtrace {

// Output-capable game controller kinds only; keyboard, mouse, touch, sensors,
// raw reports, and system buttons are explicitly excluded.
// Cast each enumerator to uint32_t before OR-ing so older MinGW-w64 headers
// (where DEFINE_ENUM_FLAG_OPERATORS is non-constexpr) compile cleanly.
inline constexpr GameInput::v4::GameInputKind kGameInputControllerKinds =
    static_cast<GameInput::v4::GameInputKind>(
        static_cast<std::uint32_t>(GameInput::v4::GameInputKindGamepad) |
        static_cast<std::uint32_t>(GameInput::v4::GameInputKindFlightStick) |
        static_cast<std::uint32_t>(GameInput::v4::GameInputKindRacingWheel) |
        static_cast<std::uint32_t>(GameInput::v4::GameInputKindArcadeStick) |
        static_cast<std::uint32_t>(GameInput::v4::GameInputKindController));

// A PnP path crosses the installer/game process boundary, unlike the app-local ID.
inline std::string GameInputDeviceIdWithPrefix(GameInput::v4::IGameInputDevice& device, std::string_view prefix) {
  std::array<char, 480> path{};
  const auto count = device.GetPnpPath(static_cast<std::uint32_t>(path.size()), path.data());
  const auto end = std::find(path.begin(), path.end(), '\0');
  if (!count || count > path.size() || end == path.end() || end == path.begin()) return {};
  std::transform(path.begin(), end, path.begin(), ControllerLower);
  return EncodeControllerId(prefix, {path.data(), static_cast<std::size_t>(end - path.begin())});
}

inline std::string GameInputControllerId(GameInput::v4::IGameInputDevice& device) {
  return GameInputDeviceIdWithPrefix(device, kWindowsControllerPrefix);
}

inline std::string GameInputFfbControllerId(GameInput::v4::IGameInputDevice& device) {
  return GameInputDeviceIdWithPrefix(device, kGameInputFfbPrefix);
}

}  // namespace edtrace
