#include "edtrace/ship_weapon_haptics.hpp"

#include <cstdio>
#include <cstdlib>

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
    Check(ecm.high > 0.60f && ecm.left > 0.30f, "ECM delivers EM shockwave across all 4 motors");
    // Shutdown Field Neutraliser V1 & Thargoid Pulse Neutraliser V2 (StopPlayedEvent cancellation)
    Check(ShipWeaponHaptics::Observes(OnFootInputKind::StopPlayedEvent, 3257270621u),
          "Thargoid Pulse Neutraliser V2 observes StopPlayedEvent");
    util.Accept({OnFootInputKind::Post,99,8000,3257270621u,0,8},true,false);
    const auto sfn = util.Sample(8100);
    Check(sfn.high > 0.30f && sfn.left > 0.15f, "Thargoid Pulse Neutraliser V2 sustains harmonic counter-field");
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
  return 0;
}
