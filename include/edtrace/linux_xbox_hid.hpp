#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include "edtrace/xbox_rumble_queue.hpp"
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
  XboxRumbleQueue queue_;
};
}
