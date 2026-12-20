#include "edtrace/ship_weapon_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace {
using edtrace::OnFootInputKind;
using edtrace::ShipWeaponHaptics;
constexpr std::uint32_t rail_firing = 252839122;
constexpr std::uint32_t rail_native = 252839123;
constexpr std::uint32_t cannon_firing = 2249258127;
constexpr std::uint32_t player_attachment = 1497268741;
constexpr std::uint64_t hardpoint = 42;

unsigned posts = 0;
bool defer_next = false;
std::uint32_t last_event = 0;
std::uint64_t last_object = 0;

edtrace::ShipMotionResult Post(std::uint32_t event, std::uint64_t object) noexcept {
  if (defer_next) { defer_next = false; return edtrace::ShipMotionResult::Deferred; }
  ++posts;
  last_event = event;
  last_object = object;
  return event != 4102759559 ? edtrace::ShipMotionResult::Posted : edtrace::ShipMotionResult::Rejected;
}

void Check(bool good, const char* reason) {
  if (good) return;
  std::fprintf(stderr, "FAIL %s\n", reason);
  std::exit(1);
}

void Attach(ShipWeaponHaptics& engine) {
  engine.Accept({OnFootInputKind::Register,hardpoint,1,0,0,0,1},true,false);
  engine.Accept({OnFootInputKind::Parameter,hardpoint,2,player_attachment,0,0,1,1},true,false);
}

void Fire(ShipWeaponHaptics& engine, std::uint32_t event, std::uint64_t now,
          std::uint32_t playing = 23) {
  engine.Accept({OnFootInputKind::Post,hardpoint,now,event,0,playing},true,false);
}
}

int main() {
  {
    constexpr std::uint32_t medium_pulse_laser = 3728187785;
    ShipWeaponHaptics pulse;
    pulse.SetActive(true);
    Fire(pulse,medium_pulse_laser,10);
    Check(!edtrace::HapticNonzero(pulse.Sample(10)), "unattached weapons cannot kick the triggers");
    Attach(pulse);
    Fire(pulse,medium_pulse_laser,20);
    const auto old_config = pulse.Sample(20);
    Check(old_config.low == .10f && old_config.high == .32f && old_config.left == 0 && old_config.right == 0,
          "the legacy pulse laser still has only its grip vibration");
    edtrace::ShipWeaponCategoryScales scales;
    scales.trigger_strength = 2.0f;
    pulse.SetScales(scales);
    const auto kick = pulse.Sample(20);
    Check(kick.low == .10f && kick.high == .32f && kick.left == .60f && kick.right == .60f,
          "trigger strength adds symmetric kick while keeping the grip levels");
    Check(!edtrace::HapticNonzero(pulse.Sample(85)), "weapon trigger kick ends with the pulse");
  }
  ShipWeaponHaptics engine;
  engine.SetActive(true);
  Check(ShipWeaponHaptics::Observes(OnFootInputKind::Post,rail_firing) &&
        ShipWeaponHaptics::Observes(OnFootInputKind::Post,cannon_firing),
        "the recorded firing IDs reach the ship weapon consumer");
  Fire(engine,rail_firing,20);
  engine.DispatchMotion(50,&Post,nullptr);
  Check(posts == 0, "an unregistered hardpoint cannot post Motion");
  engine.Accept({OnFootInputKind::Register,hardpoint,50,0,0,0,1},true,false);
  Fire(engine,rail_firing,52);
  engine.DispatchMotion(75,&Post,nullptr);
  Check(posts == 0, "a registered hardpoint needs explicit player attachment");
  Attach(engine);
  Fire(engine,rail_firing,60,0);
  Fire(engine,1168673983,65);
  engine.DispatchMotion(90,&Post,nullptr);
  Check(posts == 0, "failed and charge-only posts stay quiet");

  Fire(engine,rail_firing,100);
  Fire(engine,rail_firing,107);
  const auto rail = engine.DispatchMotion(125,&Post,nullptr);
  Check(posts == 1 && rail.posted == 1 && rail.rejected == 0 &&
        last_event == 1472761002 && last_object == hardpoint &&
        !edtrace::HapticNonzero(engine.Sample(125)),
        "one local railgun discharge posts its authored cue on the same emitter");
  engine.DispatchMotion(145,&Post,nullptr);
  Check(posts == 1, "a dispatched cue is consumed exactly once");

  Fire(engine,cannon_firing,250);
  const auto cannon = engine.DispatchMotion(274,&Post,nullptr);
  Check(posts == 2 && cannon.posted == 0 && cannon.rejected == 1 &&
        last_event == 4102759559, "cannon targets its own authored cue and reports a rejected post");
  engine.DispatchMotion(300,&Post,nullptr);
  Check(posts == 2, "a rejected post is consumed without retry");

  Fire(engine,rail_firing,400);
  Fire(engine,rail_native,410);
  engine.DispatchMotion(435,&Post,nullptr);
  Check(posts == 2, "the native firing variant supersedes a pending relink");

  Fire(engine,rail_firing,500);
  engine.Accept({OnFootInputKind::Unregister,hardpoint,510,0,0,0,1},true,false);
  engine.DispatchMotion(540,&Post,nullptr);
  Check(posts == 2, "emitter removal cancels pending Motion");
  Attach(engine);
  Fire(engine,rail_firing,600);
  constexpr auto pending = +[](std::uint64_t) noexcept { return true; };
  engine.DispatchMotion(625,&Post,pending);
  engine.DispatchMotion(710,&Post,nullptr);
  Check(posts == 2, "a pending emitter can expire without late output");

  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,800);
  Fire(engine,rail_native,821);
  engine.DispatchMotion(850,&Post,nullptr);
  Check(posts == 3, "a native cue outside the pairing window preserves the earlier correction on a sparse tick");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,900);
  engine.DispatchMotion(920,&Post,nullptr);
  Fire(engine,rail_native,921);
  engine.DispatchMotion(950,&Post,nullptr);
  Check(posts == 4, "dense worker ticks apply the same pairing rule");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_native,1000);
  Fire(engine,rail_firing,1010);
  engine.DispatchMotion(1040,&Post,nullptr);
  Check(posts == 4, "a preceding native alias suppresses its paired correction");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,1100);
  Fire(engine,cannon_firing,1105);
  const auto independent = engine.DispatchMotion(1130,&Post,nullptr);
  Check(posts == 6 && independent.posted == 1 && independent.rejected == 1,
        "different linked weapons on one emitter keep independent pending cues");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,1200);
  Fire(engine,rail_firing,1221);
  engine.DispatchMotion(1250,&Post,nullptr);
  Check(posts == 8, "separate discharges survive until the same worker tick");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,1300);
  Fire(engine,rail_native,1304);
  Fire(engine,rail_firing,1321);
  engine.DispatchMotion(1350,&Post,nullptr);
  Check(posts == 9, "one native alternate pairs with only one discharge");
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,1360);
  Fire(engine,rail_native,1364);
  Fire(engine,rail_native,1370);
  Fire(engine,rail_firing,1385);
  engine.DispatchMotion(1410,&Post,nullptr);
  Check(posts == 9,"a consumed alternate cannot claim a later discharge");
  engine.SetActive(false);
  engine.SetActive(true);
  for (unsigned i = 0; i < 12; ++i) {
    const auto now = 1400 + i * 20;
    Fire(engine,rail_firing,now);
    Fire(engine,cannon_firing,now);
    engine.DispatchMotion(now+20,&Post,nullptr);
  }
  Check(!engine.Overflowed(), "regular independent discharges cannot fault the actor registry");
  engine.SetActive(false);
  engine.SetActive(true);
  const auto before_burst = posts;
  for (unsigned i = 0; i < 5; ++i) {
    Fire(engine,rail_firing,2000+i*20);
    Fire(engine,cannon_firing,2000+i*20);
  }
  engine.DispatchMotion(2085,&Post,nullptr);
  Check(!engine.Overflowed() && posts == before_burst, "saturated history quiets its emitter without a global fault");
  engine.Accept({OnFootInputKind::Register,43,2085,0,0,0,1},true,false);
  engine.Accept({OnFootInputKind::Parameter,43,2085,player_attachment,0,0,1,1},true,false);
  engine.Accept({OnFootInputKind::Post,43,2085,rail_firing,0,88},true,false);
  engine.DispatchMotion(2110,&Post,nullptr);
  Check(posts == before_burst+1 && last_object == 43, "another emitter retains authored Motion after saturation");
  const auto before_deferral = posts;
  engine.SetActive(false);
  engine.SetActive(true);
  Fire(engine,rail_firing,2400);
  defer_next = true;
  const auto deferred = engine.DispatchMotion(2425,&Post,nullptr);
  Check(deferred.posted == 0 && deferred.rejected == 0 && posts == before_deferral,
        "pre-submit contention defers without a native attempt");
  engine.DispatchMotion(2440,&Post,nullptr);
  Check(posts == before_deferral+1, "a deferred correction retries within its original deadline");

  // --- Ship utilities, countermeasures & newly added AX/Guardian/SLF profiles ---
  {
    ShipWeaponHaptics util;
    util.SetActive(true);
    // Unattached emitter MUST stay silent for utilities/countermeasures
    util.Accept({OnFootInputKind::Register,99,1,0,0,0,1},true,false);
    util.Accept({OnFootInputKind::Post,99,10,1839322203u,0,1},true,false);
    Check(!edtrace::HapticNonzero(util.Sample(28)), "unattached HeatSink stays quiet");
    // Attach emitter 99
    util.Accept({OnFootInputKind::Parameter,99,15,player_attachment,0,0,1,1},true,false);
    // Heat Sink Launcher (cryo vent + symmetric triggers)
    util.Accept({OnFootInputKind::Post,99,100,1839322203u,0,2},true,false);
    const auto hs = util.Sample(118);
    Check(hs.low > 0.23f && hs.high > 0.41f && hs.left > 0.17f && hs.right > 0.17f,
          "HeatSink fires 4-motor cryogenic eject burst");
    Check(!edtrace::HapticNonzero(util.Sample(325)), "HeatSink finishes cleanly at 220 ms");
    // Caustic Sink Launcher
    util.Accept({OnFootInputKind::Post,99,500,2989499213u,0,3},true,false);
    const auto cs = util.Sample(520);
    Check(cs.low > 0.27f && cs.left > 0.23f && cs.right > 0.23f, "CausticSink fires 4-motor purge kick");
    // Chaff Launcher (held burst with explicit _e stop + 4 s watchdog)
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, 2061613070u),
          "Chaff observes StopPlayedEvent cancellation");
    util.Accept({OnFootInputKind::Post,99,1000,2061613070u,0,4},true,false);
    const auto chaff_hold = util.Sample(1100);
    Check(chaff_hold.high > 0.20f && chaff_hold.left > 0.05f, "Chaff holds metallic foil flutter");
    util.Accept({OnFootInputKind::Post,99,1200,4110817525u,0,5},true,false);
    Check(!edtrace::HapticNonzero(util.Sample(1205)), "Chaff _e stops burst cleanly");
    util.Accept({OnFootInputKind::Post,99,2000,2061613070u,0,6},true,false);
    Check(edtrace::HapticNonzero(util.Sample(5999)) && !edtrace::HapticNonzero(util.Sample(6000)),
          "Chaff enforces 4 s held watchdog");
    // ECM
    util.Accept({OnFootInputKind::Post,99,7000,1272333429u,0,7},true,false);
    const auto ecm = util.Sample(7022);
    Check(ecm.high > 0.48f && ecm.left > 0.24f, "ECM delivers EM shockwave across all 4 motors");
    // Shutdown Field Neutraliser V1 & Thargoid Pulse Neutraliser V2 (StopPlayedEvent cancellation)
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, 3257270621u),
          "Thargoid Pulse Neutraliser V2 observes StopPlayedEvent");
    util.Accept({OnFootInputKind::Post,99,8000,3257270621u,0,8},true,false);
    const auto sfn = util.Sample(8100);
    Check(sfn.high > 0.20f && sfn.left > 0.09f, "Thargoid Pulse Neutraliser V2 sustains harmonic counter-field");
    util.Accept({OnFootInputKind::StopPlayedEvent,99,8200,3257270621u,0,8,1},true,false);
    Check(!edtrace::HapticNonzero(util.Sample(8205)), "StopPlayedEvent cancels active Neutraliser");
    // Point Defence Turret & newly added AX/Guardian/SLF hardpoints
    for (std::uint32_t id : {3342902490u, 3874006401u, 3522036739u, 3965844524u, 1149961013u}) {
      Check(ShipWeaponHaptics::Observes(OnFootInputKind::Post, id), "observes newly added utility/hardpoint cue");
    }
    util.Accept({OnFootInputKind::Post,99,9000,3342902490u,0,9},true,false);
    Check(util.Sample(9005).high > 0.20f && util.Sample(9005).left == 0.0f, "PointDefence fires rapid crisp hull chatter");
  }

  // --- Ship-size-aware feedback via native Wwise RTPC spaceship_size_self (2581544578) ---
  {
    constexpr std::uint32_t kShipSizeRtpc = 2581544578u;
    constexpr std::uint64_t kGlobal = ~std::uint64_t{0};
    constexpr std::uint32_t kSmallPulse = 2360768489u;
    constexpr std::uint32_t kMediumPulse = 3728187785u;
    constexpr std::uint32_t kLargePulse = 3605154597u;
    constexpr std::uint32_t kHugePulse = 4202189421u;
    constexpr std::uint32_t kFighterPulse = 4204590363u;
    constexpr std::uint32_t kSmallMcStart = 859455402u;
    constexpr std::uint32_t kSmallMcShot = 1878084293u;
    constexpr std::uint32_t kHugeMcStart = 2502441116u;
    constexpr std::uint32_t kHugeMcShot = 4178765057u;
    constexpr std::uint32_t kPointDefence = 3342902490u;
    constexpr std::uint32_t kHeatSink = 1839322203u;
    constexpr std::uint32_t kEcm = 1272333429u;

    Check(ShipWeaponHaptics::Observes(OnFootInputKind::Parameter, kShipSizeRtpc),
          "ShipWeaponHaptics observes spaceship_size_self");

    ShipWeaponHaptics sz;
    sz.SetActive(true);
    sz.Accept({OnFootInputKind::Register, 100, 1, 0, 0, 0, 1}, true, false);
    sz.Accept({OnFootInputKind::Parameter, 100, 2, player_attachment, 0, 0, 1, 1}, true, false);

    auto set_size = [&](float radius, std::uint64_t t) {
      sz.Accept({OnFootInputKind::Parameter, kGlobal, t, kShipSizeRtpc, 0, 0, 1, radius}, true, false);
    };

    // Baseline (unobserved ship size == 0) matches legacy 1.0x scaling
    sz.Accept({OnFootInputKind::Post, 100, 100, kSmallPulse, 0, 1}, true, false);
    const auto small_unobserved = sz.Sample(100);
    Check(small_unobserved.high > 0.25f && small_unobserved.high < 0.26f,
          "unobserved ship size preserves legacy Small Pulse baseline");

    // Small weapon on Small ship (Sidewinder ~12) vs Medium ship (Python ~44) vs Large ship (Corvette ~96)
    set_size(12.0f, 300);
    sz.Accept({OnFootInputKind::Post, 100, 310, kSmallMcStart, 0, 2}, true, false);
    sz.Accept({OnFootInputKind::Post, 100, 320, kSmallMcShot, 0, 3}, true, false);
    const auto small_mc_sidewinder = sz.Sample(320);

    set_size(44.0f, 500);
    sz.Accept({OnFootInputKind::Post, 100, 520, kSmallMcShot, 0, 4}, true, false);
    const auto small_mc_python = sz.Sample(520);

    set_size(96.0f, 700);
    sz.Accept({OnFootInputKind::Post, 100, 720, kSmallMcShot, 0, 5}, true, false);
    const auto small_mc_corvette = sz.Sample(720);

    Check(small_mc_sidewinder.low > small_mc_python.low * 1.8f &&
          small_mc_python.low > small_mc_corvette.low * 1.4f &&
          small_mc_corvette.low < small_mc_sidewinder.low * 0.35f &&
          small_mc_corvette.high < small_mc_sidewinder.high * 0.45f &&
          small_mc_corvette.high > 0.05f,
          "Small weapon on Large ship is dramatically lighter than on Small ship while staying perceptible");

    // Huge weapon on the SAME Large Corvette (96) stays authoritative and >> Small weapon
    sz.Accept({OnFootInputKind::Register, 101, 800, 0, 0, 0, 1}, true, false);
    sz.Accept({OnFootInputKind::Parameter, 101, 801, player_attachment, 0, 0, 1, 1}, true, false);
    sz.Accept({OnFootInputKind::Post, 101, 810, kHugeMcStart, 0, 6}, true, false);
    sz.Accept({OnFootInputKind::Post, 101, 820, kHugeMcShot, 0, 7}, true, false);
    const auto huge_mc_corvette = sz.Sample(820);
    Check(huge_mc_corvette.low > small_mc_corvette.low * 4.0f && huge_mc_corvette.low > 0.42f,
          "Huge weapon on Corvette feels massive compared to Small weapon on the same Corvette");
    set_size(44.0f, 900);
    sz.Accept({OnFootInputKind::Post, 100, 910, kHugePulse, 0, 19}, true, false);
    const auto huge_pulse_fdl = sz.Sample(910);
    set_size(96.0f, 1000);
    sz.Accept({OnFootInputKind::Post, 100, 1010, kHugePulse, 0, 20}, true, false);
    const auto huge_pulse_corvette = sz.Sample(1010);
    Check(huge_pulse_fdl.high > huge_pulse_corvette.high * 1.15f && huge_pulse_corvette.high > 0.40f,
          "Huge Pulse kicks harder on a Medium FDL hull while staying commanding on a Corvette");

    // Oversized Large weapon on compact Vulture (26) kicks harder than on Large Corvette (96)
    set_size(26.0f, 1100);
    sz.Accept({OnFootInputKind::Post, 100, 1110, kLargePulse, 0, 8}, true, false);
    const auto large_pulse_vulture = sz.Sample(1110);
    set_size(96.0f, 1300);
    sz.Accept({OnFootInputKind::Post, 100, 1310, kLargePulse, 0, 9}, true, false);
    const auto large_pulse_corvette = sz.Sample(1310);
    Check(large_pulse_vulture.low > large_pulse_corvette.low * 1.4f &&
          large_pulse_vulture.high > large_pulse_corvette.high * 1.3f,
          "Large weapon kicks noticeably harder on a compact hull than on a massive hull");

    // Medium weapon on Medium ship (42) sits at natural 1.0x baseline; Fighter on SLF (9) stays punchy
    set_size(42.0f, 1500);
    sz.Accept({OnFootInputKind::Post, 100, 1510, kMediumPulse, 0, 10}, true, false);
    const auto med_pulse_nominal = sz.Sample(1510);
    Check(med_pulse_nominal.high > 0.31f && med_pulse_nominal.high < 0.33f,
          "Medium weapon on Medium hull matches nominal 1.0x baseline");
    set_size(9.0f, 1700);
    sz.Accept({OnFootInputKind::Post, 100, 1710, kFighterPulse, 0, 11}, true, false);
    const auto fighter_on_slf = sz.Sample(1710);
    Check(fighter_on_slf.high > 0.20f, "Fighter weapon on SLF stays crisp and responsive");

    // Utilities: PointDefence scales strongly, HeatSink moderately, ECM gently
    set_size(12.0f, 2000);
    sz.Accept({OnFootInputKind::Post, 100, 2010, kPointDefence, 0, 12}, true, false);
    const auto pd_small = sz.Sample(2010);
    sz.Accept({OnFootInputKind::Post, 100, 2200, kHeatSink, 0, 13}, true, false);
    const auto hs_small = sz.Sample(2218);
    sz.Accept({OnFootInputKind::Post, 100, 2600, kEcm, 0, 14}, true, false);
    const auto ecm_small = sz.Sample(2622);

    set_size(96.0f, 3000);
    sz.Accept({OnFootInputKind::Post, 100, 3010, kPointDefence, 0, 15}, true, false);
    const auto pd_large = sz.Sample(3010);
    sz.Accept({OnFootInputKind::Post, 100, 3200, kHeatSink, 0, 16}, true, false);
    const auto hs_large = sz.Sample(3218);
    sz.Accept({OnFootInputKind::Post, 100, 3600, kEcm, 0, 17}, true, false);
    const auto ecm_large = sz.Sample(3622);

    Check(pd_large.high < pd_small.high * 0.45f, "PointDefence scales down strongly on large hulls");
    Check(hs_large.low < hs_small.low * 0.65f && hs_large.high > 0.25f, "HeatSink scales moderately with hull size");
    Check(ecm_large.high > ecm_small.high * 0.75f && ecm_large.high < ecm_small.high,
          "ECM scales gently across ship sizes");

    // Focus toggle preserves ship_size; non-global or failed RTPC is ignored; 0.0 teardown resets to 1.0x
    sz.SetActive(false);
    sz.SetActive(true);
    Check(sz.ShipSize() > 95.0f, "focus toggle preserves active ship size");
    sz.Accept({OnFootInputKind::Parameter, 100, 3900, kShipSizeRtpc, 0, 0, 1, 12.0f}, true, false);
    sz.Accept({OnFootInputKind::Parameter, kGlobal, 3901, kShipSizeRtpc, 0, 0, 2, 12.0f}, true, false);
    Check(sz.ShipSize() > 95.0f, "non-global or failed spaceship_size_self updates are ignored");
    set_size(0.0f, 4000);
    Check(sz.ShipSize() == 0.0f, "spaceship_size_self teardown (0.0) resets hull scaling cleanly");
    sz.Accept({OnFootInputKind::Post, 100, 4100, kSmallPulse, 0, 18}, true, false);
    const auto after_reset = sz.Sample(4100);
    Check(after_reset.high > 0.25f && after_reset.high < 0.26f,
          "after ship teardown, Small Pulse returns to unobserved 1.0x baseline");
  }

  // --- Expanded native Motion195 relinks (all 22 Cannon/Railgun/Guardian LOD & turret gaps) + Small Seismic Charge ---
  {
    ShipWeaponHaptics relink;
    relink.SetActive(true);
    relink.Accept({OnFootInputKind::Register, 200, 1, 0, 0, 0, 1}, true, false);
    relink.Accept({OnFootInputKind::Parameter, 200, 2, player_attachment, 0, 0, 1, 1}, true, false);

    // Event ID 0 must NEVER match a native_firing == 0 link (Large Turret Cannon)
    Check(!ShipWeaponHaptics::Observes(OnFootInputKind::Post, 0u),
          "event ID 0 is never treated as a native Motion link");

    // Verify all 6 distinct native Motion targets fire cleanly for their newly relinked variants
    struct Case { std::uint32_t firing; std::uint32_t expected_motion; const char* label; };
    const Case cases[] = {
        {1752407229u, 3281148863u, "Small Fixed Cannon lod1 -> Small Cannon Motion"},
        {506280597u,  1625443891u, "Large Fixed Cannon lod1 -> Large Cannon Motion"},
        {3614378564u, 1625443891u, "Large Turret Cannon lod0 (native_firing=0) -> Large Cannon Motion"},
        {3614378565u, 1625443891u, "Large Turret Cannon lod1 (native_firing=0) -> Large Cannon Motion"},
        {1562207291u, 3984275395u, "Huge Fixed Cannon lod1 -> Huge Cannon Motion"},
        {1719607938u, 4256792736u, "Medium Fixed Railgun lod1 -> Medium Railgun Motion"},
        {1780101515u, 4256792736u, "Imperial Hammer Burst Railgun lod1 -> Medium Railgun Motion"},
        {4193388969u, 1472761002u, "Small Turret Railgun lod0 -> Small Railgun Motion"},
        {1203644188u, 1625443891u, "Guardian Shard Cannon Large lod1 -> Large Cannon Motion"},
    };
    std::uint64_t t = 100;
    for (const auto& c : cases) {
      const auto before = posts;
      relink.Accept({OnFootInputKind::Post, 200, t, c.firing, 0, 50}, true, false);
      const auto d = relink.DispatchMotion(t + 25, &Post, nullptr);
      Check(posts == before + 1 && d.posted == 1 && last_event == c.expected_motion && last_object == 200,
            c.label);
      t += 150;
    }

    // Native lod0 still suppresses paired lod1 within 20 ms for newly added links (e.g., Huge Cannon)
    const auto before_pair = posts;
    relink.Accept({OnFootInputKind::Post, 200, t, 1562207290u, 0, 51}, true, false);  // Huge Fixed Cannon lod0
    relink.Accept({OnFootInputKind::Post, 200, t + 5, 1562207291u, 0, 52}, true, false);  // Huge Fixed Cannon lod1
    relink.DispatchMotion(t + 30, &Post, nullptr);
    Check(posts == before_pair, "native Huge Cannon lod0 suppresses paired lod1 relink");

    // Guardian Gauss / Shard Medium & Fighter lod1 links target 4102759559 (rejected by mock Post -> rejected == 1)
    for (std::uint32_t id : {3107939777u, 3982221883u, 2376982256u, 3510454155u, 3262039131u, 2536384863u}) {
      t += 150;
      const auto before_med = posts;
      relink.Accept({OnFootInputKind::Post, 200, t, id, 0, 53}, true, false);
      const auto d = relink.DispatchMotion(t + 25, &Post, nullptr);
      Check(posts == before_med + 1 && d.rejected == 1 && last_event == 4102759559u,
            "Medium Cannon / Guardian Gauss & Shard lod1 links target native 4102759559");
    }

    // Newly added Small Seismic Charge Launcher (3552696114 / 3552696115) fires synthetic MiningCharge Small
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::Post, 3552696114u) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::Post, 3552696115u),
          "Small Seismic Charge Launcher lod0/lod1 observed");
    relink.Accept({OnFootInputKind::Post, 200, t + 200, 3552696114u, 0, 54}, true, false);
    Check(relink.Sample(t + 212).low > 0.20f, "Small Seismic Charge Launcher delivers MiningCharge kick");
  }

  // --- Native Motion195 weapon ship-size scaling (CAkMotionGenerator::Execute buffer scaling) ---
  {
    constexpr std::uint32_t kShipSizeRtpc = 2581544578u;
    constexpr std::uint64_t kGlobal = ~std::uint64_t{0};
    constexpr std::uint32_t kSmallCannonSound = 665334483u;
    constexpr std::uint32_t kMediumCannonSound = 145170506u;
    constexpr std::uint32_t kLargeCannonSound = 961804955u;
    constexpr std::uint32_t kHugeCannonSound = 79406934u;
    constexpr std::uint32_t kSmallRailSound = 188469293u;
    constexpr std::uint32_t kMediumRailSound = 533395630u;
    constexpr std::uint32_t kShipMetalImpactSound = 192245096u;
    constexpr std::uint32_t kSrvPlasmaSound = 128642631u;

    edtrace::ResetNativeWeaponMotionHullState();

    // All 6 native ship weapon Motion195 SoundIDs resolve to their expected default sizes;
    // non-weapon and SRV Motion195 SoundIDs are never matched.
    edtrace::ShipWeaponSize s = edtrace::ShipWeaponSize::Medium;
    Check(edtrace::NativeWeaponMotionDefaultSize(kSmallCannonSound, s) && s == edtrace::ShipWeaponSize::Small &&
          edtrace::NativeWeaponMotionDefaultSize(kSmallRailSound, s) && s == edtrace::ShipWeaponSize::Small &&
          edtrace::NativeWeaponMotionDefaultSize(kMediumCannonSound, s) && s == edtrace::ShipWeaponSize::Medium &&
          edtrace::NativeWeaponMotionDefaultSize(kMediumRailSound, s) && s == edtrace::ShipWeaponSize::Medium &&
          edtrace::NativeWeaponMotionDefaultSize(kLargeCannonSound, s) && s == edtrace::ShipWeaponSize::Large &&
          edtrace::NativeWeaponMotionDefaultSize(kHugeCannonSound, s) && s == edtrace::ShipWeaponSize::Huge,
          "all 6 native Motion195 ship weapon SoundIDs map to expected default hardpoint sizes");
    Check(!edtrace::NativeWeaponMotionDefaultSize(kShipMetalImpactSound, s) &&
          !edtrace::NativeWeaponMotionDefaultSize(kSrvPlasmaSound, s) &&
          !edtrace::NativeWeaponMotionDefaultSize(786626383u, s),
          "non-weapon and SRV Motion195 SoundIDs are excluded from ship weapon hull scaling");

    ShipWeaponHaptics nat;
    nat.SetNativeMotionScaling(true);
    nat.SetActive(true);
    nat.Accept({OnFootInputKind::Register, 300, 1, 0, 0, 0, 1}, true, false);
    nat.Accept({OnFootInputKind::Parameter, 300, 2, player_attachment, 0, 0, 1, 1}, true, false);
    nat.Accept({OnFootInputKind::Register, 301, 3, 0, 0, 0, 1}, true, false);
    nat.Accept({OnFootInputKind::Parameter, 301, 4, player_attachment, 0, 0, 1, 1}, true, false);
    nat.Accept({OnFootInputKind::Register, 302, 5, 0, 0, 0, 1}, true, false);
    nat.Accept({OnFootInputKind::Parameter, 302, 6, player_attachment, 0, 0, 1, 1}, true, false);

    // Unobserved ship size (0.0) leaves native buffers untouched
    std::array<float, 16> buf{};
    buf[0] = 0.8f; buf[1] = 0.6f; buf[8] = 0.7f; buf[9] = 0.5f;  // 2 channels, max_frames=8, valid_frames=2
    Check(!edtrace::ScaleNativeWeaponMotionBuffer(buf.data(), 2, 8, 2, kSmallCannonSound, 300) &&
          buf[0] == 0.8f && buf[8] == 0.7f,
          "unobserved ship size leaves native Motion195 weapon buffer unchanged");

    // Large Corvette (ship_size = 96): Small Cannon/Railgun damp strongly; Huge Cannon stays commanding
    nat.Accept({OnFootInputKind::Parameter, kGlobal, 10, kShipSizeRtpc, 0, 0, 1, 96.0f}, true, false);
    const auto g_small = edtrace::NativeWeaponMotionGain(kSmallCannonSound, 300);
    const auto g_huge = edtrace::NativeWeaponMotionGain(kHugeCannonSound, 300);
    const auto expected_small = edtrace::ShipWeaponHullScale(edtrace::ShipWeaponSize::Small, 96.0f);
    Check(g_small.low == expected_small.low && g_small.high == expected_small.high &&
          g_small.low < 0.35f && g_small.high < 0.45f && g_huge.low > 0.90f,
          "native Small Cannon/Railgun scale down on Corvette identically to ShipWeaponHullScale while Huge stays commanding");

    // Planar buffer scaling applies low gain to ch0, high gain to ch1, and leaves non-weapon sounds untouched
    std::array<float, 16> small_buf{};
    small_buf[0] = 0.8f; small_buf[1] = 0.4f; small_buf[8] = 0.8f; small_buf[9] = 0.4f;
    Check(edtrace::ScaleNativeWeaponMotionBuffer(small_buf.data(), 2, 8, 2, kSmallCannonSound, 300),
          "Small Cannon planar buffer is scaled on Corvette");
    Check(small_buf[0] < 0.30f && small_buf[8] > small_buf[0] && small_buf[8] < 0.40f,
          "ch0 uses low hull gain and ch1 uses high hull gain");
    std::array<float, 16> impact_buf = small_buf;
    Check(!edtrace::ScaleNativeWeaponMotionBuffer(impact_buf.data(), 2, 8, 2, kShipMetalImpactSound, 300) &&
          impact_buf == small_buf,
          "non-weapon ShipMetal_s_Impact buffer is never altered");

    // Per-hardpoint override on shared Medium Cannon sound 145170506:
    // Emitter 300 fires Guardian Gauss Small (3107939776 lod0) -> Small class!
    // Emitter 301 fires Guardian Shard Fighter (3510454154 lod0) -> Fighter class!
    // Emitter 302 fires Medium Cannon (2249258127 lod1) -> Medium class!
    nat.Accept({OnFootInputKind::Post, 300, 100, 3107939776u, 0, 1}, true, false);
    nat.Accept({OnFootInputKind::Post, 301, 100, 3510454154u, 0, 2}, true, false);
    nat.Accept({OnFootInputKind::Post, 302, 100, 2249258127u, 0, 3}, true, false);
    const auto g_gauss_s = edtrace::NativeWeaponMotionGain(kMediumCannonSound, 300);
    const auto g_shard_f = edtrace::NativeWeaponMotionGain(kMediumCannonSound, 301);
    const auto g_med_c = edtrace::NativeWeaponMotionGain(kMediumCannonSound, 302);
    Check(g_shard_f.low < g_gauss_s.low && g_gauss_s.low < g_med_c.low * 0.65f,
          "Guardian Gauss Small and Shard Fighter override shared Medium Cannon SoundID with their true hardpoint sizes");

    // Compact hull (14.0) boosts Medium Cannon and clamps scaled samples safely to [-1, 1]
    nat.Accept({OnFootInputKind::Parameter, kGlobal, 200, kShipSizeRtpc, 0, 0, 1, 14.0f}, true, false);
    std::array<float, 16> boost_buf{};
    boost_buf[0] = 0.95f; boost_buf[8] = -0.95f;
    Check(edtrace::ScaleNativeWeaponMotionBuffer(boost_buf.data(), 2, 8, 1, kMediumCannonSound, 302) &&
          boost_buf[0] == 1.0f && boost_buf[8] == -1.0f,
          "compact hull boosts Medium Cannon and clamps output cleanly to [-1, 1]");

    // Unregistering emitter 300 clears its Small override back to default Medium
    nat.Accept({OnFootInputKind::Parameter, kGlobal, 300, kShipSizeRtpc, 0, 0, 1, 96.0f}, true, false);
    nat.Accept({OnFootInputKind::Unregister, 300, 310, 0, 0, 0, 1}, true, false);
    const auto g_after_unreg = edtrace::NativeWeaponMotionGain(kMediumCannonSound, 300);
    Check(g_after_unreg.low == g_med_c.low,
          "unregistering emitter clears its per-hardpoint size override");

    // Deactivating or resetting ship size cleanly restores 1.0x passthrough
    nat.SetActive(false);
    const auto g_inactive = edtrace::NativeWeaponMotionGain(kSmallCannonSound, 302);
    Check(g_inactive.low == 1.0f && g_inactive.high == 1.0f,
          "deactivating ShipWeaponHaptics suspends native Motion195 scaling");
    nat.SetActive(true);
    nat.ResetShipSize();
    const auto g_reset = edtrace::NativeWeaponMotionGain(kSmallCannonSound, 302);
    Check(g_reset.low == 1.0f && g_reset.high == 1.0f,
          "ResetShipSize clears native Motion195 scaling state");
  }

  // --- Kilo review regressions: canceled linked shot & master_scale=0 mute ---
  {
    ShipWeaponHaptics guard;
    guard.SetActive(true);
    guard.Accept({OnFootInputKind::Register, 400, 1, 0, 0, 0, 1}, true, false);
    guard.Accept({OnFootInputKind::Parameter, 400, 2, player_attachment, 0, 0, 1, 1}, true, false);

    // 1) StopPlayedEvent before the 25 ms deferral window cancels pending linked Motion195
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, 1752407229u),
          "StopPlayedEvent is observed for linked Motion195 weapon cues");
    const auto before_cancel = posts;
    guard.Accept({OnFootInputKind::Post, 400, 100, 1752407229u, 0, 77}, true, false);
    guard.Accept({OnFootInputKind::StopPlayedEvent, 400, 110, 1752407229u, 0, 77, 1}, true, false);
    const auto after_cancel = guard.DispatchMotion(130, &Post, nullptr);
    Check(posts == before_cancel && after_cancel.posted == 0,
          "stopping a linked audio-only shot before dispatch cancels its pending Motion195");

    // Wrong playing ID does NOT cancel a different active shot
    guard.Accept({OnFootInputKind::Post, 400, 300, 1752407229u, 0, 78}, true, false);
    guard.Accept({OnFootInputKind::StopPlayedEvent, 400, 305, 1752407229u, 0, 999, 1}, true, false);
    const auto kept = guard.DispatchMotion(330, &Post, nullptr);
    Check(posts == before_cancel + 1 && kept.posted == 1,
          "StopPlayedEvent with mismatched playing ID leaves active linked shot intact");

    // 2) Setting ShipCombat master_scale = 0 mutes linked Motion195 restoration in DispatchMotion
    edtrace::ShipWeaponCategoryScales muted{};
    muted.master_scale = 0.0f;
    guard.SetScales(muted);
    const auto before_mute = posts;
    guard.Accept({OnFootInputKind::Post, 400, 600, 1752407229u, 0, 79}, true, false);
    const auto muted_dispatch = guard.DispatchMotion(630, &Post, nullptr);
    Check(posts == before_mute && muted_dispatch.posted == 0,
          "ShipCombat master_scale=0 suppresses linked Motion195 dispatch");
  }

  // --- Law & Disorder 4.5.0.0: FSD Destabiliser Mine Launcher & Manifest Scan Neutraliser ---
  {
    edtrace::ResetDynamicShipCueRegistry();

    constexpr std::uint32_t kFsdMineSmall = 0x51000001u;
    constexpr std::uint32_t kFsdMineMedium = 0x51000002u;
    constexpr std::uint32_t kFsdMineLarge = 0x51000003u;
    constexpr std::uint32_t kMineLarge = 0x51000004u;
    constexpr std::uint32_t kStaticMedMine = 2175702724u;  // Firing_Hpt_MineLauncher_Fixed_Medium_lod0
    constexpr std::uint32_t kStaticSmallMine = 1720784898u;  // Firing_Hpt_MineLauncher_Fixed_Small_lod0

    // Static routes are never shadowed by dynamic registration.
    Check(!edtrace::RegisterDynamicShipCueName("Firing_Hpt_MineLauncher_Fixed_Medium_lod0", kStaticMedMine),
          "static Mine Launcher ID is never shadowed by dynamic registry");

    // Dynamic FSD Destabiliser & Large Mine Launcher registration from GetIDFromString names.
    Check(edtrace::RegisterDynamicShipCueName("Firing_Hpt_FSDDestabiliser_Fixed_Small_lod0", kFsdMineSmall) &&
          edtrace::RegisterDynamicShipCueName("Firing_Hpt_FSDDestabiliser_Fixed_Medium_lod0", kFsdMineMedium) &&
          edtrace::RegisterDynamicShipCueName("Firing_Hpt_FSDDestabiliser_Fixed_Large_lod0", kFsdMineLarge) &&
          edtrace::RegisterDynamicShipCueName("Firing_Hpt_MineLauncher_Fixed_Large_lod0", kMineLarge),
          "FSD Destabiliser (S/M/L) and Large Mine Launcher register dynamically");
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::Post, kFsdMineSmall) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::Post, kFsdMineMedium) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::Post, kFsdMineLarge) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::Post, kMineLarge),
          "ShipWeaponHaptics observes all dynamically registered FSD Destabiliser & Large Mine cues");

    // Replicated Mine Launcher feel: Medium FSD Destabiliser matches static Medium Mine exactly;
    // Small matches static Small Mine; Large scales up cleanly to 120%.
    auto ref_mine_ptr = std::make_unique<ShipWeaponHaptics>();
    auto dyn_mine_ptr = std::make_unique<ShipWeaponHaptics>();
    auto& ref_mine = *ref_mine_ptr;
    auto& dyn_mine = *dyn_mine_ptr;
    ref_mine.SetActive(true);
    dyn_mine.SetActive(true);
    for (std::uint64_t obj : {500u, 501u, 502u, 503u}) {
      ref_mine.Accept({OnFootInputKind::Register, obj, 1, 0, 0, 0, 1}, true, false);
      ref_mine.Accept({OnFootInputKind::Parameter, obj, 2, player_attachment, 0, 0, 1, 1}, true, false);
      dyn_mine.Accept({OnFootInputKind::Register, obj, 1, 0, 0, 0, 1}, true, false);
      dyn_mine.Accept({OnFootInputKind::Parameter, obj, 2, player_attachment, 0, 0, 1, 1}, true, false);
    }
    // NPC emitter (attached == 0) must stay silent.
    dyn_mine.Accept({OnFootInputKind::Register, 599, 1, 0, 0, 0, 1}, true, false);
    dyn_mine.Accept({OnFootInputKind::Parameter, 599, 2, player_attachment, 0, 0, 1, 0}, true, false);
    dyn_mine.Accept({OnFootInputKind::Post, 599, 100, kFsdMineLarge, 0, 1}, true, false);
    Check(!HapticNonzero(dyn_mine.Sample(120)),
          "NPC FSD Destabiliser Mine Launcher does not trigger player haptics");

    ref_mine.Accept({OnFootInputKind::Post, 500, 100, kStaticMedMine, 0, 10}, true, false);
    dyn_mine.Accept({OnFootInputKind::Post, 500, 100, kFsdMineMedium, 0, 11}, true, false);
    const auto f_ref_med = ref_mine.Sample(118);
    const auto f_dyn_med = dyn_mine.Sample(118);
    Check(f_ref_med.low > 0.15f && f_dyn_med.low == f_ref_med.low &&
          f_dyn_med.high == f_ref_med.high && f_dyn_med.left == f_ref_med.left &&
          f_dyn_med.right == f_ref_med.right,
          "Medium FSD Destabiliser replicates static Medium Mine Launcher envelope identically");

    ref_mine.Accept({OnFootInputKind::Post, 501, 300, kStaticSmallMine, 0, 12}, true, false);
    dyn_mine.Accept({OnFootInputKind::Post, 501, 300, kFsdMineSmall, 0, 13}, true, false);
    const auto f_ref_small = ref_mine.Sample(314);
    const auto f_dyn_small = dyn_mine.Sample(314);
    Check(f_ref_small.low > 0.10f && f_dyn_small.low == f_ref_small.low &&
          f_dyn_small.high == f_ref_small.high,
          "Small FSD Destabiliser replicates static Small Mine Launcher envelope identically");

    dyn_mine.Accept({OnFootInputKind::Post, 502, 500, kFsdMineLarge, 0, 14}, true, false);
    const auto f_dyn_large = dyn_mine.Sample(521);
    Check(f_dyn_large.low > f_dyn_med.low && f_dyn_large.high > f_dyn_med.high,
          "Large FSD Destabiliser Mine Launcher scales above Medium Mine Launcher");
    Check(!HapticNonzero(dyn_mine.Sample(700)),
          "FSD Destabiliser Mine Launcher one-shot completes cleanly");

    // MissilesTorpedoesMines slider governs FSD Destabiliser Mine Launcher.
    edtrace::ShipWeaponCategoryScales mine_muted{};
    mine_muted.missiles_torpedoes_mines = 0.0f;
    dyn_mine.SetScales(mine_muted);
    dyn_mine.Accept({OnFootInputKind::Post, 503, 800, kMineLarge, 0, 15}, true, false);
    Check(!HapticNonzero(dyn_mine.Sample(821)),
          "MissilesTorpedoesMines=0 mutes FSD Destabiliser / Large Mine Launcher");

    // --- Manifest Scan Neutraliser (ChargedModuleActivation 3-phase Shutdown-Neutraliser-inspired) ---
    constexpr std::uint32_t kMnChargeB = 0x52000001u;
    constexpr std::uint32_t kMnChargeE = 0x52000002u;
    constexpr std::uint32_t kMnActiveB = 0x52000003u;
    constexpr std::uint32_t kMnActiveE = 0x52000004u;
    constexpr std::uint32_t kMnCoolB = 0x52000005u;
    constexpr std::uint32_t kMnCoolE = 0x52000006u;
    constexpr std::uint32_t kMnChargeRtpc = 0x52000007u;
    constexpr std::uint32_t kMnDischargeB = 0x52000008u;

    // Exclusions: exact HUD IDs, static Shutdown Neutraliser, Chaff, and dialogue/UI strings never match.
    Check(!edtrace::RegisterDynamicShipCueName("Manifest_ScanLoop", edtrace::odyssey::kEvManifestScanLoop) &&
          !edtrace::RegisterDynamicShipCueName("Manifest_JamSuccess", edtrace::odyssey::kEvManifestJamSuccess) &&
          !edtrace::RegisterDynamicShipCueName("scan_progress", edtrace::odyssey::kRtpcManifestScanProgress) &&
          !edtrace::RegisterDynamicShipCueName("Firing_b_Hpt_AntiUnknownShutdown_Tiny_lod0", 0x52000012u) &&
          !edtrace::RegisterDynamicShipCueName("ScannerJammerDetected", 0x52000013u) &&
          !edtrace::RegisterDynamicShipCueName("ManifestScanBlockSuccessful", 0x52000014u) &&
          !edtrace::RegisterDynamicShipCueName("Firing_b_Hpt_ChaffLauncher_Tiny_lod0", 0x52000015u),
          "exact HUD IDs, static Shutdown Neutraliser, Chaff, and dialogue strings are excluded");

    // Underscore forms (Manifest_ScanNeutraliser_*, Manifest_Jammer_*, Manifest_Jam_*) are NOT blocked.
    Check(edtrace::RegisterDynamicShipCueName("Manifest_ScanNeutraliser_Charge_b", 0x52000020u) &&
          edtrace::RegisterDynamicShipCueName("Manifest_Jammer_Active_b", 0x52000021u) &&
          edtrace::RegisterDynamicShipCueName("Manifest_Jam_Cooldown_b", 0x52000022u),
          "underscore Manifest_ScanNeutraliser / Manifest_Jammer / Manifest_Jam cues register cleanly");

    Check(edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Charge_b", kMnChargeB) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Charge_e", kMnChargeE) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Active_b", kMnActiveB) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Active_e", kMnActiveE) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Cooldown_b", kMnCoolB) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Cooldown_e", kMnCoolE) &&
          edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_ChargeProgress", kMnChargeRtpc) &&
          edtrace::RegisterDynamicShipCueName("ScanNeutraliser_Discharge_b", kMnDischargeB),
          "Manifest Scan Neutraliser 3-phase cues and charge RTPC register dynamically");
    Check(edtrace::IsDynamicShipRtpc(kMnChargeRtpc) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::Parameter, kMnChargeRtpc) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, kMnChargeB) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, kMnActiveB) &&
          ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, kMnCoolB),
          "Manifest Scan Neutraliser RTPC and StopPlayedEvent hooks are observed");

    auto mn_ptr = std::make_unique<ShipWeaponHaptics>();
    auto sfn_ptr = std::make_unique<ShipWeaponHaptics>();
    auto& mn = *mn_ptr;
    auto& sfn = *sfn_ptr;
    mn.SetActive(true);
    sfn.SetActive(true);
    mn.Accept({OnFootInputKind::Register, 600, 1, 0, 0, 0, 1}, true, false);
    mn.Accept({OnFootInputKind::Parameter, 600, 2, player_attachment, 0, 0, 1, 1}, true, false);
    sfn.Accept({OnFootInputKind::Register, 600, 1, 0, 0, 0, 1}, true, false);
    sfn.Accept({OnFootInputKind::Parameter, 600, 2, player_attachment, 0, 0, 1, 1}, true, false);

    // Phase 1 (Charging): press-and-hold ramps up with charge RTPC 0.1 -> 0.9; early release aborts cleanly.
    mn.Accept({OnFootInputKind::Post, 600, 100, kMnChargeB, 0, 21}, true, false);
    mn.Accept({OnFootInputKind::Parameter, 600, 110, kMnChargeRtpc, 0, 0, 1, 0.10f}, true, false);
    const auto f_charge_low = mn.Sample(120);
    mn.Accept({OnFootInputKind::Parameter, 600, 300, kMnChargeRtpc, 0, 0, 1, 0.90f}, true, false);
    const auto f_charge_high = mn.Sample(310);
    Check(f_charge_low.high > 0.10f && f_charge_high.high > f_charge_low.high * 1.6f &&
          f_charge_high.low > f_charge_low.low * 1.6f,
          "Manifest Scan Neutraliser charging phase ramps smoothly with charge RTPC");
    mn.Accept({OnFootInputKind::Post, 600, 350, kMnChargeE, 0, 22}, true, false);
    Check(!HapticNonzero(mn.Sample(360)),
          "Releasing Manifest Scan Neutraliser during charge aborts cleanly via Charge_e");

    // Phase 2 (Active): matches Shutdown Field Neutraliser onset + held sustain; late Charge_e does NOT cancel Active!
    mn.Accept({OnFootInputKind::Post, 600, 1000, kMnActiveB, 0, 23}, true, false);
    sfn.Accept({OnFootInputKind::Post, 600, 1000, 2864606372u, 0, 24}, true, false);
    // Late Charge_e arriving after Active_b must not kill the Active phase.
    mn.Accept({OnFootInputKind::Post, 600, 1005, kMnChargeE, 0, 25}, true, false);
    const auto f_mn_onset = mn.Sample(1010);
    const auto f_sfn_onset = sfn.Sample(1010);
    const auto f_mn_hold = mn.Sample(1200);
    const auto f_sfn_hold = sfn.Sample(1200);
    Check(f_mn_onset.high == f_sfn_onset.high && f_mn_onset.low == f_sfn_onset.low &&
          f_mn_hold.high == f_sfn_hold.high && f_mn_hold.low == f_sfn_hold.low &&
          f_mn_onset.high > f_mn_hold.high && f_mn_hold.high > 0.20f,
          "Manifest Scan Neutraliser Active phase matches Shutdown Field Neutraliser onset & held feel");

    // Phase 3 (Cooldown): releasing starts wind-down tracking falling 1.0 -> 0.2 -> 0.0 RTPC, stops on Cooldown_e.
    mn.Accept({OnFootInputKind::Post, 600, 2000, kMnActiveE, 0, 26}, true, false);
    mn.Accept({OnFootInputKind::Post, 600, 2000, kMnCoolB, 0, 27}, true, false);
    mn.Accept({OnFootInputKind::Parameter, 600, 2020, kMnChargeRtpc, 0, 0, 1, 0.80f}, true, false);
    const auto f_cool_hi = mn.Sample(2030);
    mn.Accept({OnFootInputKind::Parameter, 600, 2150, kMnChargeRtpc, 0, 0, 1, 0.20f}, true, false);
    const auto f_cool_lo = mn.Sample(2160);
    Check(f_cool_hi.high > 0.10f && f_cool_lo.high > 0.02f && f_cool_lo.high < f_cool_hi.high * 0.4f,
          "Manifest Scan Neutraliser cooldown phase fades cleanly with falling charge RTPC");
    mn.Accept({OnFootInputKind::Post, 600, 2300, kMnCoolE, 0, 28}, true, false);
    Check(!HapticNonzero(mn.Sample(2310)),
          "Manifest Scan Neutraliser cooldown terminates cleanly on Cooldown_e");

    // "Discharge" classifies as Cooldown (not Charging): fades to silence over 450 ms fallback without RTPC.
    mn.Accept({OnFootInputKind::Register, 601, 3000, 0, 0, 0, 1}, true, false);
    mn.Accept({OnFootInputKind::Parameter, 601, 3001, player_attachment, 0, 0, 1, 1}, true, false);
    mn.Accept({OnFootInputKind::Post, 601, 3010, kMnDischargeB, 0, 29}, true, false);
    Check(mn.Sample(3050).high > 0.08f && !HapticNonzero(mn.Sample(3500)),
          "Discharge cue classifies as Cooldown phase and decays cleanly via 450 ms fallback");

    // EcmAndNeutraliser slider governs Manifest Scan Neutraliser.
    edtrace::ShipWeaponCategoryScales mn_muted{};
    mn_muted.ecm_and_neutraliser = 0.0f;
    mn.SetScales(mn_muted);
    mn.Accept({OnFootInputKind::Post, 600, 4000, kMnActiveB, 0, 30}, true, false);
    Check(!HapticNonzero(mn.Sample(4050)),
          "EcmAndNeutraliser=0 mutes Manifest Scan Neutraliser");

    // --- Review regression 1: Charge telemetry never leaks across activations or defeats Cooldown fallback ---
    {
      auto fresh_mn_ptr = std::make_unique<ShipWeaponHaptics>();
      auto reused_mn_ptr = std::make_unique<ShipWeaponHaptics>();
      auto& fresh_mn = *fresh_mn_ptr;
      auto& reused_mn = *reused_mn_ptr;
      fresh_mn.SetActive(true);
      reused_mn.SetActive(true);
      for (auto* eng : {&fresh_mn, &reused_mn}) {
        eng->Accept({OnFootInputKind::Register, 610, 1, 0, 0, 0, 1}, true, false);
        eng->Accept({OnFootInputKind::Parameter, 610, 2, player_attachment, 0, 0, 1, 1}, true, false);
      }
      // Charge reused_mn to 0.90, then stop via Charge_e.
      reused_mn.Accept({OnFootInputKind::Post, 610, 100, kMnChargeB, 0, 40}, true, false);
      reused_mn.Accept({OnFootInputKind::Parameter, 610, 120, kMnChargeRtpc, 0, 0, 1, 0.90f}, true, false);
      Check(reused_mn.Sample(130).high > 0.25f, "first charge reaches high RTPC level");
      reused_mn.Accept({OnFootInputKind::Post, 610, 200, kMnChargeE, 0, 41}, true, false);

      // Start a brand-new charge without fresh RTPC: output must match a fresh actor, not stale 0.90.
      fresh_mn.Accept({OnFootInputKind::Post, 610, 500, kMnChargeB, 0, 42}, true, false);
      reused_mn.Accept({OnFootInputKind::Post, 610, 500, kMnChargeB, 0, 43}, true, false);
      const auto f_fresh = fresh_mn.Sample(510);
      const auto f_reused = reused_mn.Sample(510);
      Check(f_reused.high == f_fresh.high && f_reused.low == f_fresh.low && f_reused.high < 0.16f,
            "new charge activation starts fresh instead of leaking prior 0.90 charge telemetry");

      // Charge to 0.90, then enter Cooldown WITHOUT fresh RTPC: must use 450 ms fallback decay and reach silence.
      reused_mn.Accept({OnFootInputKind::Parameter, 610, 550, kMnChargeRtpc, 0, 0, 1, 0.90f}, true, false);
      reused_mn.Accept({OnFootInputKind::Post, 610, 600, kMnChargeE, 0, 44}, true, false);
      reused_mn.Accept({OnFootInputKind::Post, 610, 600, kMnCoolB, 0, 45}, true, false);
      Check(reused_mn.Sample(650).high > 0.10f, "cooldown starts audible via fallback decay");
      Check(!HapticNonzero(reused_mn.Sample(1500)),
            "cooldown without fresh RTPC completes its 450 ms fallback instead of holding stale charge");

      // StopPlayedEvent cancellation also prevents stale charge leakage into the next activation.
      reused_mn.Accept({OnFootInputKind::Post, 610, 2000, kMnChargeB, 0, 46}, true, false);
      reused_mn.Accept({OnFootInputKind::Parameter, 610, 2010, kMnChargeRtpc, 0, 0, 1, 0.95f}, true, false);
      reused_mn.Accept({OnFootInputKind::StopPlayedEvent, 610, 2020, kMnChargeB, 0, 46, 1}, true, false);
      reused_mn.Accept({OnFootInputKind::Post, 610, 2100, kMnChargeB, 0, 47}, true, false);
      Check(reused_mn.Sample(2110).high == f_fresh.high,
            "StopPlayedEvent invalidates charge telemetry for the next activation");
    }

    // --- Review regression 2: ChargedModule_* names parse Active separately from the module stem ---
    {
      constexpr std::uint32_t kCmActiveB = 0x53000001u;
      constexpr std::uint32_t kCmChargeE = 0x53000002u;
      constexpr std::uint32_t kCmChargeB = 0x53000003u;
      constexpr std::uint32_t kCmActActiveB = 0x53000004u;
      constexpr std::uint32_t kCmState = 0x53000005u;
      constexpr std::uint32_t kCmChargeRtpc = 0x53000006u;
      Check(edtrace::RegisterDynamicShipCueName("ChargedModule_Active_b", kCmActiveB) &&
            edtrace::RegisterDynamicShipCueName("ChargedModule_Charge_e", kCmChargeE) &&
            edtrace::RegisterDynamicShipCueName("ChargedModule_Charge_b", kCmChargeB) &&
            edtrace::RegisterDynamicShipCueName("ChargedModuleActivation_Active_b", kCmActActiveB) &&
            !edtrace::RegisterDynamicShipCueName("ChargedModule_State", kCmState) &&
            edtrace::RegisterDynamicShipCueName("ChargedModule_Charge", kCmChargeRtpc) &&
            edtrace::IsDynamicShipRtpc(kCmChargeRtpc) && !edtrace::IsDynamicShipRtpc(kCmState),
            "ChargedModule stem is stripped cleanly for phase and RTPC classification");

      auto cm_ptr = std::make_unique<ShipWeaponHaptics>();
      auto cm_ref_ptr = std::make_unique<ShipWeaponHaptics>();
      auto& cm = *cm_ptr;
      auto& cm_ref = *cm_ref_ptr;
      cm.SetActive(true);
      cm_ref.SetActive(true);
      for (auto* eng : {&cm, &cm_ref}) {
        eng->Accept({OnFootInputKind::Register, 620, 1, 0, 0, 0, 1}, true, false);
        eng->Accept({OnFootInputKind::Parameter, 620, 2, player_attachment, 0, 0, 1, 1}, true, false);
      }
      cm.Accept({OnFootInputKind::Post, 620, 100, kCmActiveB, 0, 50}, true, false);
      cm_ref.Accept({OnFootInputKind::Post, 620, 100, 2864606372u, 0, 51}, true, false);
      // A late ChargedModule_Charge_e must NOT cancel ChargedModule_Active_b!
      cm.Accept({OnFootInputKind::Post, 620, 105, kCmChargeE, 0, 52}, true, false);
      const auto f_cm_onset = cm.Sample(110);
      const auto f_ref_onset = cm_ref.Sample(110);
      const auto f_cm_hold = cm.Sample(300);
      const auto f_ref_hold = cm_ref.Sample(300);
      Check(f_cm_onset.high == f_ref_onset.high && f_cm_hold.high == f_ref_hold.high,
            "ChargedModule_Active_b classifies as Active and ignores late ChargedModule_Charge_e");

      // Unphased ChargedModuleActivation_e stops any active neutraliser phase (Charge, Active, or Cooldown).
      constexpr std::uint32_t kCmGenericE = 0x53000010u;
      Check(edtrace::RegisterDynamicShipCueName("ChargedModuleActivation_e", kCmGenericE),
            "unphased ChargedModuleActivation_e registers as neutraliser stop");
      cm.Accept({OnFootInputKind::Post, 620, 400, kCmGenericE, 0, 53}, true, false);
      Check(!HapticNonzero(cm.Sample(410)),
            "unphased ChargedModuleActivation_e stops Active neutraliser phase");
      cm.Accept({OnFootInputKind::Post, 620, 500, kCmChargeB, 0, 54}, true, false);
      Check(HapticNonzero(cm.Sample(510)), "Charge_b active prior to unphased stop");
      cm.Accept({OnFootInputKind::Post, 620, 520, kCmGenericE, 0, 55}, true, false);
      Check(!HapticNonzero(cm.Sample(530)),
            "unphased ChargedModuleActivation_e stops Charge neutraliser phase");

      // Thargoid PlayerVesselShutdown = ShutDown stops active ship weapon voices immediately.
      cm.Accept({OnFootInputKind::Post, 620, 600, 4166670108u, 0, 56}, true, false);  // Medium Beam start
      Check(HapticNonzero(cm.Sample(620)), "ship beam active prior to vessel shutdown");
      cm.Accept({OnFootInputKind::State, 0, 630, edtrace::odyssey::kStPlayerVesselShutdown,
                 edtrace::odyssey::kStShutDown, 0, 1, 0}, true, false);
      Check(!HapticNonzero(cm.Sample(640)),
            "PlayerVesselShutdown=ShutDown cancels active ship weapon voices immediately");
    }

    // --- Review regression 3: Full supported variant set fits with partitioned Start/Stop & overflow stats ---
    {
      edtrace::ResetDynamicShipCueRegistry();
      std::uint32_t next_id = 0x54000001u;
      const char* prefixes[] = {"Firing_", "Firing_b_", "Firing_e_"};
      const char* modules[] = {"Hpt_FSDDestabiliser_Fixed_", "Hpt_MineLauncher_Fixed_"};
      const char* sizes[] = {"Small", "Medium", "Large"};
      const char* lods[] = {"_lod0", "_lod1"};
      for (const char* prefix : prefixes) {
        for (const char* mod : modules) {
          for (const char* sz : sizes) {
            for (const char* lod : lods) {
              const std::string name = std::string(prefix) + mod + sz + lod;
              Check(edtrace::RegisterDynamicShipCueName(name.c_str(), next_id++),
                    "all 36 FSD Destabiliser and Mine firing variants register without exhausting capacity");
            }
          }
        }
      }
      Check(edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Charge_b", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Charge_e", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Active_b", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Active_e", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Cooldown_b", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Cooldown_e", next_id++) &&
            edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_ChargeProgress", next_id++),
            "Manifest Scan Neutraliser cues and RTPC still register after all 36 mine variants");
      const auto stats_full = edtrace::GetDynamicShipCueStats();
      Check(stats_full.registered_cues == 42u && stats_full.registered_rtpcs == 1u &&
            stats_full.cue_overflows == 0u && stats_full.rtpc_overflows == 0u,
            "dynamic registry reports exact registered counts with zero overflows");

      // Saturating Neutraliser Starts increments cue_overflows while leaving Stop slots 100% intact.
      edtrace::ResetDynamicShipCueRegistry();
      for (std::uint32_t i = 0; i < 32u; ++i) {
        const std::string nm = "ManifestScanNeutraliser_Active_" + std::to_string(i) + "_b";
        Check(edtrace::RegisterDynamicShipCueName(nm.c_str(), 0x55000001u + i),
              "all 32 neutraliser start slots fill cleanly");
      }
      Check(!edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_Active_Overflow_b", 0x55000100u),
            "33rd unique neutraliser start fails cleanly on saturation");
      for (std::uint32_t i = 0; i < 32u; ++i) {
        const std::string nm = "ManifestScanNeutraliser_Active_" + std::to_string(i) + "_e";
        Check(edtrace::RegisterDynamicShipCueName(nm.c_str(), 0x55000201u + i),
              "all 32 matching neutraliser stop cues still register even when start partition is saturated");
      }
      Check(edtrace::RegisterDynamicShipCueName("Firing_Hpt_FSDDestabiliser_Fixed_Large_lod0", 0x55000300u),
            "saturated neutraliser partition does not block mine discovery");
      // Saturating RTPC table surfaces rtpc_overflows.
      for (std::uint32_t i = 0; i < 16u; ++i) {
        const std::string nm = "ManifestScanNeutraliser_ChargeLevel_" + std::to_string(i);
        Check(edtrace::RegisterDynamicShipCueName(nm.c_str(), 0x55000401u + i),
              "all 16 dynamic RTPC slots fill cleanly");
      }
      Check(!edtrace::RegisterDynamicShipCueName("ManifestScanNeutraliser_ChargeLevel_Overflow", 0x55000500u),
            "17th dynamic RTPC fails cleanly on saturation");
      const auto stats_sat = edtrace::GetDynamicShipCueStats();
      Check(stats_sat.cue_overflows == 1u && stats_sat.rtpc_overflows == 1u,
            "saturation counters surface cue and RTPC overflows instead of dropping silently");
    }

    edtrace::ResetDynamicShipCueRegistry();
  }
  return 0;
}
