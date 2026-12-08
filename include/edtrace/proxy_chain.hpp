#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace edtrace {

inline constexpr std::size_t kProxyChainPathCapacity = 128;
inline constexpr std::string_view kEarlyChainTargetName = "dinput8_previous.dll";
inline constexpr std::string_view kLegacyEarlyChainTargetName = "ed_rumble_dinput8_previous.dll";
inline constexpr std::string_view kInputChainSubdir = "inputchain";

inline char ProxyAsciiLower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool ProxyEqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (ProxyAsciiLower(a[i]) != ProxyAsciiLower(b[i])) return false;
  }
  return true;
}

inline bool ProxyEndsWithDll(std::string_view name) noexcept {
  return name.size() > 4 && ProxyEqualsIgnoreCase(name.substr(name.size() - 4), ".dll");
}

// Validates a game-relative path for [Proxy] ChainDll in nhoe.ini.
// Permits a bare DLL name (e.g. dinput8_devreorder.dll) or a safe relative
// subfolder path inside the game directory (e.g. inputchain/dinput8_devreorder.dll).
// Rejects drive letters, absolute/UNC paths, parent traversal, non-ASCII or
// INI-comment/invalid Windows filename characters, and any dinput8.dll basename
// (Windows/Wine matches already-loaded DLLs by basename, which would collide
// with this proxy).
inline bool IsValidProxyChainDllPath(std::string_view raw) noexcept {
  if (raw.empty() || raw.size() >= kProxyChainPathCapacity) return false;
  if (raw.front() == '/' || raw.front() == '\\' || raw.back() == '/' || raw.back() == '\\') {
    return false;
  }
  std::size_t segment_start = 0;
  std::size_t segment_count = 0;
  std::string_view last_segment;
  for (std::size_t i = 0; i <= raw.size(); ++i) {
    const bool sep = (i == raw.size()) || raw[i] == '/' || raw[i] == '\\';
    if (!sep) {
      const unsigned char ch = static_cast<unsigned char>(raw[i]);
      if (ch < 0x20 || ch >= 0x7f) return false;
      if (raw[i] == ':' || raw[i] == '*' || raw[i] == '?' || raw[i] == '"' ||
          raw[i] == '<' || raw[i] == '>' || raw[i] == '|' ||
          raw[i] == ';' || raw[i] == '#') {
        return false;
      }
      continue;
    }
    const std::string_view segment = raw.substr(segment_start, i - segment_start);
    if (segment.empty() || segment == "." || segment == "..") return false;
    if (segment.front() == ' ' || segment.back() == ' ' || segment.back() == '.') return false;
    last_segment = segment;
    ++segment_count;
    segment_start = i + 1;
  }
  if (segment_count == 0 || !ProxyEndsWithDll(last_segment)) return false;
  if (ProxyEqualsIgnoreCase(last_segment, "dinput8.dll")) return false;
  return true;
}

inline bool NormalizeProxyChainDllPath(
    std::string_view raw, std::array<char, kProxyChainPathCapacity>& out) noexcept {
  out.fill('\0');
  if (!IsValidProxyChainDllPath(raw)) {
    constexpr std::string_view invalid = "invalid";
    for (std::size_t i = 0; i < invalid.size(); ++i) out[i] = invalid[i];
    return false;
  }
  for (std::size_t i = 0; i < raw.size(); ++i) {
    out[i] = (raw[i] == '\\') ? '/' : raw[i];
  }
  return true;
}

}  // namespace edtrace
