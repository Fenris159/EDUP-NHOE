#include "edtrace/feedback_mix.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/seat.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

bool Near(float a, float b, float eps = 0.002f) {
  return std::fabs(a - b) <= eps;
}

void TestSeatProfileRoundTripAndValidation() {
  using namespace edtrace;
  using seat::Profile;

  Profile off{};
  Check(off.Encode() == "off", "off profile encodes to off");
  Check(Profile::Parse("off").model == seat::Off, "off parses back to Off");

  // Compact encoding (default MotorLevels omitted)
  Profile hf8{};
  hf8.model = seat::HF8;
  hf8.gain = 30;
  hf8.hz = 42;
  hf8.ship = true;
  hf8.srv = true;
  hf8.landing = true;
  hf8.damage = true;
  hf8.zones = "PPBBBBPP";
  hf8.id = "hf8-com3";
  hf8.strength = {100, 80, 55, 95, 90, 75, 85, 70};
  const auto encoded_default_motors = hf8.Encode();
  const auto parsed_default_motors = Profile::Parse(encoded_default_motors);
  Check(parsed_default_motors.model == seat::HF8 && parsed_default_motors.gain == 30 &&
        parsed_default_motors.hz == 42 && parsed_default_motors.ship && parsed_default_motors.srv &&
        parsed_default_motors.landing && parsed_default_motors.damage &&
        parsed_default_motors.zones == "PPBBBBPP" && parsed_default_motors.id == "hf8-com3" &&
        parsed_default_motors.strength == hf8.strength &&
        parsed_default_motors.motors.activity == MotorLevels{}.activity,
        "HF8 profile round-trips cleanly with compact default motors");

  // Non-default 24-entry MotorLevels encoding
  hf8.motors.activity[0][0] = 40;
  hf8.motors.activity[1][3] = 75;
  hf8.motors.activity[2][7] = 0;
  const auto encoded_custom_motors = hf8.Encode();
  Check(encoded_custom_motors.size() > encoded_default_motors.size(),
        "non-default MotorLevels appends 24 per-activity motor values");
  const auto parsed_custom_motors = Profile::Parse(encoded_custom_motors);
  Check(parsed_custom_motors.model == seat::HF8 &&
        parsed_custom_motors.motors.activity[0][0] == 40 &&
        parsed_custom_motors.motors.activity[1][3] == 75 &&
        parsed_custom_motors.motors.activity[2][7] == 0 &&
        parsed_custom_motors.motors.activity[0][1] == 100,
        "24-entry MotorLevels round-trips cleanly");

  // Validation rejections
  Check(Profile::Parse("0 15 40 1 1 0 0 P id").model == seat::Off, "model=0 rejected");
  Check(Profile::Parse("9 15 40 1 1 0 0 P id").model == seat::Off, "out-of-range model rejected");
  Check(Profile::Parse("1 0 40 1 1 0 0 PPBBBBPP id").model == seat::Off, "gain=0 rejected");
  Check(Profile::Parse("1 61 40 1 1 0 0 PPBBBBPP id").model == seat::Off, "gain>60 rejected");
  Check(Profile::Parse("1 20 24 1 1 0 0 PPBBBBPP id").model == seat::Off, "hz<25 rejected");
  Check(Profile::Parse("1 20 81 1 1 0 0 PPBBBBPP id").model == seat::Off, "hz>80 rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 PPBBBBPPZ id").model == seat::Off, "zones>8 rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 PPQ id").model == seat::Off, "invalid zone char rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 P id 101 75 60 100 100 85 100 100").model == seat::Off,
        "strength>100 rejected");
  Check(Profile::Parse(encoded_custom_motors + " 99").model == seat::Off, "trailing extra token rejected");
}

void TestSeatMixAndChannelsAllModels() {
  using namespace edtrace;
  using seat::Profile;

  // Silence MUST return exact zero HapticFrame in Ship (0), SRV (1), AND OnFoot (2)
  // so lock-contended Relay::Publish recognizes stop frames via !HapticNonzero(frame).
  Profile hf8{};
  hf8.model = seat::HF8;
  hf8.gain = 50;
  hf8.ship = hf8.srv = hf8.landing = hf8.damage = true;
  hf8.zones = "PPBBBBPP";
  hf8.id = "linux-hf8";
  for (int mode : {-1, 0, 1, 2}) {
    const auto mix = hf8.Mix({}, mode);
    Check(!HapticNonzero(mix), "silent SeatEffects produces exact zero HapticFrame across all modes");
    const auto levels = hf8.Channels(mix);
    for (float level : levels) Check(level == 0.0f, "zero mix produces zero levels on all channels");
  }

  // Ship boost asymmetry: pan = 0.45 * boost, back = 1.0 * boost
  SeatEffects boost_fx{};
  boost_fx.boost = 0.80f;
  const auto boost_mix = hf8.Mix(boost_fx, 0);
  Check(Near(boost_mix.low, 0.80f * 0.45f) && Near(boost_mix.high, 0.80f) && boost_mix.left == 0.0f,
        "ship boost drives pan at 45% and back at 100%");
  const auto boost_ch = hf8.Channels(boost_mix);
  Check(Near(boost_ch[0], 0.80f * 0.45f * 0.50f) && Near(boost_ch[1], 0.80f * 0.45f * 0.50f) &&
        Near(boost_ch[2], 0.80f * 0.50f) && Near(boost_ch[5], 0.80f * 0.50f) &&
        Near(boost_ch[6], 0.80f * 0.45f * 0.50f) && Near(boost_ch[7], 0.80f * 0.45f * 0.50f),
        "HF8 Channels map pan/back boost asymmetry across PPBBBBPP with gain scaling");

  // Individual motor scaling by activity (Ship vs SRV)
  hf8.motors.activity[0][2] = 50;  // Ship back motor 2 halved
  hf8.motors.activity[1][2] = 25;  // SRV back motor 2 quartered
  const auto boost_scaled = hf8.Channels(boost_mix);
  Check(Near(boost_scaled[2], 0.80f * 0.50f * 0.50f) && Near(boost_scaled[3], 0.80f * 0.50f),
        "Ship individual motor level scales only that motor");
  SeatEffects srv_fx{};
  srv_fx.srv = 0.60f;
  const auto srv_ch = hf8.Channels(hf8.Mix(srv_fx, 1));
  Check(Near(srv_ch[2], 0.60f * 0.50f * 0.25f) && Near(srv_ch[3], 0.60f * 0.50f),
        "SRV mode uses activity[1] individual motor scaling");

  // Multi-zone OnFoot incoming damage picks ONE active back motor and skips muted back motors
  Profile freyja{};
  freyja.model = seat::Freyja;
  freyja.gain = 40;
  freyja.landing = true;
  freyja.damage = true;
  freyja.zones = "PPBBBB";
  freyja.id = "freyja";
  freyja.motors.activity[2][2] = 0;
  freyja.motors.activity[2][3] = 0;
  freyja.motors.activity[2][4] = 0;
  freyja.motors.activity[2][5] = 80;  // only back motor 5 enabled on foot
  SeatEffects hit_fx{};
  hit_fx.hit = 0.90f;
  hit_fx.hit_start = 12345;
  const auto hit_ch = freyja.Channels(freyja.Mix(hit_fx, 2));
  Check(hit_ch[0] == 0.0f && hit_ch[1] == 0.0f && hit_ch[2] == 0.0f &&
        hit_ch[3] == 0.0f && hit_ch[4] == 0.0f && Near(hit_ch[5], 0.90f * 0.40f * 0.80f),
        "multi-zone on-foot hit skips muted back motors and targets the active back motor");

  // Pan-only ButtKicker: damage=false defaults hits muted; damage=true routes hits to pan motor 0
  Profile bk{};
  bk.model = seat::ButtKicker;
  bk.gain = 50;
  bk.landing = true;
  bk.damage = false;
  bk.zones = "P";
  bk.id = "bk-audio";
  Check(!HapticNonzero(bk.Mix(hit_fx, 2)), "pan-only seat with damage=false mutes on-foot incoming hits");
  bk.damage = true;
  bk.strength[7] = 60;
  const auto bk_hit_ch = bk.Channels(bk.Mix(hit_fx, 2));
  Check(Near(bk_hit_ch[0], 0.90f * 0.60f * 0.50f) && bk_hit_ch[1] == 0.0f,
        "pan-only seat with damage=true routes on-foot hits onto pan motor 0");

  // Landing routes strictly to pan zones, never back-only zones
  SeatEffects land_fx{};
  land_fx.landing = 0.70f;
  const auto land_ch = freyja.Channels(freyja.Mix(land_fx, 2));
  Check(Near(land_ch[0], 0.70f * 0.40f) && Near(land_ch[1], 0.70f * 0.40f) &&
        land_ch[2] == 0.0f && land_ch[5] == 0.0f,
        "on-foot landing drives pan motors only on multi-zone seats");

  // Disabled zone 'X' stays zero in Custom / ShakeKit / UShake6
  Profile custom{};
  custom.model = seat::Custom;
  custom.gain = 40;
  custom.ship = true;
  custom.zones = "PXBA";
  custom.id = "custom-4ch";
  const auto custom_ch = custom.Channels(custom.Mix(boost_fx, 0));
  Check(Near(custom_ch[0], 0.80f * 0.45f * 0.40f) && custom_ch[1] == 0.0f &&
        Near(custom_ch[2], 0.80f * 0.40f) && Near(custom_ch[3], 0.80f * 0.40f),
        "zone X stays silent while P, B, and A map pan, back, and max(pan,back)");
}

void TestHf8PadCommandsFadeFloor() {
  using namespace edtrace::seat;
  int previous[8]{};
  Levels silent_noise{};
  silent_noise[0] = 0.001f;  // <0.5% while previously silent -> stays silent
  Check(PadCommands(silent_noise, previous).empty() && previous[0] == 0,
        "previously silent HF8 motor stays silent on sub-0.5% noise");

  Levels start{};
  start[0] = 0.25f;
  Check(PadCommands(start, previous) == "M025\r" && previous[0] == 25,
        "HF8 motor starts at rounded whole percent");

  Levels tiny_fade{};
  tiny_fade[0] = 0.001f;  // running motor fading near end stays at 1% until exact 0
  Check(PadCommands(tiny_fade, previous) == "M01\r" && previous[0] == 1,
        "already-running HF8 motor holds 1% floor through fractional fade tail");
  Check(PadCommands(tiny_fade, previous).empty(),
        "unchanged 1% fade floor emits no redundant serial command");

  Levels stopped{};
  Check(PadCommands(stopped, previous) == "M00\r" && previous[0] == 0,
        "exact zero emits M00 stop command and clears previous");
}

void TestFeedbackRoutesAndParsing() {
  using namespace edtrace;
  FeedbackRoutes win{};
  Check(win.Parse("multi|win:0011223344,100,90,80,70,60,50,40,30|winwing-fighter-r,100,100,0,100,80,90,70,60"),
        "valid Windows multi-device route parses");
  Check(win.count == 2 && win.Find("WIN:0011223344") == 0 && win.Find("winwing-fighter-r") == 1 &&
        win.rows[0].gain[7] == 30 && win.rows[1].gain[2] == 0,
        "parsed Windows routes preserve gains and case-insensitive lookup");
  Check(FeedbackRoutes{}.Parse(win.Encode()), "Windows FeedbackRoutes round-trips Encode/Parse");

  FeedbackRoutes linux_routes{};
  Check(linux_routes.Parse("multi|linux:313233,100,100,100,100,100,100,100,100|linux:343536,50,60,70,80,90,100,100,100"),
        "Linux multi-device route parses");
  Check(linux_routes.count == 2 && linux_routes.rows[1].gain[0] == 50,
        "Linux multi-device route retains both devices");

  // Mixed Windows + Linux routes MUST fail and leave count == 0
  FeedbackRoutes mixed{};
  Check(!mixed.Parse("multi|win:001122,100,100,100,100,100,100,100,100|linux:313233,100,100,100,100,100,100,100,100") &&
        mixed.count == 0,
        "mixed Windows and Linux route rejects cleanly with count == 0");

  // Partial failure on second entry MUST leave count == 0 (never keep first entry!)
  FeedbackRoutes partial{};
  Check(!partial.Parse("multi|win:001122,100,100,100,100,100,100,100,100|win:445566,100,101,100,100,100,100,100,100") &&
        partial.count == 0,
        "out-of-range gain on second entry resets count to 0");
  Check(!partial.Parse("multi|win:001122,100,100,100,100,100,100,100,100|win:445566,100,100,100,100,100,100,100,100,99") &&
        partial.count == 0,
        "extra gain field resets count to 0");
  Check(!partial.Parse("multi|winwing-all,100,100,100,100,100,100,100,100") && partial.count == 0,
        "wildcard winwing-all cannot be added as a multi-device route");
}

void TestSeatPeakAndPadOutput() {
  using namespace edtrace;

  // SeatPeak concurrent voice max merge within 25 ms vs overwrite=true
  routing::SeatPeak peak{};
  peak.Record(1000, 0.80f);
  peak.Record(1010, 0.20f);  // weaker voice in same 25 ms quantum must not clobber louder voice
  Check(Near(peak.Read(1015, 0), 0.80f) && peak.Time() == 1010,
        "SeatPeak max-merges concurrent voices within 25 ms window");
  peak.Record(1040, 0.25f);  // >25 ms later replaces with fresh sample
  Check(Near(peak.Read(1045, 0), 0.25f) && peak.Time() == 1040,
        "SeatPeak starts fresh window after 25 ms");
  Check(peak.Read(1200, 0) == 0.0f, "SeatPeak expires after 150 ms lease");

  routing::SeatPeak grip{};
  grip.Record(2000, 0.90f, true);
  grip.Record(2005, 0.0f, true);  // overwrite=true lets Wwise zero stop clear immediately
  Check(grip.Read(2010, 0) == 0.0f && grip.Time() == 2005,
        "SeatPeak overwrite=true clears immediately on stop");

  // routing::PadOutput: 2-motor MainMotors=0 must NEVER leak 50% trigger fallback onto grips!
  routing::context.store(0);
  MotorLevels levels{};
  const HapticFrame both{0.60f, 0.40f, 0.80f, 0.90f};
  const auto two_motor_muted_main = routing::PadOutput(both, 3, levels, 0.0f, 1.0f);
  Check(!HapticNonzero(two_motor_muted_main),
        "2-motor pad with MainMotors=0 suppresses grips without leaking trigger fallback");
  const HapticFrame trigger_only{0.0f, 0.0f, 0.80f, 0.60f};
  const auto two_motor_trigger_muted_main = routing::PadOutput(trigger_only, 3, levels, 0.0f, 1.0f);
  Check(!HapticNonzero(two_motor_trigger_muted_main),
        "2-motor pad with MainMotors=0 stays silent even on trigger-only cue");
  const auto two_motor_trigger_fallback = routing::PadOutput(trigger_only, 3, levels, 1.0f, 1.0f);
  Check(Near(two_motor_trigger_fallback.low, 0.40f) && Near(two_motor_trigger_fallback.high, 0.30f) &&
        two_motor_trigger_fallback.left == 0.0f && two_motor_trigger_fallback.right == 0.0f,
        "2-motor pad with MainMotors=100 maps trigger-only cue onto grips at 50%");

  // 4-motor pad with MainMotors=0 keeps triggers active
  const auto four_motor_muted_main = routing::PadOutput(both, 15, levels, 0.0f, 1.0f);
  Check(four_motor_muted_main.low == 0.0f && four_motor_muted_main.high == 0.0f &&
        Near(four_motor_muted_main.left, 0.80f) && Near(four_motor_muted_main.right, 0.90f),
        "4-motor pad with MainMotors=0 mutes grips while preserving impulse triggers");

  // Per-motor levels follow active context
  levels.activity[0][0] = 50;
  levels.activity[0][3] = 25;
  levels.activity[2][0] = 10;
  const auto ship_pad = routing::PadOutput(both, 15, levels, 1.0f, 1.0f);
  Check(Near(ship_pad.low, 0.30f) && Near(ship_pad.high, 0.40f) &&
        Near(ship_pad.left, 0.80f) && Near(ship_pad.right, 0.225f),
        "PadOutput applies per-motor Ship levels independently");
  routing::context.store(2);
  const auto foot_pad = routing::PadOutput(both, 15, levels, 1.0f, 1.0f);
  Check(Near(foot_pad.low, 0.06f) && Near(foot_pad.right, 0.90f),
        "PadOutput switches to OnFoot motor levels when context changes");
  routing::context.store(-1);
}

}  // namespace

int main() {
  TestSeatProfileRoundTripAndValidation();
  TestSeatMixAndChannelsAllModels();
  TestHf8PadCommandsFadeFloor();
  TestFeedbackRoutesAndParsing();
  TestSeatPeakAndPadOutput();
  if (g_failures) {
    std::fprintf(stderr, "FAILED %d seat_and_routing check(s)\n", g_failures);
    return 1;
  }
  std::puts("PASS seat profiles, motor maps, PadCommands fade floor, FeedbackRoutes, SeatPeak and PadOutput");
  return 0;
}
