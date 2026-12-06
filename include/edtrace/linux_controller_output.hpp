#pragma once

#include "edtrace/haptic_frame.hpp"
#include <string>
#include <string_view>

namespace edtrace {
inline constexpr unsigned kLinuxDirectHid = 1;
#ifdef _WIN32
unsigned long StartLinuxControllerOutput(const std::wstring& directory, std::string_view id);
struct LinuxControllerStatus {
  unsigned motors = 0, error = 0;
  bool timed_out = false, direct_hid = false, polled = false;
};
LinuxControllerStatus PollLinuxControllerOutput(bool active) noexcept;
void PublishLinuxControllerOutput(HapticFrame frame) noexcept;
void StopLinuxControllerOutput() noexcept;
#else
int RunLinuxControllerOutput(const char* id, const char* port, const char* token);
#endif
}
