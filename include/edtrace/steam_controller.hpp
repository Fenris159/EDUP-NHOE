#pragma once
#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <memory>
#include <vector>

namespace edtrace {
void AppendSteamControllers(std::vector<ControllerChoice>& choices, std::string& diagnostics);
unsigned TestSteamController(std::string_view id, int motor, float gain);

// One worker per explicitly selected endpoint. Never wait for HID on the game thread.
class SteamControllerOutput {
  struct Worker;
  std::unique_ptr<Worker> worker_;
public:
  SteamControllerOutput();
  ~SteamControllerOutput();
  unsigned Select(std::string_view id);
  bool Apply(HapticFrame frame, unsigned duration);
  unsigned MotorMask() const;
  unsigned DeviceEpoch() const;
  unsigned Error() const;
  bool DirectHid() const { return MotorMask() != 0; }
};
}
