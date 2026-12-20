#pragma once
#include "edtrace/haptics_config.hpp"

namespace edtrace {
inline float TranslateStickMotor(const MotorProfile& motor, HapticFrame frame, float previous, float elapsed) noexcept {
  const auto& w = motor.weights;
  const float target = motor.gain * std::max({frame.low * w.low, frame.high * w.high,
                                             frame.left * w.left, frame.right * w.right});
  if (!(target > 0)) return 0;
  const float alpha = motor.smoothing_ms > 0 ? 1 - std::exp(-elapsed / motor.smoothing_ms) : 1;
  return std::min(motor.maximum, std::max(motor.minimum, previous + alpha * (target - previous)));
}

std::array<bool, std::size(kFlightStickModels)> FlightStickAvailability();
bool FlightStickTest(const FlightStickModel& model, int motor = -1, float gain = 1);
void FlightStickPublish(HapticFrame frame) noexcept;
bool FlightStickPoll(const FlightStickModel& model, bool enabled, const HapticsConfig& config, std::uint32_t di_product);
std::string FlightStickDiagnostics();
std::string ControllerHidDiagnostics();
const char* FlightStickRoute() noexcept;
void FlightStickStop() noexcept;
}
