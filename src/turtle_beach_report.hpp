#pragma once

#include "edtrace/flight_stick_models.hpp"
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}

namespace edtrace {
// Windows may initialize the input ID instead of the vendor output ID.
// Flightdeck ID 4 carries 1030 bytes. Its motor array is on ID 3.
inline UCHAR TurtleBeachMotorReport(const FlightStickModel& model, const HIDP_CAPS& caps,
                                   const HIDP_VALUE_CAPS (&values)[2], USHORT count) {
  const bool original = model.originalVelocityOne();
  if (count != caps.NumberOutputValueCaps || count > 2 ||
      (original && (count != 1 || caps.NumberOutputButtonCaps))) return 0;
  for (USHORT i = 0; i < count; ++i) {
    const auto& value = values[i];
    if (!value.IsRange && value.UsagePage == 0xff && value.NotRange.Usage == 0x20 &&
        value.BitSize == 8 && value.ReportCount == (original ? 40 : 62) &&
        value.LogicalMin == 0 && value.LogicalMax == 255 &&
        (value.ReportID == model.report_id || (original && value.ReportID == 1))) return value.ReportID;
  }
  return 0;
}
}
