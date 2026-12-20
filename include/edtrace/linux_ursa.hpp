#pragma once
#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <cstdio>
#include <filesystem>
#include <vector>

namespace edtrace {
inline const FlightStickModel* LinuxUrsaModel(const char* line) {
  unsigned product;
  if (std::sscanf(line, "HID_ID=0003:00004098:%x", &product) == 1)
    for (const auto& model : kFlightStickModels)
      if (model.ursaMinorStick() && model.product == product) return &model;
  return nullptr;
}
bool LinuxUrsaMotorInterface(const std::filesystem::path& node, const FlightStickModel& model);
void AppendLinuxUrsaSticks(std::vector<ControllerChoice>& choices, std::string& diagnostics);

class LinuxUrsaOutput {
 public:
  LinuxUrsaOutput() = default;
  ~LinuxUrsaOutput();
  LinuxUrsaOutput(const LinuxUrsaOutput&) = delete;
  LinuxUrsaOutput& operator=(const LinuxUrsaOutput&) = delete;
  unsigned Select(std::string_view id);
  bool Apply(HapticFrame frame, unsigned milliseconds);
  bool DirectHid() const { return fd_ >= 0; }
  unsigned MotorMask() const { return DirectHid() ? 1u : 0u; }
  std::uint32_t DeviceEpoch() const { return epoch_; }
 private:
  void Close();
  const FlightStickModel* model_ = nullptr;
  std::string path_;
  int fd_ = -1;
  unsigned char level_ = 0;
  std::uint32_t epoch_ = 0;
};
}
