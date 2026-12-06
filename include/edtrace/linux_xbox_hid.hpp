#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace edtrace {
std::vector<ControllerChoice> LinuxXboxControllers();

class LinuxXboxHid {
 public:
  LinuxXboxHid() = default;
  ~LinuxXboxHid();
  LinuxXboxHid(const LinuxXboxHid&) = delete;
  LinuxXboxHid& operator=(const LinuxXboxHid&) = delete;
  bool Open(std::string_view id);
  bool Connected() const;
  bool Apply(HapticFrame frame, unsigned milliseconds, bool force = false);

 private:
  int fd_ = -1;
  std::string path_;
  std::array<unsigned char, 9> previous_{};
  std::uint64_t last_write_ = 0;
};
}
