#pragma once

#include "edtrace/haptic_frame.hpp"
#include <string>
#include <string_view>

namespace edtrace {
inline constexpr unsigned kLinuxDirectHid = 1;
inline constexpr unsigned kSeatTuningBytes = 2048;
#ifdef _WIN32
bool StartLinuxSeat(unsigned index, const std::wstring& directory, std::string profile);
void TuneLinuxSeat(unsigned index, std::string profile);
void PublishLinuxSeat(unsigned index, HapticFrame frame) noexcept;
void StopLinuxSeat(unsigned index) noexcept;
void StopLinuxSeat() noexcept;
unsigned long StartLinuxControllerOutput(const std::wstring& directory, std::string_view id);
struct LinuxControllerStatus {
  unsigned motors = 0, error = 0;
  bool timed_out = false, direct_hid = false, polled = false;
};
LinuxControllerStatus PollLinuxSeat(unsigned index, bool wanted, MotorPulse sample = {}) noexcept;
struct HapticsConfig;
bool PollLinuxRoutes(const std::wstring& directory, bool active, const HapticsConfig& config);
LinuxControllerStatus LinuxRouteStatus(unsigned index) noexcept;
void StopLinuxRoutes() noexcept;
LinuxControllerStatus PollLinuxControllerOutput(bool active) noexcept;
void PublishLinuxControllerOutput(HapticFrame frame) noexcept;
void StopLinuxControllerOutput() noexcept;
#else
int RunLinuxControllerOutput(const char* id, const char* port, const char* token, bool seat = false);
#endif
}
