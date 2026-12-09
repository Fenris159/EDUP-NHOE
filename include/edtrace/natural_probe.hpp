#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
namespace edtrace {
enum class ShipMotionResult;
DWORD NaturalProbeStart(std::uintptr_t base, bool verified, const std::wstring& directory,
                        std::uintptr_t index_global_rva = 0x6115698,
                        std::uintptr_t bus_vtable_rva = 0x58a4320) noexcept;
DWORD NaturalProbeStop(DWORD timeout_ms) noexcept;
// Signal restoration and poll completion without blocking other stop retries.
bool NaturalProbePollStop(DWORD& result) noexcept;
// Persistent authored restoration: no diagnostic effect posts, marker enable or
// three-minute timeout. Contextual state gates remain in the native mixer.
DWORD NaturalRestorationStart(std::uintptr_t base, bool verified, const std::wstring& directory,
                              bool (*headroom_ready)() noexcept,
                              std::uintptr_t index_global_rva = 0x6115698,
                              std::uintptr_t bus_vtable_rva = 0x58a4320) noexcept;
struct NaturalRestorationStatus {
  DWORD error;
  bool enabled;
  bool owns_change;
  bool root_seen;
  bool layout_mismatch;
};
NaturalRestorationStatus NaturalRestorationGetStatus() noexcept;
ShipMotionResult PostAuthoredShipMotion(std::uint32_t event, std::uint64_t object) noexcept;
bool CancelAuthoredShipMotion(std::uint64_t object) noexcept;
void ServiceAuthoredShipMotion() noexcept;
}
