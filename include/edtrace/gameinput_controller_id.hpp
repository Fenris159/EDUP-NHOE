#pragma once

#include "edtrace/controller_choice.hpp"
#include <GameInput.h>
#include <algorithm>
#include <array>

namespace edtrace {

// A PnP path crosses the installer/game process boundary, unlike the app-local ID.
inline std::string GameInputControllerId(GameInput::v4::IGameInputDevice& device) {
  std::array<char, 480> path{};
  const auto count = device.GetPnpPath(static_cast<std::uint32_t>(path.size()), path.data());
  const auto end = std::find(path.begin(), path.end(), '\0');
  if (!count || count > path.size() || end == path.end() || end == path.begin()) return {};
  std::transform(path.begin(), end, path.begin(), ControllerLower);
  return EncodeControllerId(kWindowsControllerPrefix, {path.data(), static_cast<std::size_t>(end - path.begin())});
}

}  // namespace edtrace
