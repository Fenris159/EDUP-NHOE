#pragma once
#include <string_view>

namespace edtrace {
struct FlightStickModel {
  const char *id, *name, *section;
  unsigned short vendor, product, report_size;
  unsigned char report_id;
  unsigned short part = 0, right_part = 0;
  unsigned char motor_index = 0;

  constexpr bool mtp() const { return vendor == 0x346e && product == 0x1100; }
  constexpr bool neo() const { return vendor == 0x044f; }
  constexpr bool turtleBeach() const { return vendor == 0x10f5; }
  constexpr bool originalVelocityOne() const { return turtleBeach() && product == 0x7055; }
  constexpr bool winwing() const { return vendor == 0x4098; }
  constexpr bool ursaMinorStick() const { return winwing() && product >= 0xbc27 && product <= 0xbc2c; }
  constexpr bool combatThrottle() const { return winwing() && (product == 0xb940 || product == 0xb970); }
  constexpr bool ursaThrottle() const { return combatThrottle() || (winwing() && part == 0xb910); }
  constexpr bool modularThrottle() const { return part == 0xb965 || part == 0xb955; }
  constexpr bool modular() const { return modularThrottle() || part == 0xbe0f; }
  constexpr bool navos() const { return vendor == 0x36e6; }
  constexpr bool orionGrip() const { return winwing() && (part == 0xbe07 || part == 0xbe0f); }
  constexpr bool throttle() const { return (turtleBeach() && product == 0x7085) || mtp() || (navos() && product == 0xb003) || ursaThrottle() || modularThrottle() || part == 0xbf01 || part == 0xbf03; }
  constexpr bool linuxDriver() const { return !report_size && !winwing(); }
  constexpr bool linuxOutput() const { return !winwing() || part; }
  constexpr bool acceptsUsage(unsigned page, unsigned usage) const {
    if (mtp() || (winwing() && throttle()) || (navos() && throttle())) return (page == 1 && (usage == 4 || usage == 5 || usage == 8)) || page == 2;
    return page == 1 && (usage == 4 || (pxn() && !navos() && usage == 5));
  }
  constexpr bool outputSize(unsigned bytes) const {
    if (navos()) return bytes == 55 || bytes == 64;
    return throttle() || orionGrip() ? bytes == 14 || bytes == 64 : bytes == report_size;
  }
  constexpr bool pxn() const { return navos() || vendor == 0x11ff || vendor == 0x0079; }
  constexpr bool dragonRise() const { return vendor == 0x0079 || (vendor == 0x11ff && product == 0x3331); }
  constexpr bool matches(unsigned vid, unsigned pid) const {
    return vid == vendor && product && (pid == product || (vendor == 0x11ff && product == 0x0847 && pid == 0x083d));
  }
  constexpr bool single() const { return winwing() ? !right_part : mtp() || linuxDriver() || pxn() || report_id == 0x64; }
  constexpr unsigned motors() const { return single() ? 1u : 3u; }
};

template<class Write>
inline bool WriteWinwingMotors(const FlightStickModel& model, unsigned char left, unsigned char right, Write write) {
  const auto send = [&](unsigned short part, unsigned char index, unsigned char strength) {
    const unsigned char report[64]{model.report_id, static_cast<unsigned char>(part),
        static_cast<unsigned char>(part >> 8), 0, 0, 3, 0x49, index, strength};
    return write(report, strength);
  };
  if (model.single()) return send(model.part, model.motor_index, right);
  const bool first = send(model.part, model.ursaThrottle() ? 14 : model.motor_index, left);
  return send(model.right_part, model.ursaThrottle() ? 16 : model.motor_index, right) && first;
}

// Cockpit ComOperProductType, sector 1. Require a checksummed T00 reply
// from the root before enabling THCtrl_Motor on the USB serial interface.
inline constexpr unsigned char kMtpIdentify[]{0x7e, 1, 7, 0x12, 1, 0xa6};
inline unsigned char MtpChecksum(const unsigned char* data, unsigned length) {
  unsigned char sum = 13;
  while (length--) sum += *data++;
  return sum;
}
inline bool MtpIdentified(const unsigned char* data, unsigned length) {
  for (; length >= 22; --length, ++data)
    if (data[0] == 0x7e && data[1] == 17 && data[2] == 0x87 && data[3] == 0x21 &&
        data[4] == 1 && data[5] == 'T' && data[6] == '0' && data[7] == '0' && !data[8] &&
        MtpChecksum(data, 21) == data[21]) return true;
  return false;
}

template<class Write>
inline bool WriteStickMotors(const FlightStickModel& model, unsigned char id,
                             unsigned char base, unsigned char grip, Write write) {
  if (model.winwing()) return WriteWinwingMotors(model, base, grip, write);
  if (model.mtp()) {
    unsigned char report[12]{0x7e, 7, 36, 0x12, 9};
    report[5] = static_cast<unsigned char>((grip * 100u + 254u) / 255u);
    report[9] = grip ? 150 : 0;
    report[11] = MtpChecksum(report, 11);
    return write(report, grip);
  }
  if (model.navos()) {
    // NEXUS F20 telemetry, interface 0. The second byte selects live output.
    const unsigned char report[64]{id, 0xff, model.motor_index, grip};
    return write(report, grip);
  }
  if (model.dragonRise()) {
    if (grip < 16) {
      const unsigned char stop[8]{0, 0xf3};
      return write(stop, 0);
    }
    const unsigned char levels[8]{0, 0x51, 0, grip, 0, grip};
    const unsigned char apply[8]{0, 0xfa, 0xfe};
    return write(levels, grip) && write(apply, grip);
  }
  if (model.pxn()) {
    const unsigned char report[8]{0, 5, 1, grip, grip};
    return write(report, grip);
  }
  if (!model.turtleBeach() || model.linuxDriver()) return false;
  if (model.single()) {
    unsigned char report[63]{id, 0xb1, 0x0a, 0, grip};
    report[5] = grip ? 150 : 0;
    return write(report, grip);
  }
  unsigned char report[1031]{id, 0x21, 1, base};
  const bool first = write(report, base);
  report[2] = 2;
  report[3] = grip;
  return write(report, grip) && first;
}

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
    {"winwing-combat-throttle", "WINCTRL URSA MINOR Combat Throttle Metal", "WinwingCombatThrottle", 0x4098, 0xb940, 64, 2, 0xb904, 0xb908},
    {"winwing-combat-throttle-ex", "WINCTRL URSA MINOR Combat Throttle Metal.EX", "WinwingCombatThrottleEX", 0x4098, 0xb970, 64, 2, 0xb904, 0xb908},
    {"winwing-orion-f16", "WINCTRL Orion2 ViperAce EX (WINWING F-16 + Shaker Kit)", "WinwingOrionF16", 0x4098, 0xbea8, 14, 2, 0xbe07},
    {"winwing-orion-mfssb", "WINCTRL Orion2 MFSSB ViperAce EX (Shaker Kit)", "WinwingOrionMFSSB", 0x4098, 0xbeaa, 14, 2, 0xbe07},
    {"winwing-carrierace-grip-2", "WINCTRL CarrierAce Joystick Grip R.Metal 2.0", "WinwingCarrierAceGrip2", 0x4098, 0xbea2, 14, 2, 0xbe0f, 0, 1},
    {"winwing-orion-f15ex", "WINWING Orion 2 F-15EX Throttle", "WinwingOrionF15EX", 0x4098, 0xbd64, 14, 2, 0xbf01, 0xbf02},
    {"winwing-orion-f15e", "WINCTRL Orion2 StrikeAce E (F-15E right throttle)", "WinwingOrionF15E", 0x4098, 0xbd65, 14, 2, 0xbf03},
    // Modular grips can also appear under the assembled base's shared USB ID.
    {"winwing-carrierace-throttle-2", "WINCTRL Orion2 CarrierAce Throttle Grip Metal 2.0", "WinwingCarrierAceThrottle2", 0x4098, 0x72a9, 14, 2, 0xb955, 0xb954, 1},
    {kViperThrottleId, "WINCTRL Orion2 ViperAce Throttle Grip Metal 2.0", "WinwingViperAceThrottle2", 0x4098, 0, 14, 2, 0xb965, 0, 17},
    {"moza-mtp", "MOZA MTP Throttle", "MozaMTP", 0x346e, 0x1100, 12, 0x7e},
    {"pxn-fx20-s", "PXN NAVOS FX20 S Flight Stick", "PXNFX20S", 0x36e6, 0xb001, 55, 0x24, 0, 0, 0x28},
    {"pxn-fx20-t", "PXN NAVOS FX20 T Throttle", "PXNFX20T", 0x36e6, 0xb003, 55, 0x24, 0, 0, 0x37},
    {"speedlink-phantom-hawk", "Speedlink Phantom Hawk", "SpeedlinkPhantomHawk", 0x11ff, 0x3331, 8, 0},
    {"speedlink-black-widow", "Speedlink Black Widow", "SpeedlinkBlackWidow", 0, 0, 0, 0},
    {"speedlink-dark-tornado", "Speedlink Dark Tornado", "SpeedlinkDarkTornado", 0, 0, 0, 0},
    {"hori-ace-combat-7", "HORI Ace Combat 7 Flight Stick (PS4)", "HoriAceCombat7", 0x0f0d, 0, 0, 0},
    {"velocityone-flightdeck-throttle", "Turtle Beach VelocityOne Flightdeck Throttle", "VelocityOneFlightdeckThrottle", 0x10f5, 0x7085, 0, 0},
    {"pxn-2113", "PXN-2113", "PXN2113", 0x0079, 0x0006, 8, 0},
    {"pxn-f16", "PXN F16", "PXNF16", 0x11ff, 0x083a, 8, 0},
    {"pxn-2113-pro", "PXN-2113 Pro", "PXN2113Pro", 0x11ff, 0x0837, 8, 0},
    {"pxn-2119-pro", "PXN-2119 Pro", "PXN2119Pro", 0x11ff, 0x0847, 8, 0},
};

// REQUEST_DEVICE_HW replies identify attached parts by address, in any order.
struct OrionGrip {
  bool replied = false, left = false, right = false;
  unsigned short receive(const unsigned char* report, unsigned bytes) {
    if (bytes < 11 || report[0] != 2 || report[5] != 5 || report[6] != 1 || report[4]) return 0;
    const unsigned part = (report[1] | report[2] << 8 | report[3] << 16) - 0x1000u;
    if (part > 0xffff) return 0;
    replied = true;
    if (part == 0xb965 || part == 0xbe0f) return part;
    left |= part == 0xb955;
    right |= part == 0xb954;
    return left && right ? 0xb955 : 0;
  }
};

template<class Char>
inline unsigned short OrionGripName(const Char* name) {
  char compact[256];
  unsigned n = 0;
  for (; *name && n < sizeof(compact); ++name) {
    auto ch = *name;
    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
    if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) compact[n++] = static_cast<char>(ch);
  }
  const std::string_view text(compact, n);
  const auto has = [&](const char* key) { return text.find(key) != text.npos; };
  if (has("CARRIERACEJOYSTICKGRIPRMETAL2") || has("JGRIPNAVY2")) return 0xbe0f;
  if (has("CARRIERACETHROTTLEGRIPMETAL2") || (has("CARRIERTGMETL") && has("CARRIERTGMETR"))) return 0xb955;
  if (has("VIPERACETHROTTLEGRIPMETAL2") || has("VIPERTGMET2") || has("VIPERACETGMET2") ||
      has("VIPERTGMETAL2") || has("VIPERACETGMETAL2") || has("VIPERACEMETALTHROTTLEGRIP2")) return 0xb965;
  return 0;
}
}
