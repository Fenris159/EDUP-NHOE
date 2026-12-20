#include "edtrace/sco_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using edtrace::HapticFrame;
using edtrace::OnFootInputKind;
using edtrace::ScoHaptics;
namespace ody = edtrace::odyssey;

constexpr std::uint64_t kShipObj = 9001;
constexpr std::uint64_t kGlobalObj = std::numeric_limits<std::uint64_t>::max();

void Check(bool value, const char* description) {
  if (!value) { std::fprintf(stderr, "FAIL: %s\n", description); std::exit(1); }
}
void Frame(HapticFrame value, float low, float high, const char* description) {
  Check(std::fabs(value.low - low) < .000001f && std::fabs(value.high - high) < .000001f &&
        value.left == 0 && value.right == 0, description);
}
void ScoSwitch(ScoHaptics& sco, std::uint32_t state, std::uint64_t now, bool permitted = true,
               std::uint64_t obj = kShipObj, std::int32_t result = 1) {
  sco.Accept({OnFootInputKind::Switch, obj, now, ody::kSwScoBoost, state, 0, result, 0}, permitted);
}
void ScoInterference(ScoHaptics& sco, float value, std::uint64_t now, bool permitted = true) {
  sco.Accept({OnFootInputKind::Parameter, kGlobalObj, now, ody::kRtpcScoInterference, 0, 0, 1, value}, permitted);
}
}  // namespace

int main() {
  Check(ScoHaptics::Observes(OnFootInputKind::Switch, ody::kSwScoBoost), "observes SCOBoost switch");
  Check(ScoHaptics::Observes(OnFootInputKind::Parameter, ody::kRtpcScoInterference), "observes global SCO interference RTPC");
  Check(ScoHaptics::Observes(OnFootInputKind::Post, ody::kEvHyperdriveJump), "observes hyperdrive_jump cancellation");
  Check(ScoHaptics::Observes(OnFootInputKind::Post, ody::kEvSupercruiseManualExit), "observes supercruise_manual_exit cancellation");
  Check(ScoHaptics::Observes(OnFootInputKind::State, ody::kStPlayerVesselShutdown), "observes vessel shutdown cancellation");
  Check(!ScoHaptics::Observes(OnFootInputKind::Post, 123456789u), "ignores unrelated audio posts");

  ScoHaptics sco;
  sco.SetActive(true);

  // Supercruise entry initializes SCOBoost = Idle silently.
  ScoSwitch(sco, ody::kSwIdle, 1000);
  Frame(sco.Sample(1020), 0, 0, "ordinary supercruise entry (Idle) is quiet");

  // Unpermitted / pre-focus engagement initializes phase silently without firing surge.
  ScoSwitch(sco, ody::kSwScoEngage, 1100, false);
  Frame(sco.Sample(1130), 0, 0, "unpermitted engage does not fire surge");
  sco.Reset();

  // Normal native Frontier sequence: Idle -> Warmup -> Engage -> Disengage -> Idle
  ScoSwitch(sco, ody::kSwIdle, 1200);
  ScoSwitch(sco, ody::kSwScoWarmup, 1300);
  const auto first_peak = sco.Sample(1330);
  const auto dip = sco.Sample(1390);
  const auto second_peak = sco.Sample(1450);
  Check(first_peak.low > .58f && dip.low < .35f && second_peak.low > dip.low + .25f,
        "Warmup engagement begins with distinct uneven jolts");

  // Warmup -> Engage must NOT restart the 2.5 s surge.
  ScoSwitch(sco, ody::kSwScoEngage, 1460);
  const auto settling = sco.Sample(3400);
  Check(settling.low > 0 && settling.low < .20f && settling.high < .15f,
        "Engage transition continues original shake without restarting");
  Frame(sco.Sample(3800), 0, 0, "calm SCO settles cleanly at two and a half seconds when interference is zero");

  // Repeated Engage switch cannot restart the surge.
  ScoSwitch(sco, ody::kSwScoEngage, 3900);
  Frame(sco.Sample(3930), 0, 0, "repeated Engage switch cannot restart the surge");

  // Global Supercruise_SCOInterference RTPC (object == UINT64_MAX) drives dynamic turbulence!
  // Routine cruising interference (<= 0.75) keeps impulse triggers quiet to avoid finger fatigue.
  ScoInterference(sco, 0.5f, 3940);
  const auto turb_cruise = sco.Sample(3945);
  Check(turb_cruise.low > .08f && turb_cruise.high > .06f &&
        turb_cruise.left == 0.0f && turb_cruise.right == 0.0f,
        "routine SCO cruising keeps impulse triggers quiet while grips buffet");
  ScoInterference(sco, 0.8f, 3950);
  const auto turb = sco.Sample(3960);
  Check(turb.low > .15f && turb.high > .12f && turb.left > .01f && turb.right > .01f,
        "global Supercruise_SCOInterference RTPC adds dynamic turbulence and subtle peak trigger accent above 0.75");
  // Also supports 0..100 scale cleanly & modulates low/high asynchronously across periods
  ScoInterference(sco, 100.0f, 3970);
  const auto turb_max = sco.Sample(3980);
  const auto turb_later = sco.Sample(4035);
  Check(turb_max.low > turb.low && turb_max.low <= 0.25f && turb_max.left <= 0.085f,
        "interference normalizes 0..100 domain safely within ergonomic sustain limits");
  Check(std::fabs((turb_max.low / turb_max.high) - (turb_later.low / turb_later.high)) > 0.02f,
        "asymmetric turbulence modulates low and high motors out of phase");
  // Once 0..100 scale is latched (> 1.5), a low percentage like 1.0 stays 1% (not 100%).
  ScoInterference(sco, 1.0f, 3985);
  Frame(sco.Sample(3990), 0, 0, "latched 0..100 interference treats 1.0 as 1% rather than 100%");

  // Disengage starts the 2.5 s smooth slowdown and clears turbulence.
  ScoSwitch(sco, ody::kSwScoDisengage, 4000);
  const auto slowdown_start = sco.Sample(4180);
  const auto slowdown_middle = sco.Sample(5150);
  const auto slowdown_end = sco.Sample(6300);
  Check(slowdown_start.low > slowdown_middle.low && slowdown_middle.low > slowdown_end.low &&
        slowdown_end.low > 0 && slowdown_start.high < first_peak.high &&
        slowdown_start.left == 0 && slowdown_start.right == 0,
        "Disengage feels like a gentle slowdown sustained for over two seconds with triggers cleared");
  // Normal Disengage -> Idle does NOT abort the 2.5 s slowdown.
  ScoSwitch(sco, ody::kSwIdle, 4500);
  Check(sco.Sample(5150).low > 0, "Idle after Disengage lets the 2.5 s slowdown finish");
  Frame(sco.Sample(6500), 0, 0, "the slowdown ends at two and a half seconds");

  // Hyperdrive jump cancels active SCO transition immediately.
  ScoSwitch(sco, ody::kSwScoWarmup, 6600);
  sco.Accept({OnFootInputKind::Post, kShipObj, 6620, ody::kEvHyperdriveJump, 0, 1, 0, 0}, true);
  Frame(sco.Sample(6630), 0, 0, "a hyperdrive jump cancels the active transition");

  // Supercruise manual exit cancels active SCO immediately.
  ScoSwitch(sco, ody::kSwScoEngage, 6700);
  sco.Accept({OnFootInputKind::Post, kShipObj, 6720, ody::kEvSupercruiseManualExit, 0, 1, 0, 0}, true);
  Frame(sco.Sample(6730), 0, 0, "supercruise manual exit cancels active SCO");

  // Unregistering the SupercruiseAudioSelf emitter cancels active SCO immediately.
  ScoSwitch(sco, ody::kSwScoEngage, 6800);
  sco.Accept({OnFootInputKind::Unregister, kShipObj, 6820, 0, 0, 0, 1, 0}, true);
  Frame(sco.Sample(6830), 0, 0, "unregistering the SCO emitter cancels active SCO");

  // Thargoid PlayerVesselShutdown cancels active SCO immediately.
  ScoSwitch(sco, ody::kSwScoEngage, 6900);
  sco.Accept({OnFootInputKind::State, 0, 6920, ody::kStPlayerVesselShutdown, ody::kStShutDown, 0, 1, 0}, true);
  Frame(sco.Sample(6930), 0, 0, "vessel shutdown state cancels active SCO");

  // Focus loss cancels active pulse/interference and focus regain cannot replay an edge.
  ScoSwitch(sco, ody::kSwScoWarmup, 7000);
  ScoInterference(sco, 0.9f, 7020);
  sco.SetActive(false);
  Frame(sco.Sample(7030), 0, 0, "focus loss silences active SCO immediately");
  ScoInterference(sco, 0.9f, 7040, false);
  sco.SetActive(true);
  Frame(sco.Sample(7050), 0, 0, "focus regain does not replay old surge or stale interference");
  // Disengaging after focus regain still plays the smooth slowdown cleanly!
  ScoSwitch(sco, ody::kSwScoDisengage, 7100);
  Check(sco.Sample(7280).low > 0.38f, "disengaging after focus regain still delivers smooth slowdown");

  // Abrupt Active -> Idle without Disengage cancels cleanly without playing slowdown.
  sco.Reset();
  ScoSwitch(sco, ody::kSwScoEngage, 10000);
  ScoSwitch(sco, ody::kSwIdle, 10050);
  Frame(sco.Sample(10100), 0, 0, "abrupt Active -> Idle cancels cleanly");

  // Zero interference updates must NOT extend the 120 s SCO watchdog.
  sco.Reset();
  ScoSwitch(sco, ody::kSwScoEngage, 20000);
  ScoInterference(sco, 0.0f, 100000);
  ScoInterference(sco, 0.0f, 139000);
  // Past 20000 + 120000 = 140000: watchdog expires and clears active SCO phase!
  ScoInterference(sco, 0.9f, 140050);
  Frame(sco.Sample(140060), 0, 0, "zero interference cannot renew the 120 s SCO watchdog");

  std::puts("PASS native Wwise SCO transitions, global interference RTPC, cancellations and focus guards");
  return 0;
}
