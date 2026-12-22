#pragma once
#include "edtrace/haptics_config.hpp"

namespace edtrace {
inline float TranslateStickMotor(const MotorProfile& motor, HapticFrame frame, float previous, float elapsed) noexcept {
  const auto& w = motor.weights;
  const float body = std::max(frame.low*w.low,frame.high*w.high);
  const float trigger = std::max(frame.left*w.left,frame.right*w.right);
  // Give trigger recoil headroom even while a grip channel carries engine rumble.
  const float target = motor.gain * (body + trigger * (1.f-HapticUnit(body)));
  if (!(target > 0)) return 0;
  const float alpha = target < previous && motor.smoothing_ms > 0 ? 1 - std::exp(-elapsed / motor.smoothing_ms) : 1;
  return std::min(motor.maximum, std::max(motor.minimum, previous + alpha * (target - previous)));
}

inline HapticFrame TranslateStickFrame(const FlightStickModel& model, const FlightStickConfig& profile,
                                       HapticFrame base, HapticFrame grip, HapticFrame previous, float elapsed) noexcept {
  return {model.single() ? 0.f : TranslateStickMotor(profile.base, base, previous.low, elapsed),
          TranslateStickMotor(profile.grip, grip, previous.high, elapsed)};
}
inline HapticFrame TranslateStickFrame(const FlightStickModel& model, const FlightStickConfig& profile,
                                       HapticFrame source, HapticFrame previous, float elapsed) noexcept {
  return TranslateStickFrame(model,profile,source,source,previous,elapsed);
}

std::array<bool, std::size(kFlightStickModels)> FlightStickAvailability();
bool FlightStickTest(const FlightStickModel& model, int motor = -1, float gain = 1);
void FlightStickPublish(HapticFrame frame) noexcept;
bool FlightStickPoll(const FlightStickModel& model, bool enabled, const HapticsConfig& config, std::uint32_t di_product, bool muted);
std::string FlightStickDiagnostics();
std::string ControllerHidDiagnostics();
const char* FlightStickRoute() noexcept;
void FlightStickStop() noexcept;
}
