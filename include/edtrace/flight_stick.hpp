#pragma once
#include "edtrace/haptics_config.hpp"

namespace edtrace {
std::array<bool, std::size(kFlightStickModels)> FlightStickAvailability();
bool FlightStickTest(const FlightStickModel& model, int motor = -1, float gain = 1);
void FlightStickPublish(HapticFrame frame) noexcept;
bool FlightStickPoll(const FlightStickModel& model, bool enabled, const HapticsConfig& config, std::uint32_t di_product);
std::string FlightStickDiagnostics();
std::string ControllerHidDiagnostics();
const char* FlightStickRoute() noexcept;
void FlightStickStop() noexcept;
}
