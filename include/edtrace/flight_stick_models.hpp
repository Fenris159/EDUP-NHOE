#pragma once

namespace edtrace {
struct FlightStickModel {
  const char *id, *name, *section;
  unsigned short vendor, product, report_size;
  unsigned char report_id;
  unsigned short part = 0, right_part = 0;
  unsigned char motor_index = 0;

  constexpr bool neo() const { return vendor == 0x044f; }
  constexpr bool turtleBeach() const { return vendor == 0x10f5; }
  constexpr bool originalVelocityOne() const { return turtleBeach() && product == 0x7055; }
  constexpr bool winwing() const { return vendor == 0x4098; }
  constexpr bool ursaMinorStick() const { return winwing() && product >= 0xbc27 && product <= 0xbc2c; }
  constexpr bool viperThrottle() const { return part == 0xb965; }
  constexpr bool pxn() const { return vendor == 0x11ff || vendor == 0x0079; }
  constexpr bool matches(unsigned vid, unsigned pid) const {
    return vid == vendor && product && (pid == product || (vendor == 0x11ff && product == 0x0847 && pid == 0x083d));
  }
  constexpr bool single() const { return winwing() ? !right_part : neo() || pxn() || report_id == 0x64; }
  constexpr unsigned motors() const { return single() ? 1u : 3u; }
};

inline constexpr char kViperThrottleId[] = "winwing-viperace-throttle-2";
inline constexpr FlightStickModel kWinwingAll{
    "winwing-all", "WINWING / WINCTRL - all compatible sticks and throttles", "", 0x4098, 0, 0, 0};
inline constexpr FlightStickModel kFlightStickModels[] = {
    {"velocityone", "Turtle Beach VelocityOne Flightstick", "VelocityOneFlightstick", 0x10f5, 0x7055, 41, 3},
    {"velocityone-ii", "Turtle Beach VelocityOne Flightstick II", "VelocityOneFlightstickII", 0x10f5, 0x7156, 63, 0x64},
    {"velocityone-ii-xbox", "Turtle Beach VelocityOne Flightstick II Xbox", "VelocityOneFlightstickIIXbox", 0x10f5, 0x7150, 63, 0x64},
    {"velocityone-flightdeck", "Turtle Beach VelocityOne Flightdeck Stick", "VelocityOneFlightdeckStick", 0x10f5, 0x7084, 1031, 3},
    {"thrustmaster-hotas-neo", "Thrustmaster T.Flight HOTAS NEO / NEO X", "ThrustmasterHotasNeo", 0x044f, 0x2800, 0, 0},
    {"winwing-32-l", "WINWING URSA MINOR 32 Left", "Winwing32Left", 0x4098, 0xbc27, 14, 2, 0xbf07},
    {"winwing-32-r", "WINWING URSA MINOR 32 Right", "Winwing32Right", 0x4098, 0xbc28, 14, 2, 0xbf08},
    {"winwing-fighter-l", "WINWING URSA MINOR Fighter / Space Left", "WinwingFighterLeft", 0x4098, 0xbc29, 14, 2, 0xbf09},
    {"winwing-fighter-r", "WINWING URSA MINOR Fighter / Space Right", "WinwingFighterRight", 0x4098, 0xbc2a, 14, 2, 0xbf0a},
    {"winwing-space-l", "WINWING URSA MINOR Space Left", "WinwingSpaceLeft", 0x4098, 0xbc2b, 14, 2, 0xbf0b},
    {"winwing-space-r", "WINWING URSA MINOR Space Right", "WinwingSpaceRight", 0x4098, 0xbc2c, 14, 2, 0xbf0c},
    {"winwing-32-throttle-l", "WINWING URSA MINOR 32 Throttle Metal L", "Winwing32ThrottleL", 0x4098, 0xb920, 64, 2, 0xb910, 0xb910},
    {"winwing-32-throttle-r", "WINWING URSA MINOR 32 Throttle Metal R", "Winwing32ThrottleR", 0x4098, 0xb930, 64, 2, 0xb910, 0xb910},
    {"winwing-orion-f16", "WINCTRL Orion2 ViperAce EX (WINWING F-16 + Shaker Kit)", "WinwingOrionF16", 0x4098, 0xbea8, 14, 2, 0xbe07},
    {"winwing-orion-f15ex", "WINWING Orion 2 F-15EX Throttle", "WinwingOrionF15EX", 0x4098, 0xbd64, 14, 2, 0xbf01, 0xbf02},
    // Modular grip. The USB product ID belongs to the assembled base, not the motor.
    {kViperThrottleId, "WINCTRL Orion2 ViperAce Throttle Grip Metal 2.0", "WinwingViperAceThrottle2", 0x4098, 0, 14, 2, 0xb965, 0, 17},
    {"pxn-2113", "PXN-2113", "PXN2113", 0x0079, 0x0006, 8, 0},
    {"pxn-f16", "PXN F16", "PXNF16", 0x11ff, 0x083a, 8, 0},
    {"pxn-2113-pro", "PXN-2113 Pro", "PXN2113Pro", 0x11ff, 0x0837, 8, 0},
    {"pxn-2119-pro", "PXN-2119 Pro", "PXN2119Pro", 0x11ff, 0x0847, 8, 0},
};
}
