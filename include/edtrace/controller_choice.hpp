#pragma once
#include "edtrace/flight_stick_models.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace edtrace {

struct ControllerChoice {
  std::string id, name;
  unsigned motors;
  std::uint16_t vendor = 0, product = 0;
};

inline constexpr std::size_t kControllerIdCapacity = 1024;
inline constexpr unsigned kControllerMotorFfb = 16u;
inline constexpr std::string_view kWindowsControllerPrefix = "win:";
inline constexpr std::string_view kGameInputFfbPrefix = "giffb:";
inline constexpr std::string_view kDirectInputFfbPrefix = "diffb:";
inline constexpr std::string_view kLinuxControllerPrefix = "linux:";

inline char ControllerLower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool ControllerEqualsIgnoreCase(std::string_view value, std::string_view expected) noexcept {
  return value.size() == expected.size() &&
         std::equal(value.begin(), value.end(), expected.begin(),
                    [](char actual, char canonical) { return ControllerLower(actual) == canonical; });
}

inline bool ControllerHasPrefix(std::string_view id, std::string_view prefix) noexcept {
  return id.size() > prefix.size() && ControllerEqualsIgnoreCase(id.substr(0, prefix.size()), prefix);
}

inline const FlightStickModel* FlightStickForId(std::string_view id) noexcept {
  if (ControllerEqualsIgnoreCase(id, kWinwingAll.id)) return &kWinwingAll;
  const bool native_linux = ControllerHasPrefix(id, kLinuxControllerPrefix);
  if (native_linux) id.remove_prefix(kLinuxControllerPrefix.size());
  for (const auto& model : kFlightStickModels)
    if ((native_linux ? model.linuxOutput() : (!model.linuxDriver() || model.neo())) && ControllerEqualsIgnoreCase(id, model.id)) return &model;
  return nullptr;
}

inline std::string_view SteamEndpoint(std::string_view id) noexcept {
  if (ControllerHasPrefix(id, kLinuxControllerPrefix)) id.remove_prefix(kLinuxControllerPrefix.size());
  if (!ControllerHasPrefix(id, "steam:") || id.size() != 28 || (id[6] != '2' && id[6] != '4') ||
      id.substr(7, 3) != "130" || id[10] < '2' || id[10] > '5' || id[11] != ':') return {};
  for (char c : id.substr(12))
    if (!(c >= '0' && c <= '9') && !(ControllerLower(c) >= 'a' && ControllerLower(c) <= 'f')) return {};
  return id.substr(7);
}
inline unsigned SteamMotorMask(std::string_view id) noexcept {
  const auto endpoint = SteamEndpoint(id);
  return endpoint.empty() ? 0 : id[id.size() - endpoint.size() - 1] == '4' ? 15 : 3;
}

inline bool IsControllerId(std::string_view id) noexcept {
  if (ControllerEqualsIgnoreCase(id, "auto") || FlightStickForId(id) || SteamMotorMask(id)) return true;
  if (id.size() >= kControllerIdCapacity) return false;
  const auto colon = id.find(':');
  if (colon == id.npos) return false;
  const auto prefix = id.substr(0, colon + 1);
  const bool is_diffb = ControllerEqualsIgnoreCase(prefix, kDirectInputFfbPrefix);
  if (!ControllerEqualsIgnoreCase(prefix, kWindowsControllerPrefix) &&
      !ControllerEqualsIgnoreCase(prefix, kGameInputFfbPrefix) &&
      !is_diffb &&
      !ControllerEqualsIgnoreCase(prefix, kLinuxControllerPrefix)) return false;
  id.remove_prefix(colon + 1);
  if (id.empty() || id.size() % 2) return false;
  if (is_diffb && id.size() != 32) return false;
  for (const auto raw : id) {
    const auto c = ControllerLower(raw);
    if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) return false;
  }
  return true;
}

inline bool IsGameInputRumbleId(std::string_view id) noexcept {
  return ControllerHasPrefix(id, kWindowsControllerPrefix) && IsControllerId(id);
}

inline bool IsGameInputFfbId(std::string_view id) noexcept {
  return ControllerHasPrefix(id, kGameInputFfbPrefix) && IsControllerId(id);
}

inline bool IsDirectInputFfbId(std::string_view id) noexcept {
  return ControllerHasPrefix(id, kDirectInputFfbPrefix) && IsControllerId(id);
}

inline bool IsFfbControllerId(std::string_view id) noexcept {
  return IsGameInputFfbId(id) || IsDirectInputFfbId(id);
}

inline bool IsLinuxControllerId(std::string_view id) noexcept {
  return ControllerHasPrefix(id, kLinuxControllerPrefix) && IsControllerId(id);
}

inline std::string EncodeControllerId(std::string_view prefix, std::string_view hardware) {
  constexpr char hex[] = "0123456789abcdef";
  if (hardware.empty() || hardware.size() > (kControllerIdCapacity - prefix.size() - 1) / 2) return {};
  std::string id(prefix);
  for (const unsigned char byte : hardware) {
    id += hex[byte >> 4];
    id += hex[byte & 15u];
  }
  return id;
}

inline bool DecodeControllerHexBytes(std::string_view id, std::string_view prefix,
                                     unsigned char* out, std::size_t out_size) noexcept {
  if (!out || !ControllerHasPrefix(id, prefix) || !IsControllerId(id)) return false;
  const auto hex = id.substr(prefix.size());
  if (hex.size() != out_size * 2) return false;
  const auto nibble = [](char raw) noexcept -> int {
    const char c = ControllerLower(raw);
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return -1;
  };
  for (std::size_t i = 0; i < out_size; ++i) {
    const int hi = nibble(hex[i * 2]);
    const int lo = nibble(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<unsigned char>((hi << 4) | lo);
  }
  return true;
}

// Extracts 16-bit USB/HID/Bluetooth VID:PID from a saved win: or giffb: PnP
// device path so EDUP-NHOE can fall back safely when the same physical model
// reconnects on another USB port or transport.
inline bool ExtractControllerVidPid(std::string_view id, std::uint16_t& vendor,
                                    std::uint16_t& product) noexcept {
  vendor = 0;
  product = 0;
  std::string_view prefix;
  if (IsGameInputRumbleId(id)) prefix = kWindowsControllerPrefix;
  else if (IsGameInputFfbId(id)) prefix = kGameInputFfbPrefix;
  else return false;

  const auto hex = id.substr(prefix.size());
  const std::size_t byte_len = hex.size() / 2;
  std::array<unsigned char, kControllerIdCapacity / 2> decoded{};
  if (!byte_len || byte_len > decoded.size()) return false;
  if (!DecodeControllerHexBytes(id, prefix, decoded.data(), byte_len)) return false;

  std::array<char, kControllerIdCapacity / 2> lower{};
  for (std::size_t i = 0; i < byte_len; ++i) {
    lower[i] = ControllerLower(static_cast<char>(decoded[i]));
  }
  const std::string_view path(lower.data(), byte_len);

  const auto is_alnum = [](char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z');
  };
  const auto hex_val = [](char c) noexcept -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return -1;
  };
  const auto parse_tag = [&](std::string_view tag, std::size_t min_digits, std::size_t max_digits,
                             std::uint16_t& out) noexcept -> bool {
    std::size_t pos = 0;
    while ((pos = path.find(tag, pos)) != std::string_view::npos) {
      const bool boundary_before = pos == 0 || !is_alnum(path[pos - 1]);
      if (boundary_before) {
        const std::size_t start = pos + tag.size();
        std::size_t cur = start;
        while (cur < path.size() && hex_val(path[cur]) >= 0) ++cur;
        const std::size_t digits = cur - start;
        const bool boundary_after = cur == path.size() || !is_alnum(path[cur]);
        if (boundary_after && digits >= min_digits && digits <= max_digits) {
          std::uint32_t value = 0;
          for (std::size_t i = cur - 4; i < cur; ++i) {
            value = (value << 4) | static_cast<std::uint32_t>(hex_val(path[i]));
          }
          out = static_cast<std::uint16_t>(value);
          return true;
        }
      }
      ++pos;
    }
    return false;
  };

  std::uint16_t found_vid = 0, found_pid = 0;
  const bool has_vid = parse_tag("vid_", 4, 4, found_vid) || parse_tag("vid&", 4, 8, found_vid);
  const bool has_pid = parse_tag("pid_", 4, 4, found_pid) || parse_tag("pid&", 4, 4, found_pid);
  if (!has_vid || !has_pid || !found_vid || !found_pid) return false;
  vendor = found_vid;
  product = found_pid;
  return true;
}

}  // namespace edtrace
