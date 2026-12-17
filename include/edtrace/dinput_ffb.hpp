#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/ffb_mapping.hpp"
#include <windows.h>
#include <unknwn.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace edtrace {

using DInput8CreateFn = HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);

inline std::string EncodeDirectInputFfbId(const GUID& guid) {
  static_assert(sizeof(GUID) == 16);
  unsigned char bytes[16]{};
  std::memcpy(bytes, &guid, sizeof(bytes));
  return EncodeControllerId(kDirectInputFfbPrefix, {reinterpret_cast<const char*>(bytes), sizeof(bytes)});
}

inline bool DecodeDirectInputFfbId(std::string_view id, GUID& out) noexcept {
  static_assert(sizeof(GUID) == 16);
  unsigned char bytes[16]{};
  if (!DecodeControllerHexBytes(id, kDirectInputFfbPrefix, bytes, sizeof(bytes))) return false;
  std::memcpy(&out, bytes, sizeof(bytes));
  return true;
}

inline DWORD DirectInputUsbProduct(const GUID& guid) noexcept {
  constexpr unsigned char tail[8] = {0, 0, 'P', 'I', 'D', 'V', 'I', 'D'};
  return !guid.Data2 && !guid.Data3 && std::memcmp(guid.Data4, tail, sizeof(tail)) == 0 ? guid.Data1 : 0;
}

struct DInputFfbStats {
  bool configured = false;
  bool primary = false;
  bool active = false;
  unsigned axes = 0;
  unsigned effects = 0;
  DWORD error = ERROR_NOT_READY;
  std::uint64_t submissions = 0;
  std::uint64_t stops = 0;
};

void DInputFfbConfigure(std::string_view device_id, bool primary, const ForceFeedbackConfig& config,
                        std::uint16_t conflict_vendor = 0, std::uint16_t conflict_product = 0);
void DInputFfbSetConfig(const ForceFeedbackConfig& config) noexcept;
DWORD DInputFfbStart() noexcept;
DWORD DInputFfbStartControlled(DInput8CreateFn factory, HWND fixture_hwnd) noexcept;
void DInputFfbPublish(HapticFrame frame) noexcept;
bool DInputFfbPoll(bool enabled, bool desktop_focused) noexcept;
void DInputFfbStop() noexcept;
DWORD DInputFfbProduct() noexcept;
bool DInputFfbActive() noexcept;
DInputFfbStats DInputFfbGetStats() noexcept;

}  // namespace edtrace
