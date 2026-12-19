#include "../src/turtle_beach_report.hpp"
#include "edtrace/controller_choice.hpp"

int main() {
  using namespace edtrace;
  HIDP_CAPS caps{};
  HIDP_VALUE_CAPS values[2]{};
  auto& motor = values[0];
  caps.NumberOutputValueCaps = 1;
  motor.UsagePage = 0xff;
  motor.NotRange.Usage = 0x20;
  motor.BitSize = 8;
  motor.LogicalMax = 255;
  motor.ReportCount = 40;
  motor.ReportID = 3;
  const auto& original = *FlightStickForId("velocityone");
  if (TurtleBeachMotorReport(original, caps, values, 1) != 3) return 1;
  motor.ReportID = 1;
  if (TurtleBeachMotorReport(original, caps, values, 1) != 1) return 2;
  motor.ReportCount = 62;
  if (TurtleBeachMotorReport(original, caps, values, 1)) return 3;
  for (auto id : {"velocityone-ii", "velocityone-ii-xbox"}) {
    const auto& model = *FlightStickForId(id);
    motor.ReportID = 1;
    if (TurtleBeachMotorReport(model, caps, values, 1)) return 4;
    motor.ReportID = 0x64;
    if (TurtleBeachMotorReport(model, caps, values, 1) != 0x64) return 5;
  }
  const auto& deck = *FlightStickForId("velocityone-flightdeck");
  caps.NumberOutputValueCaps = 2;
  values[1] = motor;
  values[1].ReportID = 3;
  motor.ReportID = 4;
  motor.ReportCount = 1030;
  if (TurtleBeachMotorReport(deck, caps, values, 2) != 3) return 6;
  values[1].LogicalMax = 127;
  if (TurtleBeachMotorReport(deck, caps, values, 2)) return 7;
  return 0;
}
