#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace edtrace {

struct ControllerChoice {
  std::string id, name;
  unsigned motors;
};

inline constexpr std::size_t kControllerIdCapacity = 1024;
inline constexpr std::string_view kWindowsControllerPrefix = "win:";
inline constexpr std::string_view kLinuxControllerPrefix = "linux:";

inline char ControllerLower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool IsControllerId(std::string_view id) noexcept {
  const auto same = [](std::string_view value, std::string_view expected) {
    return value.size() == expected.size() &&
           std::equal(value.begin(), value.end(), expected.begin(),
                      [](char actual, char canonical) { return ControllerLower(actual) == canonical; });
  };
  if (same(id, "auto")) return true;
  if (id.size() >= kControllerIdCapacity) return false;
  const auto colon = id.find(':');
  if (colon == id.npos) return false;
  const auto prefix = id.substr(0, colon + 1);
  if (!same(prefix, kWindowsControllerPrefix) && !same(prefix, kLinuxControllerPrefix)) return false;
  id.remove_prefix(colon + 1);
  if (id.empty() || id.size() % 2) return false;
  for (const auto raw : id) {
    const auto c = ControllerLower(raw);
    if ((c < '0' || c > '9') && (c < 'a' || c > 'f')) return false;
  }
  return true;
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

}  // namespace edtrace
