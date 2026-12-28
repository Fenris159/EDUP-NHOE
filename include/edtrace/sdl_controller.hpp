#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <cstdint>
#include <vector>

namespace edtrace {
void PrepareLinuxControllerDiscovery();
bool StartSdlControllerBackend();
void StopSdlControllerBackend();
std::vector<ControllerChoice> SdlControllers();
class SdlOutput {
 public:
  SdlOutput() = default;
  ~SdlOutput();
  SdlOutput(const SdlOutput&) = delete;
  SdlOutput& operator=(const SdlOutput&) = delete;
  unsigned Select(std::string_view id);
  bool Apply(HapticFrame frame, unsigned milliseconds);
  bool DirectHid() const;
  unsigned MotorMask() const;
  std::uint32_t DeviceEpoch() const { return device_epoch_; }
 private:
  void Close();
  bool Rumble(HapticFrame frame, unsigned milliseconds);
  struct Handle;
  Handle* device_ = nullptr;
  std::uint32_t device_epoch_ = 0;
  std::uint64_t hid_retry_at_ = 0;
};
} // namespace edtrace
