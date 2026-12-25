#include "edtrace/feedback_mix.hpp"
#include "edtrace/flight_stick.hpp"
#include "edtrace/haptics_config.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/onfoot_runtime.hpp"
#include "edtrace/seat.hpp"
#include "edtrace/xinput_output.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <limits>
#include <thread>

namespace {
edtrace::HapticFrame last_frame{};
bool last_active = false;
}
namespace edtrace {
void XInputOutputSetOnFootFrame(HapticFrame frame, bool active) noexcept {
  last_active = active;
  last_frame = active ? frame : HapticFrame{};
}
}
namespace {
unsigned native_posts = 0;
edtrace::ShipMotionResult Post(std::uint32_t event, std::uint64_t object) noexcept {
  if (event != 1472761002u || object != 42) std::abort();
  ++native_posts;
  return edtrace::ShipMotionResult::Posted;
}
bool Cancel(std::uint64_t) noexcept { return true; }
void Check(bool ok, const char* message) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", message);
    std::exit(1);
  }
}
void Publish(edtrace::OnFootInput input) {
  input.ship = edtrace::BeginShipWeaponInput(input.kind, input.object, input.id);
  Check(input.ship.tracked, "owned callback admission succeeds");
  edtrace::QueueOnFootInput(input);
}

void ClearSeatPeaks() {
  using namespace edtrace::routing;
  seat_grip.sample.store(0);
  seat_onset.sample.store(0);
  seat_engine.sample.store(0);
  seat_weapon.sample.store(0);
  seat_travel.sample.store(0);
  seat_impact.sample.store(0);
  seat_jets.sample.store(0);
  seat_effects = {};
}

std::array<edtrace::seat::Profile, 6> AllSeatProfiles() {
  using namespace edtrace::seat;
  std::array<Profile, 6> profiles{};
  const struct {
    int model;
    const char* zones;
  } defs[] = {
      {HF8, "PPBBBBPP"},
      {Freyja, "PPBBBB"},
      {ShakeKit, "PPBB"},
      {UShake6, "PPBBBB"},
      {ButtKicker, "P"},
      {Custom, "PA"},
  };
  for (std::size_t i = 0; i < 6; ++i) {
    auto& p = profiles[i];
    p.model = defs[i].model;
    p.gain = 50;
    p.hz = 40;
    p.ship = p.srv = p.landing = p.damage = true;
    p.zones = defs[i].zones;
    p.id = "sim-seat";
  }
  return profiles;
}

bool SeatActive(const edtrace::seat::Profile& profile, const edtrace::SeatEffects& fx, int mode, int (&hf8_prev)[8]) {
  const auto levels = profile.Channels(profile.Mix(fx, mode));
  if (profile.model == edtrace::seat::HF8) {
    (void)edtrace::seat::PadCommands(levels, hf8_prev);
    for (int v : hf8_prev) if (v > 0) return true;
    return false;
  }
  for (float v : levels) if (v > 0.0f) return true;
  return false;
}

void TestRuntimeParityAndSync() {
  using namespace edtrace;
  using Kind = OnFootInputKind;
  constexpr std::uint64_t kShip = 1001, kSrv = 1002, kGlobal = ~std::uint64_t{0};
  constexpr std::uint32_t kBoostEvent = 0x5A000001u;
  constexpr std::uint32_t kShipImpactEvent = 1851848329u;
  constexpr std::uint32_t kSupercruiseJump = 3653161438u;
  constexpr std::uint32_t kSupercruiseExit = 1361975294u;
  constexpr std::uint32_t kHyperspaceExit = 1683990792u;
  constexpr std::uint32_t kSpaceshipAccelNorm = 2658624464u;
  constexpr std::uint32_t kContextRtpc = 570145812u;

  ResetDynamicShipCueRegistry();
  RegisterDynamicShipCueName("boost_firing_b_test", kBoostEvent);
  Check(ShipBoostStart(kBoostEvent), "boost event registers dynamically");
  const auto seats = AllSeatProfiles();

  // Helper to configure runtime cleanly with given HapticsConfig + optional multi-device + seat
  auto configure = [&](const HapticsConfig& cfg, bool seat_on, bool multi_on) {
    ResetOnFootFeedback();
    ClearSeatPeaks();
    routing::seat_enabled.store(seat_on);
    FeedbackRoutes routes{};
    if (multi_on) {
      Check(routes.Parse("multi|win:00112233,100,100,100,100,100,100,100,100|winwing-fighter-r,100,100,100,100,100,100,100,100"),
            "multi-device simulation route parses");
    }
    routing::Configure(routes);
    StartOnFootFeedback(cfg.onfoot_strength, cfg.ship_combat_enabled, cfg.ship_combat_strength,
                        true, nullptr, nullptr, cfg.sco_enabled, cfg.sco_strength);
    ApplyHapticsConfig(cfg);
    TickOnFootFeedback(true, 100, {}, cfg.ship_combat_enabled, cfg.sco_enabled, seat_on);
    QueueOnFootInput({Kind::Register, kShip, 100, 0, 0, 0, 1});
    QueueOnFootInput({Kind::Parameter, kShip, 100, odyssey::kRtpcAttached, 0, 0, 1, 1.0f});
    QueueOnFootInput({Kind::Parameter, kShip, 100, odyssey::kRtpcInside, 0, 0, 1, 1.0f});
    QueueOnFootInput({Kind::Register, kSrv, 100, 0, 0, 0, 1});
    QueueOnFootInput({Kind::Parameter, kSrv, 100, odyssey::kRtpcAttached, 0, 0, 1, 1.0f});
    QueueOnFootInput({Kind::Parameter, kSrv, 100, odyssey::kRtpcInside, 0, 0, 1, 1.0f});
    QueueOnFootInput({Kind::Parameter, kGlobal, 100, kContextRtpc, 0, 0, 1, 2.0f});
    TickOnFootFeedback(true, 100, {}, cfg.ship_combat_enabled, cfg.sco_enabled, seat_on);
    Check(routing::context.load() == 0, "simulation enters Ship context cleanly");
  };

  for (bool multi : {false,true}) {
    HapticsConfig cfg{};
    cfg.space_enabled=true;
    cfg.space_strength=1;
    seat::Profile shaker{};
    shaker.model=seat::Custom;
    shaker.zones="P";
    for (auto id : {617468459u,1411114275u,4016730644u,1427199980u}) {
      configure(cfg,true,multi);
      QueueOnFootInput({Kind::Parameter,kGlobal,200,id,0,0,1,.8f});
      TickOnFootFeedback(true,200,{},false,false,true);
      routing::Mix({},last_frame,true);
      const auto stick=multi ? routing::For("winwing-fighter-r") : last_frame;
      Check(last_frame.low>0 && TranslateStickMotor(cfg.sticks[0].base,stick,0,20)>0 &&
            shaker.Peak(routing::seat_effects,0)>0 && seats[0].Peak(routing::seat_effects,0)>0,
            "local charge reaches pad, stick, seat and shaker on the same tick");
      QueueOnFootInput({Kind::Post,kShip,220,367594288u,0,3});
      TickOnFootFeedback(true,220,{},false,false,true);
      Check(!HapticNonzero(last_frame) && !shaker.Peak(routing::seat_effects,0),"cancellation clears charge immediately");
    }
  }
  {
    HapticsConfig cfg{};
    cfg.space_enabled=true;
    cfg.space_strength=1;
    configure(cfg,true,true);
    QueueOnFootInput({Kind::Post,kShip,200,kShipImpactEvent,0,2});
    TickOnFootFeedback(true,240,{},false,false,true);
    Check(last_frame.low>.8f && routing::seat_effects.impacts>.8f,"cockpit impact starts a shared pulse");
    TickOnFootFeedback(true,340,{},false,false,true);
    Check(!HapticNonzero(last_frame) && !routing::seat_effects.impacts,"cockpit impact ends at 100 ms");
    routing::seat_weapon.Record(401,.9f);
    routing::seat_onset.Record(402,.5f,true);
    routing::seat_grip.Record(407,0,true);
    TickOnFootFeedback(true,420,{},false,false,true);
    Check(routing::seat_effects.weapons>.49f && routing::seat_effects.weapons<=.5f,
          "between-poll native weapon pulse reaches seat at the grip ceiling");
    TickOnFootFeedback(true,440,{},false,false,true);
    Check(!routing::seat_effects.weapons,"short native pulse is never replayed");
    routing::seat_grip.Record(500,.2f,true);
    TickOnFootFeedback(true,500,{},false,false,true);
    routing::seat_weapon.Record(505,.85f);
    routing::seat_onset.Record(506,.8f);
    routing::seat_onset.Record(510,.2f);
    routing::seat_grip.Record(510,.2f,true);
    TickOnFootFeedback(true,520,{},false,false,true);
    Check(routing::seat_effects.weapons>.79f,"weapon onset is not masked by a quieter engine between polls");
    TickOnFootFeedback(true,540,{},false,false,true);
    Check(!routing::seat_effects.weapons,"engine rumble cannot extend weapon recoil");
  }
  // Sustained fire: the pad holds each Wwise buffer until the next one, so seats must too.
  {
    HapticsConfig cfg{};
    configure(cfg,true,true);
    const auto submit=[](std::uint64_t t) {
      routing::seat_weapon.Record(t,.6f);
      routing::seat_grip.Record(t,.6f,true);
    };
    for (unsigned phase=0;phase<20;++phase) {
      const std::uint64_t start=2000+phase*1000, first=start+phase;
      unsigned buffer=0;
      for (std::uint64_t t=start+20;t<=start+800;t+=20) {
        for (;first+buffer*64/3<=t;++buffer) submit(first+buffer*64/3);
        TickOnFootFeedback(true,t,{},false,false,true);
        Check(routing::seat_effects.weapons>.59f,"sustained fire reaches seats on every tick between Wwise buffers");
      }
      routing::seat_grip.Record(start+815,0,true);
      TickOnFootFeedback(true,start+820,{},false,false,true);
      Check(!routing::seat_effects.weapons,"sustained fire stops on seats with the pad");
    }
    const auto cruise=[](std::uint64_t t) {
      routing::seat_engine.Record(t,.2f);
      routing::seat_grip.Record(t,.2f,true);
    };
    cruise(30000);
    TickOnFootFeedback(true,30000,{},false,false,true);
    routing::seat_weapon.Record(30019,.6f);
    TickOnFootFeedback(true,30020,{},false,false,true);
    routing::seat_grip.Record(30021,.6f,true);
    TickOnFootFeedback(true,30040,{},false,false,true);
    Check(routing::seat_effects.weapons>.59f,"a shot over engine rumble survives a tick that lands before its submission");
    cruise(30042);
    TickOnFootFeedback(true,30060,{},false,false,true);
    Check(!routing::seat_effects.weapons,"the next buffer ends that shot");
  }
  // 1. Provenance separation: [Space] Enabled=0 with Seat ON never injects synthetic fallback into controller!
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = false;
    cfg.space_strength = 0.0f;
    cfg.srv_enabled = true;
    cfg.srv_strength = 1.0f;
    cfg.ship_combat_enabled = false;
    cfg.sco_enabled = false;
    configure(cfg, true, false);

    QueueOnFootInput({Kind::Post, kShip, 1000, kBoostEvent, 0, 1});
    TickOnFootFeedback(true, 1060, {}, false, false, true);
    Check(!HapticNonzero(last_frame), "[Space] Enabled=0 keeps controller free of synthetic boost fallback");
    Check(routing::seat_effects.boost > 0.50f, "seat still receives boost fallback when [Space] Enabled=0");

    QueueOnFootInput({Kind::Post, kShip, 3000, kSupercruiseJump, 0, 2});
    TickOnFootFeedback(true, 3060, {}, false, false, true);
    Check(!HapticNonzero(last_frame), "[Space] Enabled=0 keeps controller free of synthetic travel fallback");
    Check(routing::seat_effects.engine > 0.50f, "seat still receives travel fallback when [Space] Enabled=0");

    QueueOnFootInput({Kind::Parameter, kGlobal, 5000, kSpaceshipAccelNorm, 0, 0, 1, 0.0f});
    TickOnFootFeedback(true, 5000, {}, false, false, true);
    QueueOnFootInput({Kind::Parameter, kGlobal, 5020, kSpaceshipAccelNorm, 0, 0, 1, 1.0f});
    TickOnFootFeedback(true, 5020, {}, false, false, true);
    Check(!HapticNonzero(last_frame), "[Space] Enabled=0 keeps controller free of FlightDynamics synthetic cue");
    Check(routing::seat_effects.engine > 0.15f, "seat still receives FlightDynamics cue independently");
  }

  // 2. 40 ms fallback grace window + native Motion boost asymmetry + exact stop sync
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    cfg.srv_enabled = true;
    cfg.srv_strength = 1.0f;
    cfg.ship_combat_enabled = true;
    cfg.ship_combat_strength = 1.0f;
    cfg.sco_enabled = true;
    cfg.sco_strength = 1.0f;
    configure(cfg, true, true);

    QueueOnFootInput({Kind::Post, kShip, 1000, kBoostEvent, 0, 10});
    TickOnFootFeedback(true, 1000, {}, true, true, true);
    Check(!HapticNonzero(last_frame) && routing::seat_effects.boost == 0.0f,
          "40 ms fallback grace prevents tick-0 synthetic spike before native Motion arrives");

    // Native Motion arrives at +20 ms
    routing::seat_grip.Record(1020, 0.72f, true);
    routing::seat_engine.Record(1020, 0.72f);
    TickOnFootFeedback(true, 1020, {}, true, true, true);
    Check(!HapticNonzero(last_frame), "native Motion arrival cancels synthetic boost fallback before grace elapses");
    Check(std::fabs(routing::seat_effects.boost - 0.72f) < 0.01f && routing::seat_effects.engine == 0.0f,
          "native Motion during boost window preserves seat boost pan/back asymmetry");
    const auto hf8_boost = seats[0].Mix(routing::seat_effects, 0);
    Check(hf8_boost.high > hf8_boost.low * 2.0f, "HF8 seat renders stronger back kick than seat pan during native boost");

    // Native Motion stops at 1800 -> controller and all seats stop together on the exact same tick!
    routing::seat_grip.Record(1800, 0.0f, true);
    TickOnFootFeedback(true, 1800, {}, true, true, true);
    Check(!HapticNonzero(last_frame) && routing::seat_effects.boost == 0.0f && routing::seat_effects.engine == 0.0f,
          "native Motion stop ends boost on controller and seat on the exact same tick");
  }

  // 3. Fallback timing parity when native Motion is ABSENT across controller, HOTAS, and all 6 seats
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    cfg.srv_enabled = true;
    cfg.srv_strength = 1.0f;
    configure(cfg, true, true);

    struct FallbackScenario {
      const char* name;
      std::uint32_t event;
      std::uint64_t t0;
      std::uint64_t end_ms;
    };
    const FallbackScenario scenarios[] = {
        {"boost fallback", kBoostEvent, 2000, 3600},
        {"supercruise jump fallback", kSupercruiseJump, 6000, 7400},
        {"supercruise exit fallback", kSupercruiseExit, 9000, 9600},
        {"ship hull impact fallback", kShipImpactEvent, 11000, 11500},
    };
    for (const auto& sc : scenarios) {
      int hf8_prev[6][8]{};
      std::uint64_t ctrl_start = 0, ctrl_stop = 0;
      std::uint64_t hotas_start = 0, hotas_stop = 0;
      std::uint64_t seat_start[6]{}, seat_stop[6]{};
      QueueOnFootInput({Kind::Post, kShip, sc.t0, sc.event, 0, 20});
      for (std::uint64_t t = sc.t0; t <= sc.end_ms; t += 20) {
        TickOnFootFeedback(true, t, {}, true, true, true);
        routing::Mix({}, {1, 1, 1, 1}, true);
        const bool ctrl_on = HapticNonzero(last_frame);
        const bool hotas_on = HapticNonzero(routing::For("winwing-fighter-r"));
        if (ctrl_on && !ctrl_start) ctrl_start = t;
        if (!ctrl_on && ctrl_start && !ctrl_stop) ctrl_stop = t;
        if (hotas_on && !hotas_start) hotas_start = t;
        if (!hotas_on && hotas_start && !hotas_stop) hotas_stop = t;
        for (std::size_t s = 0; s < 6; ++s) {
          const bool s_on = SeatActive(seats[s], routing::seat_effects, 0, hf8_prev[s]);
          if (s_on && !seat_start[s]) seat_start[s] = t;
          if (!s_on && seat_start[s] && !seat_stop[s]) seat_stop[s] = t;
        }
      }
      Check(ctrl_start > sc.t0 && ctrl_stop > ctrl_start, "fallback scenario activates and finishes on controller");
      Check(hotas_start == ctrl_start && hotas_stop == ctrl_stop,
            "HOTAS route matches controller fallback start and stop duration exactly");
      for (std::size_t s = 0; s < 6; ++s) {
        Check(seat_start[s] == ctrl_start && seat_stop[s] == ctrl_stop,
              "every seat profile (including HF8 whole-percent encoder) matches controller duration exactly");
      }
    }
  }

  // 4. Long 30 s untagged hyperspace jump (45 s lease) + exit + duplicate exit cue (zero 850 ms tail!)
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    configure(cfg, true, true);

    QueueOnFootInput({Kind::Post, kShip, 20000, odyssey::kEvHyperdriveJump, 0, 30});
    TickOnFootFeedback(true, 20000, {}, true, true, true);
    // Untagged native grip arrives at +20 ms and stays alive for 30 full seconds!
    for (std::uint64_t t = 20020; t <= 50020; t += 100) {
      routing::seat_grip.Record(t, 0.55f, true);
      TickOnFootFeedback(true, t, {}, true, true, true);
      Check(routing::seat_effects.engine > 0.50f, "untagged hyperspace jump stays active on seat throughout 30 s jump");
    }
    // Native grip stops at 50040; exit cue arrives at 50060; duplicate exit cue arrives at 50600
    routing::seat_grip.Record(50040, 0.0f, true);
    TickOnFootFeedback(true, 50040, {}, true, true, true);
    Check(routing::seat_effects.engine == 0.0f && !HapticNonzero(last_frame),
          "hyperspace native stop immediately clears controller and seat");
    QueueOnFootInput({Kind::Post, kShip, 50060, kHyperspaceExit, 0, 31});
    TickOnFootFeedback(true, 50120, {}, true, true, true);
    Check(routing::seat_effects.engine == 0.0f && !HapticNonzero(last_frame),
          "native-covered hyperspace exit does not fire a trailing 850 ms fallback pulse");
    QueueOnFootInput({Kind::Post, kShip, 50600, kHyperspaceExit, 0, 32});
    TickOnFootFeedback(true, 50660, {}, true, true, true);
    Check(routing::seat_effects.engine == 0.0f && !HapticNonzero(last_frame),
          "duplicate hyperspace exit cue within 1.2 s cannot restart rumble");
  }

  // 5. SRV jump-jets + repeated zero pitch/roll + Rhino Mining Rig multi-device parity
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    cfg.srv_enabled = true;
    cfg.srv_strength = 1.0f;
    configure(cfg, true, true);

    QueueOnFootInput({Kind::Parameter, kGlobal, 60000, kContextRtpc, 0, 0, 1, 1.0f});
    TickOnFootFeedback(true, 60000, {}, true, true, true);
    Check(routing::context.load() == 1, "simulation switches to SRV context cleanly");

    QueueOnFootInput({Kind::Parameter, kSrv, 60100, odyssey::kRtpcSrvTriggerThruster, 0, 0, 1, 100.0f});
    int hf8_prev[6][8]{};
    std::uint64_t ctrl_stop = 0, hotas_stop = 0, seat_stop[6]{};
    for (std::uint64_t t = 60100; t <= 63000; t += 20) {
      if (t >= 60500 && (t % 200 == 0)) {
        QueueOnFootInput({Kind::Parameter, kSrv, t, odyssey::kRtpcSrvPitchThruster, 0, 0, 1, 0.0f});
        QueueOnFootInput({Kind::Parameter, kSrv, t, odyssey::kRtpcSrvRollThruster, 0, 0, 1, 0.0f});
      }
      TickOnFootFeedback(true, t, {}, true, true, true);
      routing::Mix({}, {1, 1, 1, 1}, true);
      if (!HapticNonzero(last_frame) && !ctrl_stop && t > 60100) ctrl_stop = t;
      if (!HapticNonzero(routing::For("winwing-fighter-r")) && !hotas_stop && t > 60100) hotas_stop = t;
      for (std::size_t s = 0; s < 6; ++s) {
        if (!SeatActive(seats[s], routing::seat_effects, 1, hf8_prev[s]) && !seat_stop[s] && t > 60100) seat_stop[s] = t;
      }
    }
    Check(ctrl_stop == 61300 && hotas_stop == 61300,
          "SRV vertical thrust stops cleanly at 1.2 s on controller and HOTAS despite repeated zero pitch/roll updates");
    for (std::size_t s = 0; s < 6; ++s) {
      Check(seat_stop[s] == 61300, "all 6 seat profiles stop SRV thrusters at exact 1.2 s parity with controller");
    }

    QueueOnFootInput({Kind::Parameter,kSrv,63200,odyssey::kRtpcSrvWheelsOnGround,0,0,1,0});
    QueueOnFootInput({Kind::Parameter,kSrv,63220,odyssey::kRtpcSrvWheelsOnGround,0,0,1,6});
    TickOnFootFeedback(true,63220,{},true,true,true);
    routing::Mix({},last_frame,true);
    Check(last_frame.low>0 && routing::For("winwing-fighter-r").low>0 && routing::seat_effects.srv>0,
          "SRV touchdown reaches controller, HOTAS and seat without a native frame");
    TickOnFootFeedback(true,63380,{},true,true,true);
    Check(!HapticNonzero(last_frame) && !routing::seat_effects.srv,"touchdown ends after 160 ms");
    routing::seat_grip.Record(63400,.7f,true);
    QueueOnFootInput({Kind::Post,kSrv,63400,597193552u,0,39});
    TickOnFootFeedback(true,63400,{},true,true,true);
    Check(!HapticNonzero(last_frame) && routing::seat_effects.srv>0,"native SRV impact needs no second controller pulse");
    routing::seat_grip.Record(63420,0,true);
    TickOnFootFeedback(true,63420,{},true,true,true);
    Check(!HapticNonzero(last_frame),"a native stop cannot restart an SRV impact");

    // Rhino Mining Rig parity across controller, HOTAS, and seats
    QueueOnFootInput({Kind::Post, kSrv, 65000, odyssey::kEvMiningRigSpawned, 0, 40, 1, 0.0f, {}, 4.0f, 0.0f});
    TickOnFootFeedback(true, 65125, {}, true, true, true);
    routing::Mix({}, {1, 1, 1, 1}, true);
    Check(HapticNonzero(last_frame) && HapticNonzero(routing::For("winwing-fighter-r")) &&
          routing::seat_effects.srv > 0.50f,
          "Rhino Mining Rig drives controller, HOTAS, and seats together");
    TickOnFootFeedback(true, 65600, {}, true, true, true);
    routing::Mix({}, {1, 1, 1, 1}, true);
    Check(!HapticNonzero(last_frame) && !HapticNonzero(routing::For("winwing-fighter-r")) &&
          routing::seat_effects.srv == 0.0f,
          "Rhino Mining Rig settles cleanly on all outputs together");
  }

  // 6. Pause menu stops immediately mid-batch, unpauses same tick, and queue fault clears routing::paused
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    configure(cfg, true, true);

    QueueOnFootInput({Kind::Post, kShip, 70000, kBoostEvent, 0, 50});
    QueueOnFootInput({Kind::State, 0, 70000, odyssey::kStMainGameflow, odyssey::kStMainGameflowPause, 0, 1});
    TickOnFootFeedback(true, 70060, {}, true, true, true);
    Check(routing::paused && !HapticNonzero(last_frame) && routing::seat_effects.boost == 0.0f,
          "Pause menu immediately silences mid-batch added haptics on controller and seat");

    QueueOnFootInput({Kind::State, 0, 71000, odyssey::kStMainGameflow, odyssey::kStMainGameflowGame, 0, 1});
    QueueOnFootInput({Kind::Post, kShip, 71000, kBoostEvent, 0, 51});
    TickOnFootFeedback(true, 71060, {}, true, true, true);
    Check(!routing::paused && HapticNonzero(last_frame) && routing::seat_effects.boost > 0.40f,
          "unpausing resumes added haptics on the same tick without dropping fresh cues");

    // Re-enter pause then overflow queue -> fault must clear routing::paused so native Motion isn't locked out!
    QueueOnFootInput({Kind::State, 0, 72000, odyssey::kStMainGameflow, odyssey::kStMainGameflowPause, 0, 1});
    TickOnFootFeedback(true, 72000, {}, true, true, true);
    Check(routing::paused, "pause latched before overflow fault");
    for (unsigned i = 0; i < 3000; ++i)
      QueueOnFootInput({Kind::Post, kShip, 72010, kBoostEvent, 0, 60 + i});
    TickOnFootFeedback(true, 72010, {}, true, true, true);
    Check(GetOnFootRuntimeStats().faulted && !routing::paused,
          "queue overflow fault clears routing::paused so native Motion is never permanently locked out");
  }

  // 7. FlightDynamics latches 0..100 scale and scales seat independently from controller
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 0.50f;
    cfg.onfoot_scales.flight_dynamics = 1.50f;
    configure(cfg, true, false);

    QueueOnFootInput({Kind::Parameter, kGlobal, 80000, kSpaceshipAccelNorm, 0, 0, 1, 10.0f});  // latches 0..100
    TickOnFootFeedback(true, 80000, {}, true, true, true);
    QueueOnFootInput({Kind::Parameter, kGlobal, 80020, kSpaceshipAccelNorm, 0, 0, 1, 90.0f});  // delta = 0.80
    TickOnFootFeedback(true, 80020, {}, true, true, true);
    const float seat_dyn = routing::seat_effects.engine;
    const float pad_dyn = last_frame.low;
    Check(seat_dyn > 0.30f && pad_dyn > 0.14f && std::fabs(seat_dyn - pad_dyn * 2.0f) < 0.02f,
          "FlightDynamics scales seat by flight_dynamics_scale independently from controller space_strength");
    // Wait for decay to settle, then verify 1.0f is treated as 1% (not 100%) under latched percent scale
    QueueOnFootInput({Kind::Parameter, kGlobal, 80500, kSpaceshipAccelNorm, 0, 0, 1, 0.0f});
    TickOnFootFeedback(true, 80500, {}, true, true, true);
    TickOnFootFeedback(true, 80800, {}, true, true, true);
    QueueOnFootInput({Kind::Parameter, kGlobal, 80820, kSpaceshipAccelNorm, 0, 0, 1, 1.0f});
    TickOnFootFeedback(true, 80820, {}, true, true, true);
    Check(!HapticNonzero(last_frame) && routing::seat_effects.engine == 0.0f,
          "latched 0..100 FlightDynamics treats 1.0 as 1% below deadband rather than 100%");
  }

  // 8. Lost native Wwise stop command expires together across controller, HOTAS, and all 6 seats at 150 ms
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    configure(cfg, true, true);

    routing::seat_grip.Record(90000, 0.65f, true);
    routing::seat_engine.Record(90000, 0.65f);
    int hf8_prev[6][8]{};
    TickOnFootFeedback(true, 90140, {}, true, true, true);
    for (std::size_t s = 0; s < 6; ++s)
      Check(SeatActive(seats[s], routing::seat_effects, 0, hf8_prev[s]), "seat active before 150 ms native lease");
    TickOnFootFeedback(true, 90160, {}, true, true, true);
    for (std::size_t s = 0; s < 6; ++s)
      Check(!SeatActive(seats[s], routing::seat_effects, 0, hf8_prev[s]),
            "lost native Wwise stop silences every seat profile on the first 20 ms tick past 150 ms lease");
  }

  // 9. Audio shaker voice separation (shields vs hull, travel vs engine_only) & simultaneous multi-output switching
  {
    HapticsConfig cfg{};
    cfg.onfoot_enabled = true;
    cfg.space_enabled = true;
    cfg.space_strength = 1.0f;
    cfg.srv_enabled = true;
    cfg.srv_strength = 1.0f;
    cfg.ship_combat_enabled = true;
    cfg.ship_combat_strength = 1.0f;
    configure(cfg, true, true);

    // Build shared 7.1 LFE-only Dayton shaker (Ship=100%, SRV=100%, OnFoot=0%) alongside an HF8 seat
    seat::Profile lfe{};
    lfe.model = seat::Custom;
    lfe.gain = 20;
    lfe.hz = 40;
    lfe.ship = lfe.srv = true;
    lfe.landing = lfe.damage = false;
    lfe.zones = "XXXAXXXX";
    lfe.id = "win-lfe-71";
    lfe.shared = true;
    lfe.layout = "LRCWBDST";
    lfe.locations = "00030000";
    lfe.activity = {100, 100, 0};
    lfe.tones = {30, 55, 46, 35, 38, 56, 28, 65, 40, 25, 65};
    lfe.sweep = 55;

    // Supercruise jump sets travel independently of engine_only while keeping HF8 engine active
    QueueOnFootInput({Kind::Post, kShip, 95000, kSupercruiseJump, 0, 50});
    TickOnFootFeedback(true, 95060, {}, true, true, true);
    Check(routing::seat_effects.travel > 0.50f && routing::seat_effects.engine_only == 0.0f &&
          routing::seat_effects.engine > 0.50f,
          "FSD jump populates travel independently of engine_only while keeping combined engine for seats");
    Check(lfe.Peak(routing::seat_effects, 0) > 0.10f && seats[0].Peak(routing::seat_effects, 0) > 0.25f,
          "simultaneous LFE shaker and HF8 both receive FSD travel in Ship mode");

    // Incoming ship shield hit populates shields independently of hull impacts
    QueueOnFootInput({Kind::Post, kShip, 97000, odyssey::kEvShipShieldImpactSelf, 0, 51});
    TickOnFootFeedback(true, 97015, {}, true, true, true);
    Check(routing::seat_effects.shields > 0.20f && routing::seat_effects.impacts == 0.0f,
          "incoming player ship shield hit drives shields voice independently of hull collision impacts");
    // Hull collision populates impacts cleanly
    QueueOnFootInput({Kind::Post, kShip, 98000, kShipImpactEvent, 0, 52});
    TickOnFootFeedback(true, 98050, {}, true, true, true);
    Check(routing::seat_effects.impacts > 0.50f, "ship cockpit impact drives hull collision impacts voice");

    // Transition Ship -> SRV -> On foot: LFE shaker stays active in Ship & SRV and goes silent On foot!
    QueueOnFootInput({Kind::Parameter, kGlobal, 99000, kContextRtpc, 0, 0, 1, 1.0f});
    QueueOnFootInput({Kind::Post, kSrv, 99010, odyssey::kEvScarabTurretFireLod0, 0, 53});
    TickOnFootFeedback(true, 99020, {}, true, true, true);
    Check(routing::context.load() == 1 && lfe.Peak(routing::seat_effects, 1) > 0.05f,
          "LFE shaker remains active in SRV context");

    QueueOnFootInput({Kind::Parameter, kGlobal, 99500, kContextRtpc, 0, 0, 1, 0.0f});
    QueueOnFootInput({Kind::Post, kGlobal, 99510, 3171319720u, 0, 54});
    TickOnFootFeedback(true, 99520, {}, true, true, true);
    Check(routing::context.load() == 2 && lfe.Peak(routing::seat_effects, 2) == 0.0f &&
          !HapticNonzero(lfe.AudioFrame(routing::seat_effects, 2)),
          "LFE shaker with OnFoot=0% stays completely silent on foot while controller receives on-foot haptics");
  }

  ResetOnFootFeedback();
  routing::seat_enabled.store(false);
  routing::Configure({});
}
}

int main() {
  using edtrace::OnFootInputKind;
  edtrace::StartOnFootFeedback(0,true,1,false,&Post,&Cancel);
  edtrace::TickOnFootFeedback(false,100,{},true);
  Publish({OnFootInputKind::Register,42,100,0,0,0,1});
  Publish({OnFootInputKind::Parameter,42,100,1497268741u,0,0,1,1});
  Publish({OnFootInputKind::Post,42,100,252839122u,0,7});

  std::promise<void> held, release;
  auto acquired = held.get_future();
  auto proceed = release.get_future();
  std::thread other([&] {
    edtrace::OnFootInput input{OnFootInputKind::Register,43,130,0,0,0,1};
    input.ship = edtrace::BeginShipWeaponInput(input.kind,input.object,0);
    Check(input.ship.tracked,"other emitter acquires callback admission");
    held.set_value();
    proceed.wait();
    edtrace::QueueOnFootInput(input);
  });
  acquired.wait();
  edtrace::TickOnFootFeedback(false,125,{},true);
  const auto busy = edtrace::GetOnFootRuntimeStats();
  Check(native_posts == 0 && busy.ship_motion_posts == 0 && busy.ship_motion_rejected == 0,
        "unrelated native-call contention defers without losing or rejecting the correction");
  release.set_value();
  other.join();
  edtrace::TickOnFootFeedback(false,150,{},true);
  Check(native_posts == 1 && edtrace::GetOnFootRuntimeStats().ship_motion_posts == 1,
        "the correction posts after contention ends within its original deadline");
  edtrace::TickOnFootFeedback(false,160,{},true);
  Check(native_posts == 1,"the deferred correction is consumed once");

  // Global spaceship_size_self (UINT64_MAX) flows through runtime to ShipWeaponHaptics even with onfoot_enabled=false
  constexpr std::uint64_t kGlobal = ~std::uint64_t{0};
  constexpr std::uint32_t kShipSizeRtpc = 2581544578u;
  constexpr std::uint32_t kSmallPulse = 2360768489u;
  auto send_global = [&](float radius, std::uint64_t now) {
    edtrace::OnFootInput input{OnFootInputKind::Parameter, kGlobal, now, kShipSizeRtpc, 0, 0, 1, radius};
    input.ship = edtrace::BeginShipWeaponInput(input.kind, input.object, input.id);
    Check(!input.ship.tracked, "global spaceship_size_self bypasses per-object stripe locking");
    edtrace::QueueOnFootInput(input);
  };
  send_global(12.0f, 300);
  Publish({OnFootInputKind::Post, 42, 300, kSmallPulse, 0, 11});
  edtrace::TickOnFootFeedback(false, 300, {}, true);
  const auto small_ship_frame = last_frame;

  send_global(96.0f, 600);
  Publish({OnFootInputKind::Post, 42, 600, kSmallPulse, 0, 12});
  edtrace::TickOnFootFeedback(false, 600, {}, true);
  const auto large_ship_frame = last_frame;

  Check(small_ship_frame.high > 0.26f && large_ship_frame.high > 0.05f &&
        large_ship_frame.high < small_ship_frame.high * 0.45f,
        "runtime forwards global spaceship_size_self to ShipWeaponHaptics without onfoot enabled");

  Check(edtrace::StopOnFootFeedback(),"owned output stops");
  TestRuntimeParityAndSync();
  std::puts("PASS ship motion ordering, provenance separation, pause/fault recovery, FlightDynamics, and multi-device controller/HOTAS/6-seat timing parity");
}
