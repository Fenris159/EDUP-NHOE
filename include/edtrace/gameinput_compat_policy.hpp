#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace edtrace {
inline constexpr std::uint32_t kEliteSeries2Vendor = 0x045eu;
inline constexpr std::uint32_t kEliteSeries2Product = 0x0b22u;
inline constexpr std::uint32_t kSteamVirtualVendor = 0x28deu;
inline constexpr std::uint32_t kSteamVirtualProduct = 0x11ffu;

struct CompatDeviceSnapshot {
  bool connected = false;
  bool gamepad = false;
  bool xinput_valid = false;
  std::uint32_t xinput_index = 99;
  std::uint32_t vendor = 0;
  std::uint32_t product = 0;
  std::uint32_t native_motors = 0;
};

struct CompatSelection {
  std::size_t index = static_cast<std::size_t>(-1);
  unsigned matches = 0;
  unsigned connected_gamepads = 0;
  bool steam_alias = false;
};

// Pure selection policy for binding the verified Xbox Elite Series 2 HID trigger
// transport when additional or emulated controllers (such as a VR button Xbox 360
// emulator) are present simultaneously.
//
// Priority order:
// 1. Exactly one direct physical Elite Series 2 (045e:0b22) on any XInput slot 0..3.
//    (Two physical Elites remain ambiguous and are rejected.)
// 2. When no direct 045e:0b22 is visible, exactly one Valve Steam Input virtual
//    gamepad (28de:11ff) on any XInput slot 0..3. Other non-Steam gamepads
//    (e.g. emulated Xbox 360 or virtual uinput button devices) do not block it.
//    The HID transport still independently requires a unique physical xpadneo
//    045e:0b22 descriptor before enabling trigger output.
// 3. When multiple 28de:11ff virtual aliases exist (e.g. Steam Input also wrapped
//    a virtual/emulated Xbox 360), allow the unique slot-0 Steam alias ONLY when
//    sysfs independently confirms a single physical xpadneo Elite Series 2 with
//    zero competing physical rumble-capable gamepads.
inline CompatSelection SelectEliteCompatDevice(const CompatDeviceSnapshot* devices, std::size_t count,
                                               bool overflow, bool exclusive_physical_elite) noexcept {
  constexpr auto kNone = static_cast<std::size_t>(-1);
  CompatSelection out{};
  if (!devices) return out;

  unsigned physical_count = 0, steam_count = 0, steam_slot0_count = 0;
  std::size_t physical_idx = kNone, steam_idx = kNone, steam_slot0_idx = kNone;

  for (std::size_t i = 0; i < count; ++i) {
    const auto& d = devices[i];
    if (d.connected && d.gamepad) ++out.connected_gamepads;
    if (overflow || !d.connected || !d.xinput_valid || d.xinput_index >= 4 || (d.native_motors & 3u) != 3u)
      continue;
    if (d.vendor == kEliteSeries2Vendor && d.product == kEliteSeries2Product) {
      ++physical_count;
      physical_idx = i;
    } else if (d.vendor == kSteamVirtualVendor && d.product == kSteamVirtualProduct) {
      ++steam_count;
      steam_idx = i;
      if (d.xinput_index == 0) {
        ++steam_slot0_count;
        steam_slot0_idx = i;
      }
    }
  }

  if (overflow) return out;

  if (physical_count == 1) {
    out.index = physical_idx;
    out.matches = 1;
    out.steam_alias = false;
    return out;
  }
  if (physical_count > 1) {
    out.matches = physical_count;
    return out;
  }
  if (steam_count == 1) {
    out.index = steam_idx;
    out.matches = 1;
    out.steam_alias = true;
    return out;
  }
  if (steam_count > 1) {
    if (exclusive_physical_elite && steam_slot0_count == 1) {
      out.index = steam_slot0_idx;
      out.matches = 1;
      out.steam_alias = true;
      return out;
    }
    out.matches = steam_count;
  }
  return out;
}

// Evaluates a Linux /sys/class/input/js*/device/uevent payload to determine
// whether it represents a competing physical force-feedback gamepad (distinct
// from the Xbox Elite Series 2 and from virtual/uinput/Steam/non-FF devices).
inline bool IsCompetingPhysicalGamepadUevent(const char* text, std::size_t length) noexcept {
  if (!text || !length) return false;
  bool has_phys = false;
  bool has_nonzero_ff = false;
  bool has_product = false;
  std::uint32_t bus = 0, vendor = 0, product = 0;

  auto parse_hex = [](const char* start, const char* end, std::uint32_t& out) noexcept -> bool {
    if (start >= end) return false;
    std::uint32_t value = 0;
    for (const char* p = start; p < end; ++p) {
      std::uint32_t digit = 0;
      if (*p >= '0' && *p <= '9') digit = static_cast<std::uint32_t>(*p - '0');
      else if (*p >= 'a' && *p <= 'f') digit = static_cast<std::uint32_t>(*p - 'a' + 10);
      else if (*p >= 'A' && *p <= 'F') digit = static_cast<std::uint32_t>(*p - 'A' + 10);
      else return false;
      if (value > 0x0fffffffu) return false;
      value = (value << 4) | digit;
    }
    out = value;
    return true;
  };

  std::size_t at = 0;
  while (at < length) {
    std::size_t end = at;
    while (end < length && text[end] != '\n' && text[end] != '\r') ++end;
    const char* line = text + at;
    const std::size_t line_len = end - at;

    if (line_len > 5 && std::memcmp(line, "PHYS=", 5) == 0) {
      const char* v = line + 5;
      const char* vend = line + line_len;
      if (vend - v >= 2 && v[0] == '"' && vend[-1] == '"') { ++v; --vend; }
      if (vend > v) has_phys = true;
    } else if (line_len > 3 && std::memcmp(line, "FF=", 3) == 0) {
      for (std::size_t i = 3; i < line_len; ++i) {
        const char c = line[i];
        if ((c >= '1' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
          has_nonzero_ff = true;
          break;
        }
      }
    } else if (line_len > 8 && std::memcmp(line, "PRODUCT=", 8) == 0) {
      const char* p = line + 8;
      const char* pend = line + line_len;
      const char* s1 = static_cast<const char*>(std::memchr(p, '/', static_cast<std::size_t>(pend - p)));
      const char* s2 = s1 ? static_cast<const char*>(std::memchr(s1 + 1, '/', static_cast<std::size_t>(pend - (s1 + 1)))) : nullptr;
      const char* s3 = s2 ? static_cast<const char*>(std::memchr(s2 + 1, '/', static_cast<std::size_t>(pend - (s2 + 1)))) : nullptr;
      if (s1 && s2 && parse_hex(p, s1, bus) && parse_hex(s1 + 1, s2, vendor) &&
          parse_hex(s2 + 1, s3 ? s3 : pend, product)) {
        has_product = true;
      }
    }

    while (end < length && (text[end] == '\n' || text[end] == '\r')) ++end;
    at = end;
  }

  // Virtual uinput devices (virtual pointers, virtual button helpers, emulated
  // Xbox 360 pads, Steam Input virtual pads) have no physical bus path (PHYS)
  // or use BUS_VIRTUAL (6) / Steam VID:PID.
  // Non-rumble flight sticks / HOTAS / button boxes have no force-feedback mask.
  if (!has_phys || !has_nonzero_ff || !has_product) return false;
  if (bus == 6u) return false;
  if (vendor == kSteamVirtualVendor && product == kSteamVirtualProduct) return false;
  if (vendor == kEliteSeries2Vendor && (product == kEliteSeries2Product || product == 0x0b00u)) return false;
  return true;
}
}  // namespace edtrace
