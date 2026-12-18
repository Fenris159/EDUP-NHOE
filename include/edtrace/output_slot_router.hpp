#pragma once
#include "edtrace/motor_dispatch.hpp"
#include <cstddef>
#include <cstdint>

namespace edtrace {
// Game-side XInputSetState bindings (defaults match the reference build;
// live launches supply runtime-resolved RVAs). This route never rewrites
// Wine's implementation, which may contain native ARM64EC code.
inline constexpr std::uintptr_t kMotorImportSlotRva = 0x4e64c60;
inline constexpr std::uintptr_t kMotorWwiseSlotRva = 0x611d9d0;
DWORD OutputSlotsStart(std::uintptr_t image, std::size_t size, bool verified,
                       MotorBackend imported, MotorBackend dynamic, MotorBackend wrapper,
                       std::uintptr_t import_slot_rva = kMotorImportSlotRva,
                       std::uintptr_t wwise_slot_rva = kMotorWwiseSlotRva) noexcept;
bool OutputSlotsRefresh() noexcept;
bool OutputSlotsActive() noexcept;
bool OutputSlotsReady() noexcept;
DWORD OutputSlotsError() noexcept;
DWORD OutputSlotsStop() noexcept;
}
