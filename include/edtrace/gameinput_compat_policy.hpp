#pragma once
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <system_error>

namespace edtrace {
inline constexpr std::uint32_t kEliteSeries2Vendor = 0x045eu;
inline constexpr std::uint32_t kEliteSeries2Product = 0x0b22u;
inline constexpr std::uint32_t kXboxSeriesBluetoothProduct = 0x0b13u;
inline constexpr std::uint32_t kXpadneoProduct = 0x028eu;
inline constexpr std::uint32_t kSteamVirtualVendor = 0x28deu;
inline constexpr std::uint32_t kSteamVirtualProduct = 0x11ffu;

struct XboxBluetoothDescriptor {
  std::uint32_t product;
  std::size_t size;
  std::array<unsigned char, 32> sha256;
};

// These xpadneo descriptors expose output report 3 with eight payload bytes:
// enables, four actuator amplitudes, duration, delay, and repeat.
// Upstream captures: atar-axis/xpadneo@75158dd, docs/descriptors.
inline constexpr XboxBluetoothDescriptor kXboxBluetoothDescriptors[] = {
  {kEliteSeries2Product, 464, {{
    0x54,0x3e,0xe3,0x8c,0x91,0x05,0x6a,0x03,0xde,0xc4,0x54,0xf9,0x7a,0x63,0x02,0x1c,
    0x6d,0x3b,0xb9,0x04,0x71,0x8d,0xef,0xdd,0x9c,0x98,0xb5,0x9e,0xd0,0x6d,0xa5,0xdc}}},
  {kEliteSeries2Product, 464, {{
    0xb3,0x9d,0x28,0x6b,0xb3,0x73,0x45,0xc4,0xf0,0x5e,0xb6,0xd3,0x6a,0x57,0x7f,0xf1,
    0x07,0x59,0x39,0x1c,0x2a,0xc2,0xe2,0xb9,0xfd,0xb9,0xc7,0x71,0x14,0x5e,0xb4,0x60}}},
  {kXboxSeriesBluetoothProduct, 283, {{
    0xa6,0x81,0xe2,0xcb,0x8b,0x5d,0x94,0x66,0xf2,0x58,0xe2,0xf0,0x7f,0x0f,0xcc,0x51,
    0x8e,0xc4,0x38,0x23,0x1a,0xf1,0xb6,0x1b,0x12,0x5c,0x21,0x3d,0x2c,0x62,0xe1,0x65}}},
  {0x0b05u, 1038, {{
    0x4b,0x64,0xb7,0xeb,0x4b,0xd6,0x85,0x59,0x9e,0x34,0x25,0xf9,0x9b,0x46,0x22,0x6f,
    0x91,0xc7,0x82,0xdb,0x85,0x5f,0xf4,0x40,0xa9,0x5c,0xdf,0x7e,0x84,0x17,0xb7,0xc6}}},
  {0x02fdu, 307, {{
    0xaf,0xe7,0x56,0xe4,0x92,0x95,0x6a,0xba,0x88,0x76,0xf0,0xf5,0x35,0xa2,0xbf,0x74,
    0x0c,0x06,0x7e,0x61,0xd4,0xa8,0xaa,0x89,0x8c,0xd0,0xb0,0x59,0x7f,0x48,0xf5,0x8a}}},
  {0x02fdu, 335, {{
    0x0b,0xba,0xdf,0x0d,0x35,0x5a,0x64,0x48,0xbb,0x2d,0xce,0xa6,0x3e,0xd4,0x14,0xb2,
    0x20,0x57,0xeb,0x6a,0x7a,0x5e,0x95,0xc1,0x28,0x4f,0x85,0x18,0x41,0x36,0x06,0x89}}},
};

inline bool IsXboxBluetoothProduct(std::uint32_t product) noexcept {
  for (const auto& descriptor : kXboxBluetoothDescriptors) if (descriptor.product == product) return true;
  return false;
}

// Takes a hidraw device uevent and returns the reported product, or zero for other devices.
// xpadneo reports every pad as an Xbox 360 controller (028E), so this product names no model.
// The report descriptor does. Only xpadneo exposes the verified report layout.
inline std::uint32_t XpadneoXboxUevent(std::string_view text) noexcept {
  bool driver = false;
  std::uint32_t product = 0;
  while (!text.empty()) {
    const auto end = text.find('\n');
    const auto line = text.substr(0, end);
    constexpr std::string_view id = "HID_ID=0005:0000045E:0000";
    driver |= line == "DRIVER=xpadneo";
    if (line.size() == id.size() + 4 && line.substr(0, id.size()) == id) {
      const auto parsed = std::from_chars(line.data() + id.size(), line.data() + line.size(), product, 16);
      if (parsed.ec != std::errc{} || parsed.ptr != line.data() + line.size()) return 0;
    }
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
  }
  return driver ? product : 0;
}

// Returns the model a verified descriptor belongs to, or zero.
inline std::uint32_t XboxBluetoothDescriptorProduct(std::size_t size,
                                                    const std::array<unsigned char, 32>& sha256) noexcept {
  for (const auto& descriptor : kXboxBluetoothDescriptors)
    if (descriptor.size == size && descriptor.sha256 == sha256) return descriptor.product;
  return 0;
}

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
  // The physical pad behind this device must be identified through sysfs.
  bool virtual_pad = false;
};

// The verified Elite 2 keeps its existing route around virtual VR devices.
// Other Bluetooth Xbox profiles may take over only at the primary XInput slot.
// The HID endpoint is independently verified before any of these candidates
// are allowed to claim trigger output.
//
// Priority order:
// 1. A unique eligible direct Xbox device. Multiple direct candidates are ambiguous.
// 2. When no eligible direct device is visible, exactly one Valve Steam Input virtual
//    gamepad (28de:11ff) on any XInput slot 0..3. Other non-Steam gamepads
//    (e.g. emulated Xbox 360 or virtual uinput button devices) do not block it.
//    The HID transport still independently requires a unique physical xpadneo
//    Xbox descriptor and checks for competing physical controllers.
// 3. When multiple 28de:11ff virtual aliases exist (e.g. Steam Input also wrapped
//    a virtual/emulated Xbox 360), allow the unique slot-0 Steam alias ONLY when
//    sysfs independently confirms a single supported physical Xbox pad with
//    zero competing physical rumble-capable gamepads.
// 4. Without any of these, a single primary 045e:028e pad under the same sysfs
//    confirmation. xpadneo gives its controllers that ID, and so do emulated pads.
inline CompatSelection SelectXboxCompatDevice(const CompatDeviceSnapshot* devices, std::size_t count,
                                              bool overflow, bool exclusive_physical_xbox) noexcept {
  constexpr auto kNone = static_cast<std::size_t>(-1);
  CompatSelection out{};
  if (!devices) return out;

  unsigned physical_count = 0, steam_count = 0, steam_slot0_count = 0, xpadneo_count = 0;
  std::size_t physical_idx = kNone, steam_idx = kNone, steam_slot0_idx = kNone, xpadneo_idx = kNone;
  bool native_primary = false;

  for (std::size_t i = 0; i < count; ++i) {
    const auto& d = devices[i];
    if (d.connected && d.gamepad) ++out.connected_gamepads;
    if (overflow || !d.connected || !d.gamepad || !d.xinput_valid || d.xinput_index >= 4 ||
        (d.native_motors & 3u) != 3u)
      continue;
    if ((d.native_motors & 12u) == 12u) {
      native_primary |= d.xinput_index == 0;
      continue;
    }
    if (d.vendor == kEliteSeries2Vendor && IsXboxBluetoothProduct(d.product) &&
        (d.product == kEliteSeries2Product || d.xinput_index == 0)) {
      ++physical_count;
      physical_idx = i;
    } else if (d.vendor == kEliteSeries2Vendor && d.product == kXpadneoProduct) {
      ++xpadneo_count;
      if (d.xinput_index == 0) xpadneo_idx = i;
    } else if (d.vendor == kSteamVirtualVendor && d.product == kSteamVirtualProduct) {
      ++steam_count;
      steam_idx = i;
      if (d.xinput_index == 0) {
        ++steam_slot0_count;
        steam_slot0_idx = i;
      }
    }
  }

  if (overflow || native_primary) return out;

  if (physical_count == 1) {
    out.index = physical_idx;
    out.matches = 1;
    return out;
  }
  if (physical_count > 1) {
    out.matches = physical_count;
    return out;
  }
  if (steam_count == 1) {
    out.index = steam_idx;
    out.matches = 1;
    out.virtual_pad = true;
    return out;
  }
  if (steam_count > 1) {
    if (exclusive_physical_xbox && steam_slot0_count == 1) {
      out.index = steam_slot0_idx;
      out.matches = 1;
      out.virtual_pad = true;
      return out;
    }
    out.matches = steam_count;
    return out;
  }
  if (xpadneo_idx != kNone) {
    out.matches = xpadneo_count;
    if (exclusive_physical_xbox && xpadneo_count == 1) {
      out.index = xpadneo_idx;
      out.virtual_pad = true;
    }
  }
  return out;
}

// Evaluates a Linux evdev uevent payload for a competing physical rumble pad.
// The confirmed endpoint's own entry and virtual/non-rumble devices are ignored.
inline bool IsCompetingPhysicalGamepadUevent(const char* text, std::size_t length,
                                           std::string_view selected_address = {}) noexcept {
  if (!text || !length) return false;
  bool has_phys = false;
  bool has_nonzero_ff = false;
  bool has_product = false;
  bool selected_endpoint = false;
  bool has_unique_id = false;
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

    const bool phys = line_len > 5 && std::memcmp(line, "PHYS=", 5) == 0;
    const bool uniq = line_len > 5 && std::memcmp(line, "UNIQ=", 5) == 0;
    if (phys || uniq) {
      const char* v = line + 5;
      const char* vend = line + line_len;
      if (vend - v >= 2 && v[0] == '"' && vend[-1] == '"') { ++v; --vend; }
      if (vend > v) {
        has_phys |= phys;
        has_unique_id |= uniq;
      }
      if (selected_address.size() == 17 && vend - v == 17) {
        bool same = true;
        for (std::size_t i = 0; i < 17; ++i) {
          const char c = v[i];
          same &= (c >= 'A' && c <= 'F' ? c + ('a' - 'A') : c) == selected_address[i];
        }
        selected_endpoint |= same;
      }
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
  if ((!has_phys && !has_unique_id) || !has_nonzero_ff || !has_product || selected_endpoint) return false;
  if (bus == 6u) return false;
  if (vendor == kSteamVirtualVendor && product == kSteamVirtualProduct) return false;
  if (selected_address.empty() && vendor == kEliteSeries2Vendor &&
      (product == kEliteSeries2Product || product == 0x0b00u)) return false;
  return true;
}
}  // namespace edtrace
