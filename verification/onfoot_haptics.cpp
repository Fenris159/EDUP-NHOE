#include "edtrace/onfoot_haptics.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/spatial_cache.hpp"
#include "edtrace/xbox_rumble_queue.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>

using namespace edtrace;
namespace {
void Check(bool condition, const char* name) { if (!condition) { std::fprintf(stderr,"FAIL %s\n",name); std::exit(1); } }
bool Same(float first, float second) { return std::fabs(first-second) < .000001f; }
void Frame(HapticFrame actual, HapticFrame expected, const char* name) {
  Check(Same(actual.low,expected.low) && Same(actual.high,expected.high) && Same(actual.left,expected.left) && Same(actual.right,expected.right),name);
}
void Registered(OnFootHaptics& engine, std::uint64_t object) {
  engine.Accept({OnFootInputKind::Register,object,0,0,0,0,1,0});
}
void Parameter(OnFootHaptics& engine, std::uint64_t object, std::uint32_t id, float value, std::uint64_t now=0, int result=1) {
  engine.Accept({OnFootInputKind::Parameter,object,now,id,0,0,result,value});
}
void Local(OnFootHaptics& engine, std::uint64_t object, bool first=true) {
  Registered(engine,object);
  Parameter(engine,object,1497268741,1);
  Parameter(engine,object,103566125,1);
  if (first) engine.Accept({OnFootInputKind::Switch,object,0,1979902012,998496889,0,1,0});
}
void Post(OnFootHaptics& engine, std::uint64_t object, std::uint32_t id, std::uint64_t now, std::uint32_t playing=1,
          float distance=-1.0f, float azimuth=0.0f) {
  engine.Accept({OnFootInputKind::Post,object,now,id,0,playing,0,0,{},distance,azimuth});
}
void Switch(OnFootHaptics& engine, std::uint64_t object, std::uint32_t group, std::uint32_t state, std::uint64_t now=0, int result=1) {
  engine.Accept({OnFootInputKind::Switch,object,now,group,state,0,result,0});
}
void State(OnFootHaptics& engine, std::uint32_t group, std::uint32_t state, std::uint64_t now=0, int result=1) {
  engine.Accept({OnFootInputKind::State,0,now,group,state,0,result,0});
}
}
int main() {
  {
    OnFootHaptics engine; engine.SetActive(true);
    Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{},"unknown emitter stays quiet");
    Registered(engine,7); Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{},"defaults do not prove ownership");
    Parameter(engine,7,1497268741,1,0,0); Parameter(engine,7,103566125,1);
    engine.Accept({OnFootInputKind::Switch,7,0,1979902012,998496889,0,1,0});
    Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{},"failed attachment update stays untrusted");
    Local(engine,7,false); Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{},"unobserved first person stays quiet");
    Local(engine,7); Parameter(engine,7,1497268741,0);
    Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{},"explicit unattached emitter stays quiet");
    Local(engine,7); Post(engine,7,1697380579,1000,0); Frame(engine.Sample(1000),{},"failed post creates no effect");
  }
  {
    OnFootHaptics engine; Local(engine,7); engine.SetActive(true);
    Post(engine,7,1697380579,1000); Frame(engine.Sample(1000),{.12f,.18f,0,.46f},"rifle onset reaches intended motors");
    Frame(engine.Sample(1100),{.03f,.08f,0,.20f},"automatic fire sustains after onset");
    Post(engine,7,1119934880,1100); Frame(engine.Sample(1100),{},"native release stops sustained fire");
    Post(engine,7,1697380579,2000); Frame(engine.Sample(3499),{.03f,.08f,0,.20f},"held fire remains before watchdog boundary");
    Frame(engine.Sample(3500),{},"missing native release cannot hold forever");
    Post(engine,7,1697380579,4000); Parameter(engine,7,3661999171,1.2f,5000);
    Frame(engine.Sample(5499),{.03f,.08f,0,.20f},"native duration update renews a held effect");
    Frame(engine.Sample(5500),{},"stale native duration expires exactly");
  }
  {
    OnFootHaptics engine; Local(engine,7); engine.SetActive(true);
    Post(engine,7,451507206,1000); Frame(engine.Sample(1060),{.06f,.13f,0,.24f},"pistol impulse has a finite decay");
    Frame(engine.Sample(1120),{},"pistol impulse ends at its boundary");
    Post(engine,7,1697380579,2000); engine.SetActive(false); Frame(engine.Sample(2000),{},"focus or mode loss clears all output");
    engine.SetActive(true); Frame(engine.Sample(2010),{},"focus regain does not replay old fire");
    Post(engine,7,1697380579,3000); Registered(engine,7); Frame(engine.Sample(3010),{},"reused object loses old effects");
    Post(engine,7,1697380579,3100); Frame(engine.Sample(3100),{},"reused object needs new ownership evidence");
    Local(engine,7); Post(engine,7,1697380579,4000);
    engine.Accept({OnFootInputKind::Unregister,7,4010,0,0,0,1,0}); Frame(engine.Sample(4010),{},"unregister clears effects immediately");
  }
  {
    OnFootHaptics engine; Local(engine,7); Local(engine,8); engine.SetActive(true);
    Post(engine,7,3753075143,1000); Post(engine,8,3753075161,1015);
    Frame(engine.Sample(1020),{.42f,.24f,0,0},"paired landing holds full 28 ms plateau without restarting twice");
    const auto mid = engine.Sample(1101);
    Check(mid.low > 0.20f && mid.low < 0.22f && mid.high > 0.11f && mid.high < 0.13f,
          "paired landing decays smoothly after plateau");
    Frame(engine.Sample(1175),{},"landing pulse ends normally at 175 ms");

    // Low-G landing stays weighty (>= 0.82x floor) and normal landing never blocks hard landing 10 ms later
    Parameter(engine,7,2685955085,0.10f,2000);  // 0.1G moon
    Parameter(engine,7,2163055706,1.0f,2000);   // gentle footplant velocity
    Post(engine,7,3753075143,2000);
    const auto low_g = engine.Sample(2010);
    Check(low_g.low > 0.34f && low_g.low < 0.40f,"low-G normal landing keeps crisp tactile weight");
    Post(engine,7,1271357006,2010);  // HUM_Shared_JumpLand_Impact_Metal 10 ms after normal landing
    Frame(engine.Sample(2025),{.64f,.50f,.14f,.14f},
          "hard landing uses its own cue group and supersedes normal landing within 30 ms");
    // Hard landing also clearly outweighs even the strongest normal surface (MetalGrate 0.46/0.50) at 1.0G
    Parameter(engine,7,2685955085,1.0f,2300);
    Parameter(engine,7,2163055706,2.0f,2300);
    Post(engine,7,2477942780,2300);  // Metal_Grate landing
    Post(engine,7,1271357006,2310);  // Hard landing 10 ms later
    Frame(engine.Sample(2325),{.64f,.50f,.14f,.14f},
          "hard landing outweighs Metal_Grate on both low and high motors");
  }
  {
    OnFootHaptics engine; Local(engine,7); Local(engine,8); engine.SetActive(true);
    Post(engine,7,63371630,1000); Frame(engine.Sample(1000),{},"unknown gait never enables footstep vibration");

    // Humanoid_speed alone (without explicit sprint humanoid_locomotion == 6.0) MUST stay silent.
    std::uint64_t t = 1100;
    for (float speed : {1.5f, 2.0f, 3.0f, 6.0f, 8.0f}) {
      Parameter(engine,7,2410709172,speed,t);
      Post(engine,7,63371632,t); Frame(engine.Sample(t),{},"Humanoid_speed alone never enables footsteps");
      t += 100;
    }

    // All non-sprint humanoid_locomotion profiles stay strictly silent on both planet and concourse:
    // 0..2 crouch, 3..5 combat walk/jog/non-sprint run, 7..8 other, 9..10 concourse walk/jog, 11 slide/over-threshold,
    // plus off-tolerance values around 6.0.
    State(engine,odyssey::kStOnFootLocation,odyssey::kStSocialSpace,t);
    for (float non_sprint : {0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 5.9f, 6.1f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f}) {
      Parameter(engine,7,1913340400,non_sprint,t);
      Parameter(engine,7,2410709172,6.0f,t);
      Post(engine,7,1941504945,t); Frame(engine.Sample(t),{},"non-sprint humanoid_locomotion stays silent on Metal_Solid");
      Post(engine,7,3267942691,t + 40); Frame(engine.Sample(t + 40),{},"non-sprint humanoid_locomotion stays silent on Carpet_Metal");
      Post(engine,7,63371630,t + 80); Frame(engine.Sample(t + 80),{},"non-sprint humanoid_locomotion stays silent on Sand");
      t += 120;
    }

    Parameter(engine,8,1913340400,6.0f,t);
    Post(engine,7,2344147353,t); Frame(engine.Sample(t),{},"another emitter cannot enable local sprint gait");
    t += 100;
    Parameter(engine,7,1913340400,6.0f,t,0);
    Post(engine,7,63371630,t); Frame(engine.Sample(t),{},"failed locomotion requests cannot enable sprinting");
    t += 100;

    // Active sprint (MovementProfile 11 -> humanoid_locomotion == 6.0) enables dual-motor footsteps on concourse & planet.
    Parameter(engine,7,1913340400,6.0f,t);
    Post(engine,7,1941504945,t);
    Frame(engine.Sample(t),{.16f,.13f,0,0},"active sprint on concourse Metal_Solid produces grounded thud + metallic ring");
    Frame(engine.Sample(t + 19),{.16f,.13f,0,0},"Metal_Solid sprint step holds 20 ms ERM spin-up plateau");
    Frame(engine.Sample(t + 65),{},"Metal_Solid sprint contact ends at 65 ms");
    t += 100;
    Post(engine,7,63371630,t);
    Frame(engine.Sample(t),{.16f,.09f,0,0},"active sprint on Sand delivers grounded thud + light granular shift");
    Frame(engine.Sample(t + 19),{.16f,.09f,0,0},"Sand sprint step holds 20 ms ERM spin-up plateau");
    Frame(engine.Sample(t + 70),{},"Sand sprint contact ends at 70 ms");
    t += 100;
    Post(engine,7,2344147353,t);
    Frame(engine.Sample(t),{.15f,.15f,0,0},"active sprint on gravel produces grounded crunch + granular scatter");
    Frame(engine.Sample(t + 78),{},"gravel crunch ends at 78 ms");
    t += 1400;
    Post(engine,7,63371632,t); Frame(engine.Sample(t),{.16f,.09f,0,0},"applied native sprint state persists until changed");
    t += 100;

    // Exiting sprint to concourse jog (10.0), combat jog (4.0), fast non-sprint run (5.0), or walk (3.0/9.0) immediately silences footsteps.
    for (float exit_gait : {5.0f, 4.0f, 10.0f, 9.0f, 3.0f, 0.0f}) {
      Parameter(engine,7,1913340400,6.0f,t);
      Parameter(engine,7,1913340400,exit_gait,t + 10);
      Post(engine,7,63371630,t + 20); Frame(engine.Sample(t + 20),{},"exiting sprint immediately disables new footstep contacts");
      t += 100;
    }

    Parameter(engine,7,1913340400,6.0f,t);
    Parameter(engine,7,1913340400,-1.0f,t + 10);
    Post(engine,7,63371630,t + 20); Frame(engine.Sample(t + 20),{},"negative locomotion metadata clears sprint and stays silent");
    t += 100;
    Parameter(engine,7,1913340400,6.0f,t); engine.SetActive(false); engine.SetActive(true);
    Post(engine,7,63371630,t); Frame(engine.Sample(t),{},"focus regain needs a new native sprint update");
    t += 100;
    engine.SetActive(false); Parameter(engine,7,1913340400,6.0f,t); engine.SetActive(true);
    Post(engine,7,63371630,t); Frame(engine.Sample(t),{},"inactive locomotion requests cannot restore an old sprint state");
    t += 100;
    Parameter(engine,7,1913340400,6.0f,t); Parameter(engine,7,103566125,0,t);
    Parameter(engine,7,103566125,1,t + 50);
    Post(engine,7,63371630,t + 50); Frame(engine.Sample(t + 50),{},"ownership regain does not reuse an old sprint state");
    t += 100;
    Parameter(engine,7,1913340400,6.0f,t); Local(engine,7);
    Post(engine,7,63371630,t); Frame(engine.Sample(t),{},"reused emitter loses its old sprint gait");
    t += 100;
    // Non-sprint walk/jog suppression increments rejected stats
    const auto rej_before_walk = engine.Stats().rejected;
    Parameter(engine,7,1913340400,10.0f,t);
    Post(engine,7,63371630,t);
    Check(engine.Stats().rejected == rej_before_walk + 1 && !HapticNonzero(engine.Sample(t)),
          "non-sprint footstep rejection increments rejected telemetry counter");
    t += 100;
    // OnFootDeath clears in-flight pulses (including trigger kicks, while playing
    // the collapse thud) and invalidates sprint gait
    Parameter(engine,7,1913340400,6.0f,t);
    Post(engine,7,63371630,t);
    Post(engine,7,1697380579,t);  // kinetic rifle onset adds right-trigger kick
    Check(engine.Sample(t).right > 0.40f, "pre-death rifle trigger pulse active alongside sprint step");
    State(engine,1141615480,779278001,t + 10);  // OnFootDeath = Death
    Frame(engine.Sample(t + 30),{.85f,.50f,0,0},"death clears prior pulses and plays collapse thud");
    t += 450;
    Post(engine,7,63371630,t);
    Frame(engine.Sample(t),{},"OnFootDeath clears stale sprint gait on reused emitter");
    t += 100;
    // OnFootLocation=NotOnFoot invalidates sprint gait across boarding/disembarking
    State(engine,1141615480,655265632,t);  // Alive
    Parameter(engine,7,1913340400,6.0f,t + 10);
    Post(engine,7,63371630,t + 10);
    Check(HapticNonzero(engine.Sample(t + 10)), "fresh sprint locomotion resumes after respawn");
    State(engine,1686696083,1647747807,t + 100);  // OnFootLocation = NotOnFoot
    Post(engine,7,63371630,t + 120);
    Frame(engine.Sample(t + 120),{},"OnFootLocation=NotOnFoot clears stale sprint gait on reused emitter");
  }
  {
    OnFootHaptics engine; Local(engine,7,false); engine.SetActive(true);
    Post(engine,7,3666194431,900); Frame(engine.Sample(900),{},"orphan jetpack cutoff is silent");
    Post(engine,7,3666194424,1000); Frame(engine.Sample(1000),{},"jetpack begins at zero");
    Frame(engine.Sample(1012),{.46f,.30f,0,0},"jetpack ignition reaches its designed main-motor kick");
    Frame(engine.Sample(1065),{.34f,.215f,0,0},"ignition settles into thrust");
    Frame(engine.Sample(1090),{.22f,.13f,0,0},"jetpack sustain needs no invented third event");
    Post(engine,7,3666194424,2000); Frame(engine.Sample(2012),{.22f,.13f,0,0},"repeated jetpack start does not re-kick or stack");
    Local(engine,8,false); Post(engine,8,3666194431,3000);
    Frame(engine.Sample(3000),{.22f,.13f,0,0},"another emitter cannot stop local thrust");
    Post(engine,7,3666194431,5000); Frame(engine.Sample(5050),{.11f,.065f,0,0},"native cutoff fades current jetpack contribution");
    Frame(engine.Sample(5100),{},"cutoff reaches silence at exactly 100 ms");
    Post(engine,7,4217999457,5200);
    Frame(engine.Sample(5200),{},"recharge start UI stays silent");
    Post(engine,7,1053929888,5300);
    Frame(engine.Sample(5300),{.05f,.12f,0,0},"jumpAssist_Recharged plays crisp ready tick, not propulsion rumble");
    Frame(engine.Sample(5319),{.05f,.12f,0,0},"ready tick holds 20 ms plateau across 50 Hz tick window");
    Frame(engine.Sample(5355),{},"ready tick ends cleanly at 55 ms");
  }
  {
    OnFootHaptics engine; Local(engine,7,false); engine.SetActive(true);
    Post(engine,7,3666194424,1000); Post(engine,7,3666194424,10950);
    Frame(engine.Sample(10999),{.22f,.13f,0,0},"jetpack remains active until its missing-stop bound");
    Frame(engine.Sample(11000),{},"missing jetpack stop clears at ten seconds without restarting");
    Post(engine,7,3666194431,11001); Frame(engine.Sample(11001),{},"late cutoff after watchdog stays silent");
    Post(engine,7,3666194424,12000); engine.SetActive(false); engine.SetActive(true);
    Frame(engine.Sample(12012),{},"focus cancellation does not resume an old jetpack hold");
    Post(engine,7,3666194424,13000); Parameter(engine,7,103566125,0,13020);
    Frame(engine.Sample(13020),{},"ownership loss cancels jetpack immediately");
    Local(engine,7,false); Post(engine,7,3666194424,14000);
    engine.Accept({OnFootInputKind::Unregister,7,14020,0,0,0,1,0});
    Frame(engine.Sample(14020),{},"jetpack stops on emitter destruction");
    Local(engine,9,false); Parameter(engine,9,1497268741,0);
    Post(engine,9,3666194424,15000); Frame(engine.Sample(15012),{},"nonlocal jetpack stays silent");
    Local(engine,9,false); Post(engine,9,3666194424,16000,0);
    Frame(engine.Sample(16012),{},"failed jetpack post stays silent");
  }
  {
    struct Expected { unsigned id; float right; };
    const Expected samples[] = {{1697380579,.46f},{3630856506,.32f},{3755637326,.44f},{238052904,.68f},
      {2117087806,.64f},{451507206,.48f},{878784778,.34f},{2173789774,.50f},
      {2780503128,.60f},{1492093878,.56f},{1020436630,.36f},{3918225526,.28f}};
    for (const auto& item : samples) {
      OnFootHaptics engine; Local(engine,7); engine.SetActive(true); Post(engine,7,item.id,1000);
      Check(Same(engine.Sample(1000).right,item.right),"each weapon family has its own intended trigger strength");
    }
  }
  {
    OnFootHaptics engine; Registered(engine,7); Parameter(engine,7,1497268741,1); engine.SetActive(true);
    Post(engine,7,476288594,900); Frame(engine.Sample(900),{},"vehicle perspective must be explicitly observed");
    engine.Accept({OnFootInputKind::Switch,7,950,1979902012,931160808,0,1,0});
    Post(engine,7,476288594,1000); Frame(engine.Sample(1000),{.04f,.07f,0,.26f},"mounted turret has light body and right-trigger feedback without on-foot inside marker");
    Frame(engine.Sample(1030),{.02f,.035f,0,.13f},"turret pulse follows each actual shot with finite decay");
    Frame(engine.Sample(1060),{},"turret release needs no synthetic held-fire loop");
    Parameter(engine,7,103566125,0,1100); Post(engine,7,313889439,1200);
    Frame(engine.Sample(1200),{},"missile ejection begins with a ramp instead of an instantaneous impact");
    Frame(engine.Sample(1225),{.40f,.12f,.60f,0},"missile launch pushes through body and left trigger");
    Frame(engine.Sample(1260),{.40f,.12f,.60f,0},"missile ejection plateau lasts through its push");
    Frame(engine.Sample(1340),{.20f,.06f,.30f,0},"missile push has a longer controlled release");
    Frame(engine.Sample(1420),{},"missile launch finishes at 220 ms");
    for (unsigned id : {1591166666u,922802779u,1252404837u,1429625105u,1207267404u,1393800649u}) Post(engine,7,id,1500);
    Frame(engine.Sample(1500),{},"projectile flight, lock sounds, startup and mechanical spool do not impersonate a launch or shot");
    Post(engine,7,476288594,1600); Post(engine,7,313889439,1600);
    Frame(engine.Sample(1625),{.40f,.12f,.60f,.15166667f},"simultaneous turret and missile preserve separate trigger contributions");
    Parameter(engine,7,1497268741,0,1630); Frame(engine.Sample(1630),{},"detaching a vehicle weapon cancels its feedback");
    Post(engine,7,476288594,1640); Frame(engine.Sample(1640),{},"a nonlocal mounted weapon cannot start trigger feedback");
    Parameter(engine,7,1497268741,1,1700); Post(engine,7,476288594,1700,0);
    Frame(engine.Sample(1700),{},"failed mounted-weapon post stays silent");
    engine.Accept({OnFootInputKind::Switch,7,1800,1979902012,998496889,0,1,0});
    Post(engine,7,476288594,1800); Frame(engine.Sample(1800),{},"handheld first-person state cannot qualify a mounted-weapon cue");
    Post(engine,7,1697380579,1900); Frame(engine.Sample(1900),{},"vehicle eligibility does not weaken on-foot inside ownership");
  }
  Frame(HapticMaximum({.3f,.1f,.7f,0},{.2f,.4f,0,.8f}),{.3f,.4f,.7f,.8f},"new effects preserve stronger authored channels");
  Frame(HapticScale({std::numeric_limits<float>::quiet_NaN(),2,-1,.5f},.5f),{0,.5f,0,.25f},"invalid amplitudes cannot escape the unit range");

  // --- SpatialCache lock-free 3D distance + azimuth unit checks ---
  {
    SpatialCache cache;
    AkTransform listener{{0,0,1},{0,1,0},{10,0,0}};  // facing +Z, up +Y => right = +X
    cache.UpdateSingle(1, listener);
    AkTransform right_obj{{0,0,1},{0,1,0},{15,0,0}};  // 5 m to the right
    cache.UpdateSingle(500, right_obj);
    const auto s_right = cache.Query(500);
    Check(s_right.valid && Same(s_right.distance, 5.0f) && Same(s_right.azimuth, 1.0f), "spatial cache computes right distance and +1 azimuth");
    AkTransform left_obj{{0,0,1},{0,1,0},{7,0,4}};    // (-3,0,4) => d=5, azimuth=-0.6
    cache.UpdateSingle(501, left_obj);
    const auto s_left = cache.Query(501);
    Check(s_left.valid && Same(s_left.distance, 5.0f) && Same(s_left.azimuth, -0.6f), "spatial cache computes angled left azimuth");
    AkTransform multi[2] = {{{0,0,1},{0,1,0},{100,0,0}}, {{0,0,1},{0,1,0},{12,0,0}}};
    cache.UpdateMultiple(502, multi, 2);
    const auto s_multi = cache.Query(502);
    Check(s_multi.valid && Same(s_multi.distance, 2.0f), "SetMultiplePositions selects nearest emitter to listener 1");
    cache.Remove(500);
    Check(!cache.Query(500).valid, "Unregister clears cached emitter position");
  }

  // --- Terrain surfaces, sprint-only humanoid_locomotion (6.0), Gravity micro-G, Quiet mod & Hard landing ---
  {
    OnFootHaptics engine; Local(engine,7); engine.SetActive(true);
    Parameter(engine,7,1913340400,4.0f,950);   // normal planet walk/jog (non-sprint)
    Post(engine,7,1941504945,950); Frame(engine.Sample(950),{},"normal walk/jog (locomotion 4.0) keeps footsteps silent");
    Parameter(engine,7,1913340400,10.0f,1000); // concourse normal walk/jog (non-sprint)
    Post(engine,7,1941504945,1000); Frame(engine.Sample(1000),{},"concourse walk/jog (locomotion 10.0) keeps footsteps silent");
    Parameter(engine,7,1913340400,6.0f,1100);  // active sprint (MovementProfile 11)
    Post(engine,7,1941504945,1100); Frame(engine.Sample(1100),{.16f,.13f,0,0},"Metal_Solid sprint step gives grounded thud + metallic clank");
    Post(engine,7,2731902977,1200); Frame(engine.Sample(1200),{.18f,.16f,0,0},"Metal_Grate gives heavier deck thud + resonant clang");
    Post(engine,7,3305300391,1300); Frame(engine.Sample(1300),{.16f,.11f,0,0},"Concrete gives firm rigid stride");
    Post(engine,7,1606340947,1400); Frame(engine.Sample(1400),{.16f,.13f,0,0},"Ice_Gravel gives crisp crystalline crunch");
    Post(engine,7,2191221150,1500); Frame(engine.Sample(1500),{.17f,.09f,0,0},"Organic_Fungus gives soft damped thud + subtle brush");
    for (std::size_t i = 1; i < odyssey::kSurfaceEnvelopes.size(); ++i) {
      const auto& env = odyssey::kSurfaceEnvelopes[i];
      Check(env.step_peak.low >= 0.15f && env.step_peak.high >= 0.09f && env.step_peak.low >= env.step_peak.high &&
            env.step_peak.left == 0.0f && env.step_peak.right == 0.0f,
            "every sprint surface drives both grip motors with left thud weight >= right surface texture");
    }
    Parameter(engine,7,2685955085,0.05f,1600);  // micro-G < 0.1G magnetic boots
    Post(engine,7,1941504945,1600); Frame(engine.Sample(1600),{.16f,.17f,0,0},"micro-G adds magnetic-boot lock click");
    Parameter(engine,7,2685955085,1.0f,1700); Parameter(engine,7,3719105271,1.0f,1700);
    Post(engine,7,1941504945,1700); Frame(engine.Sample(1700),{.096f,.078f,0,0},"Footstep_Quiet_Mod attenuates step by 40 percent");
    Post(engine,7,1271357006,2000); Frame(engine.Sample(2015),{.64f,.50f,.14f,.14f},"Hard landing delivers heavy impact plateau");
  }

  // --- Spatial proximity grenades, explosions, explicit attachedToPlayer=0 & docked-pad guards ---
  {
    OnFootHaptics engine; Registered(engine,800); engine.SetActive(true);
    // Live-verified Frag detonation (4286220660): inverse-square blast (d_half=6 m, R_max=25 m), steeper trigger rolloff!
    Post(engine,800,odyssey::kEvGrenadeFragDetonate,1000,1,-1.0f,0.0f);
    Frame(engine.Sample(1020),{},"detached frag grenade without SetPosition distance stays silent");
    Post(engine,800,odyssey::kEvGrenadeFragDetonate,1100,1,25.0f,0.0f);
    Frame(engine.Sample(1120),{},"frag grenade at/beyond 25 m radius stays silent");
    Post(engine,800,odyssey::kEvGrenadeFragDetonate,1200,1,0.0f,0.0f);
    const auto frag_close = engine.Sample(1220);
    Frame(frag_close,{.85f,.72f,.34f,.34f},"frag grenade at 0 m delivers full blast plateau");
    {
      auto curve = std::make_unique<OnFootHaptics>(); Registered(*curve,800); curve->SetActive(true);
      Post(*curve,800,odyssey::kEvGrenadeFragDetonate,1000,1,4.0f,0.0f);
      const auto frag_near = curve->Sample(1020);
      Post(*curve,800,odyssey::kEvGrenadeFragDetonate,2000,1,10.0f,0.0f);
      const auto frag_mid = curve->Sample(2020);
      Post(*curve,800,odyssey::kEvGrenadeFragDetonate,3000,1,15.0f,0.0f);
      const auto frag_far = curve->Sample(3020);
      Check(frag_near.low > 0.50f && frag_mid.low > 0.14f && frag_mid.low < 0.25f &&
            frag_far.low > 0.05f && frag_far.low < frag_mid.low * 0.55f &&
            frag_mid.left < 0.03f && frag_near.left > frag_mid.left * 5.0f,
            "frag grenade follows inverse-square dropoff with steeper trigger rolloff");
      Post(*curve,800,odyssey::kEvGrenadeEmpDetonate,4000,1,10.0f,0.0f);
      const auto emp_mid = curve->Sample(4015);
      Check(emp_mid.high > 0.05f && emp_mid.high < 0.12f && emp_mid.right < 0.01f,
            "EMP grenade drops sharply by 10 m with calm triggers");
    }

    // Live-verified Shield Disruptor (EMP) detonation (3509321062): inverse-square dual-wave (d_half=4.5 m, R_max=18 m)
    Post(engine,800,odyssey::kEvGrenadeEmpDetonate,2400,1,18.0f,0.0f);
    Frame(engine.Sample(2420),{},"EMP grenade at/beyond 18 m radius stays silent");
    Post(engine,800,odyssey::kEvGrenadeEmpDetonate,2500,1,0.0f,1.0f);    // hard right azimuth
    const auto emp = engine.Sample(2515);
    Check(emp.high > emp.low && emp.right > emp.left && emp.high > 0.70f,
          "EMP grenade delivers right-biased crackle and stereo pan");
    Check(HapticNonzero(engine.Sample(2720)), "EMP grenade delivers secondary shockwave pulse");

    // Shield Projector dome (4209724718/4209724713) & fuse (2683323764) stay silent.
    for (std::uint32_t shield_proj : {4209724718u, 4209724713u, 2683323764u}) {
      Post(engine,800,shield_proj,3050,1,1.0f,0.0f);
      Frame(engine.Sample(3070),{},"Shield Projector deploy/expire/fuse stays silent");
    }

    // 388898315 is in-hand grenade prime/arm (never a detached explosion blast), deduped right after FP prime.
    Post(engine,800,odyssey::kEvGrenadePrimeArm,3100,1,0.0f,0.0f);
    Frame(engine.Sample(3110),{},"in-hand grenade prime arm (388898315) never fires as a detached blast");
    {
      OnFootHaptics prime_eng; Registered(prime_eng,810); prime_eng.SetActive(true);
      Parameter(prime_eng,810,1497268741,1,1); Parameter(prime_eng,810,103566125,1,1);
      Post(prime_eng,810,2007040612u,100);  // FOL_HUM_FP_Grenade_Primed_L
      Frame(prime_eng.Sample(110),{.08f,.18f,0,.22f},"FP grenade prime triggers crisp pin-pull pulse");
      Post(prime_eng,810,odyssey::kEvGrenadePrimeArm,202);  // +102 ms later: deduped (never blasts!)
      Frame(prime_eng.Sample(210),{},"388898315 dedupes cleanly right after FOL_HUM_FP_Grenade_Primed");
      Post(prime_eng,810,odyssey::kEvGrenadePrimeArm,500);  // standalone quick prime
      Frame(prime_eng.Sample(510),{.08f,.18f,0,.22f},"standalone 388898315 gives crisp prime click, not blast");
    }

    Post(engine,800,776914815,3200,1,15.0f,0.0f);   // Explosion_Missile at 15 m (d_half=9 m, R_max=40 m)
    const auto missile_mid = engine.Sample(3220);
    Check(missile_mid.low > 0.10f && missile_mid.low < 0.20f && missile_mid.left < 0.02f,
          "audio-only Explosion_Missile follows inverse-square dropoff with calm triggers at 15 m");
    {
      auto blast = std::make_unique<OnFootHaptics>(); Registered(*blast,800); blast->SetActive(true);
      Post(*blast,800,776914815,1000,1,40.0f,0.0f);
      Frame(blast->Sample(1020),{},"Explosion_Missile silent at/beyond 40 m");
      Post(*blast,800,2441375074,2000,1,60.0f,0.0f);
      Frame(blast->Sample(2020),{},"Explosion_Mortar silent at/beyond 60 m");
      Post(*blast,800,2441375074,2200,1,15.0f,0.0f);
      const auto mortar_mid = blast->Sample(2220);
      Post(*blast,800,2441375074,3000,1,35.0f,0.0f);
      const auto mortar_far = blast->Sample(3020);
      Check(mortar_mid.low > 0.25f && mortar_far.low > 0.04f && mortar_far.low < mortar_mid.low * 0.30f &&
            mortar_far.left < 0.01f,
            "medium explosions follow inverse-square blast curve");
      Post(*blast,800,1124285800,4000,1,120.0f,0.0f);
      Frame(blast->Sample(4020),{},"large vehicle explosion silent at/beyond 120 m");
      Post(*blast,800,1124285800,4200,1,30.0f,0.0f);
      const auto veh_mid = blast->Sample(4225);
      Check(veh_mid.low > 0.32f && veh_mid.low < 0.45f,
            "large vehicle explosion scales realistically at 30 m");
    }

    // Explicit attachedToPlayer=0 (NPC ship/humanoid) MUST stay silent even within spatial radius!
    Registered(engine,801);
    Parameter(engine,801,1497268741,0,3800);
    Post(engine,801,776914815,3850,1,5.0f,0.0f);
    Frame(engine.Sample(3870),{},"explicit attachedToPlayer=0 NPC emitter cannot trigger spatial explosion");
    Post(engine,801,odyssey::kEvGrenadeFragDetonate,3900,1,2.0f,0.0f);
    Frame(engine.Sample(3920),{},"explicit attachedToPlayer=0 NPC emitter cannot trigger spatial frag grenade");
    Post(engine,801,odyssey::kEvGrenadeEmpDetonate,3950,1,2.0f,0.0f);
    Frame(engine.Sample(3970),{},"explicit attachedToPlayer=0 NPC emitter cannot trigger spatial EMP grenade");

    // Docked-in-ship quiet guard: Fleet Carrier / Outpost / Station bay suppresses exterior spatial cues!
    State(engine,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,4500);
    State(engine,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBayOutpost,4500);
    Post(engine,800,776914815,4600,1,10.0f,0.0f);
    Frame(engine.Sample(4620),{},"docked inside carrier/outpost bay suppresses exterior spatial explosion");
    Post(engine,800,2943508331,4700,1,500.0f,0.0f);
    Frame(engine.Sample(4720),{},"docked inside bay suppresses distant Titan shockwave");
    // Leaving bay restores space explosions; dock_status=docked on player ship also guards!
    State(engine,odyssey::kStPlayerLocation,odyssey::kStOutsideStation,5000);
    Registered(engine,802);
    Parameter(engine,802,1497268741,1,5000);
    Switch(engine,802,odyssey::kSwDockStatus,odyssey::kSwDocked,5000);
    Post(engine,800,776914815,5100,1,10.0f,0.0f);
    Frame(engine.Sample(5120),{},"player ship dock_status=docked suppresses exterior spatial explosion");
    Switch(engine,802,odyssey::kSwDockStatus,odyssey::kSwUndocked,5500);
    Post(engine,800,776914815,5600,1,10.0f,0.0f);
    Check(HapticNonzero(engine.Sample(5620)), "undocking restores exterior spatial explosion haptics");

    // Strictly excluded native Motion195 explosion & Thargoid Interceptor events MUST stay silent!
    for (std::uint32_t excluded : {1124285812u, 264585204u, 1530964248u, 604001568u}) {
      Post(engine,800,excluded,7000,1,0.0f,0.0f);
      Frame(engine.Sample(7020),{},"native Motion195 explosion/interceptor event is strictly excluded from proxy duplication");
    }
  }

  // --- All 5 On-Foot Tools & E-Breach ---
  {
    OnFootHaptics engine; Local(engine,7); engine.SetActive(true);
    // Arc Cutter: Idle vs cutting contact
    Switch(engine,7,2867262041,1874288895,1000);  // Idle
    Post(engine,7,1635639225,1000);
    Frame(engine.Sample(1050),{.05f,.13f,0,.15f},"Arc Cutter idle plasma beam sizzle");
    Switch(engine,7,2867262041,999999,1100);      // Cutting contact (!= Idle)
    Check(engine.Sample(1110).right >= 0.20f && engine.Sample(1110).low == 0.14f, "Arc Cutter cutting contact intensifies beam");
    Post(engine,7,4025087524,1200); Frame(engine.Sample(1300),{},"Arc Cutter stop ends beam");
    // Energy Link progress ramp & complete
    Post(engine,7,1757545388,2000); Parameter(engine,7,256174814,1.0f,2050);
    Frame(engine.Sample(2050),{.18f,.22f,0,.22f},"Energy Link rises to full progress");
    Switch(engine,7,2244323877,2631133988,2100);  // complete
    Frame(engine.Sample(2100),{.10f,.20f,0,.24f},"Energy Link completion chime pulse");
    // Genetic Sampler bio-pulse & ring fail double-tap
    Post(engine,7,3321269799,3000); Frame(engine.Sample(3025),{.22f,.14f,0,.24f},"Genetic Sampler bio-pulse");
    Post(engine,7,1823589538,3500);
    Check(HapticNonzero(engine.Sample(3510)) && HapticNonzero(engine.Sample(3595)), "Genetic Sampler ring fail plays double-tap");
    // E-Breach detached port proximity gate (< 5 m vs > 5 m) & progress acceleration
    Registered(engine,901);
    Post(engine,901,4269076513,4000,1,8.0f,0.0f); Frame(engine.Sample(4010),{},"distant E-Breach port > 5 m stays silent");
    Post(engine,901,4269076513,4100,1,2.0f,0.0f); Frame(engine.Sample(4110),{.06f,.12f,0,0},"nearby E-Breach port ticks crisply at 4 Hz");
    Parameter(engine,901,odyssey::kRtpcEbreachProgress,1.0f,4120);
    Frame(engine.Sample(4120),{.10f,.18f,0,0},"E-Breach intensifies as progress approaches completion");
    // Unrelated distant/failed E-Breach stop from another emitter must not cancel the player's port
    Registered(engine,902);
    Post(engine,902,4269076518,4130,0,1.0f,0.0f);
    Post(engine,902,4269076518,4135,1,25.0f,0.0f);
    Check(HapticNonzero(engine.Sample(4140)),"failed or distant unrelated E-Breach stop never cuts off active player breach");
    Post(engine,901,4269076518,4200,1,2.0f,0.0f); Frame(engine.Sample(4210),{},"E-Breach stop silences loop");
  }

  // --- Combat hits, Shield Active vs Hull, Whizzby, Vitals/Death State, Turbolift ---
  {
    OnFootHaptics engine; Local(engine,7); engine.SetActive(true);
    Switch(engine,7,3320563394,1660748712,1000);  // ShieldActive
    Post(engine,7,2322902225,1000); Frame(engine.Sample(1000),{.22f,.46f,.14f,.14f},"shielded hit plays crisp barrier crackle");
    Switch(engine,7,3320563394,1143734593,1300);  // ShieldInactive
    Post(engine,7,2322902225,1300); Frame(engine.Sample(1310),{.52f,.36f,.16f,.16f},"unshielded suit hit plays heavy body impact");
    Post(engine,7,4212463416,1600); Frame(engine.Sample(1620),{.74f,.66f,.32f,.32f},"shield break delivers shattering burst");
    // Low health heartbeat & OnFootDeath clears active loops + plays collapse thud
    Parameter(engine,7,1170945824,0.15f,2500);
    Check(HapticNonzero(engine.Sample(2520)), "low health starts lub-dub heartbeat");
    State(engine,1141615480,779278001,2600);  // OnFootDeath = Death
    Frame(engine.Sample(2620),{.85f,.50f,0,0},"OnFootDeath plays collapse thud and clears loops");
    Frame(engine.Sample(3000),{},"after death collapse all loops remain cleared");
    // Turbolift gated by SocialSpace/Hangar + distance <= 4.5 m (1615066377 cabin travel only;
    // door speaker 667112334 never starts a false buzz; arrival chime 601471944 on sibling emitter stops cleanly).
    Registered(engine,950); Registered(engine,951);
    State(engine,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBayOutpost,3900);
    State(engine,1686696083,3151861272,4000);  // OutsidePlanet
    Post(engine,950,odyssey::kEvTurboliftTravelStart,4000,1,1.0f,0.0f); Frame(engine.Sample(4250),{},"turbolift rejected OutsidePlanet");
    State(engine,1686696083,3684812586,4300);  // SocialSpace
    Post(engine,950,667112334,4300,1,1.0f,0.0f); Frame(engine.Sample(4550),{},"turbolift door-open speaker never starts cabin hum");
    Post(engine,950,odyssey::kEvTurboliftTravelStart,4600,1,1.0f,0.0f); Frame(engine.Sample(4850),{.11f,.05f,0,0},"turbolift cabin travel active inside SocialSpace <= 4.5 m");
    // Distant unrelated elevator arrival chime (> 8 m) or failed post must not cancel player's turbolift
    Registered(engine,952);
    Post(engine,952,odyssey::kEvTurboliftArrivalChime,4860,1,25.0f,0.0f);
    Post(engine,952,odyssey::kEvTurboliftArrivalChime,4865,0,1.0f,0.0f);
    Frame(engine.Sample(4880),{.11f,.05f,0,0},"distant/failed turbolift stop never cancels player's active cabin ride");
    Post(engine,951,odyssey::kEvTurboliftArrivalChime,4900,1,1.0f,0.0f); Frame(engine.Sample(5200),{},"turbolift stops across sibling emitter after 280 ms decel");
  }

  // --- Caustic Hull Burn (including cross-emitter Cockpit_Quad Switch), Titan Mega-Shockwave & Escape Pod ---
  {
    OnFootHaptics engine; Registered(engine,200); Parameter(engine,200,1497268741,1,1000); engine.SetActive(true);
    // Caustic hull burn started on Cockpit_PlayerDamageData, modulated & stopped from Cockpit_Quad
    Registered(engine,205);
    Post(engine,200,11262528,3000); Parameter(engine,205,885305548,100.0f,3000);
    Check(HapticNonzero(engine.Sample(3080)), "Caustic hull burn pulses cockpit corrosion with 0..100 RTPC on Cockpit_Quad");
    Switch(engine,205,odyssey::kSwCausticCockpit,odyssey::kSwCausticNoDamage,3150);
    Frame(engine.Sample(3300),{},"CausticDamage_Cockpit=NoDamage stops burn across emitters");
    Post(engine,200,11262528,3400);
    Post(engine,200,11262535,3500); Frame(engine.Sample(3650),{},"Caustic burn stops on GaugePulse_CausticDamage_e");
    // Titan Mega-Shockwave proximity
    Registered(engine,201);
    Post(engine,201,2943508331,4000,1,5000.0f,0.0f);
    Check(engine.Sample(4100).low > 0.55f, "Titan Mega-Shockwave scales over space radius");
    // Escape Pod (dedicated local sequence emitter without attached/inside)
    Registered(engine,206);
    Post(engine,206,2464460068,5000); Frame(engine.Sample(5025),{.68f,.50f,.18f,.18f},"Escape Pod launch jolt");
    Frame(engine.Sample(5500),{.22f,.14f,0,0},"Escape Pod sustain rumble");
    Post(engine,206,2464460067,5600); Frame(engine.Sample(5750),{},"Escape Pod stop clears rumble");
  }

  // --- Audit Fixes: FP-only/HUD (inside=1 without attached), Global RTPCs, RTPC Scaling, Shield/Vitals Separation ---
  {
    OnFootHaptics engine; engine.SetActive(true);
    constexpr std::uint64_t kGlobal = std::numeric_limits<std::uint64_t>::max();
    // 1P Foley & HUD_Vitals emitters receive PlayerInsideAndEmitterAttached=1 WITHOUT AttachedToPlayer
    Registered(engine,601); Parameter(engine,601,103566125,1,100);
    Post(engine,601,1568017014,200);  // FOL_HUM_FP_Reload_AssaultRifle without attached or First
    Frame(engine.Sample(215),{.06f,.16f,.18f,0},"1P reload works on inside=1 emitter without AttachedToPlayer");
    Post(engine,601,1585479988,400);  // FOL_HUM_FP_Draw_Pistol_L
    Frame(engine.Sample(415),{.06f,.12f,0,.08f},"1P pistol draw works on inside=1 emitter");
    // Explicit attached=0 still blocks 1P/HUD emitters!
    Registered(engine,602); Parameter(engine,602,1497268741,0,100); Parameter(engine,602,103566125,1,100);
    Post(engine,602,1568017014,500); Frame(engine.Sample(510),{},"explicit attached=0 still blocks FP/HUD emitter");
    // Health_Level Switch Low/OK & Humanoid_IsBleedingOut RTPC survive RTPC ticks on HUD_Vitals
    Switch(engine,601,odyssey::kSwHealthLevel,odyssey::kSwHealthLow,600);
    Parameter(engine,601,odyssey::kRtpcOxygenRemaining,80.0f,610);  // must NOT wipe loop on inside-only emitter!
    Check(HapticNonzero(engine.Sample(620)), "Health_Level Switch=Low starts heartbeat on inside-only HUD_Vitals");
    Switch(engine,601,odyssey::kSwHealthLevel,odyssey::kSwHealthOk,700);
    Frame(engine.Sample(720),{},"Health_Level Switch=OK clears heartbeat cleanly");
    Parameter(engine,601,odyssey::kSwBleedingOut,1.0f,800);
    Check(HapticNonzero(engine.Sample(820)), "Humanoid_IsBleedingOut RTPC=1 starts heartbeat");
    Parameter(engine,601,odyssey::kSwBleedingOut,0.0f,900);
    Frame(engine.Sample(920),{},"Humanoid_IsBleedingOut RTPC=0 stops heartbeat");
    // Oxygen_Recharging_b/e stay silent (no continuous refill hum) and clear low-O2 heartbeat
    Post(engine,601,odyssey::kEvOxygenLowStart,950);
    Check(HapticNonzero(engine.Sample(960)), "Oxygen_Low_start triggers low-O2 warning/heartbeat");
    Post(engine,601,odyssey::kEvOxygenRechargingStart,1000);
    Frame(engine.Sample(1160),{},"Oxygen_Recharging_b produces no continuous refill rumble and stops low-O2 heartbeat");
    Post(engine,601,odyssey::kEvOxygenRechargingStop,1180);
    Frame(engine.Sample(1190),{},"Oxygen_Recharging_e stays silent");
    Post(engine,601,odyssey::kEvAlertHealthLowStart,1200);
    Check(HapticNonzero(engine.Sample(1220)), "Alert_HealthLowShieldsOffline_b starts heartbeat");
    Post(engine,601,odyssey::kEvAlertHealthLowStop,1300);
    Frame(engine.Sample(1320),{},"Alert_HealthLowShieldsOffline_e stops heartbeat");
    // HUD popup banners (Objective Complete, First Footfall, Bounty Incurred) stay silent
    Post(engine,601,odyssey::kEvObjectiveComplete,1350);
    Frame(engine.Sample(1380),{},"Alert_ObjectiveComplete HUD popup stays silent");
    Post(engine,601,odyssey::kEvFirstFootfall,1400);
    Frame(engine.Sample(1430),{},"ui_firstFootFallIdent HUD popup stays silent");
    Post(engine,601,odyssey::kEvBountyIncurred,1450);
    Frame(engine.Sample(1480),{},"bounty_incured HUD popup stays silent");
    // Differentiated Visor Down vs Up & Pressurized vs Depressurized
    Post(engine,601,odyssey::kEvVisorDown,1500); const auto vdown = engine.Sample(1510);
    Post(engine,601,odyssey::kEvVisorUp,1700); const auto vup = engine.Sample(1710);
    Check(vdown.left > 0 && vup.left == 0 && vdown.high > vup.high, "VisorDown feels firmer than VisorUp");
    Post(engine,601,odyssey::kEvEnvPressurized,2000); const auto press = engine.Sample(2300);
    Post(engine,601,odyssey::kEvEnvDepressurized,3500); const auto dep = engine.Sample(3580);
    Check(press.low > press.high && dep.high > dep.low, "Airlock Pressurized (low fill) vs Depressurized (high vent) feel distinct");

    // Global RTPCs (UINT64_MAX) & detached GUI emitters (Lockon, shield_Status, HitNotify_i vs HitNotify_s)
    Registered(engine,610);  // detached humanoid_lockon emitter (neither attached nor inside)
    Parameter(engine,kGlobal,odyssey::kRtpcLockonProp,1.0f,4500);
    Post(engine,610,odyssey::kEvLockonStart,4500);
    Frame(engine.Sample(4520),{.04f,.09f,.10f,0},"detached GUI lock-on works with global humanoid_lockon_prop");
    Post(engine,610,odyssey::kEvLockonAcquire,4600);
    Frame(engine.Sample(4610),{.08f,.16f,.24f,0},"lock-on acquire stops loop and snaps left trigger");
    // Global Glitch_Mosaic_AGZ_Global (UINT64_MAX)
    Parameter(engine,kGlobal,odyssey::kRtpcAgzGlitch,1.0f,5000);
    Frame(engine.Sample(5010),{.16f,.30f,.10f,.10f},"global AGZ glitch RTPC triggers crackle pulse");
    // shield_Status Timeout/pre_reformed are inactive; Reformed is active; HitNotify_i never corrupts player shield!
    Registered(engine,611); Parameter(engine,611,103566125,1,5400);  // HitNotify_i emitter
    Registered(engine,612); Parameter(engine,612,103566125,1,5400);  // HitNotify_s emitter
    Switch(engine,601,odyssey::kSwShieldStatus,odyssey::kSwShieldTimeout,5500);
    Post(engine,612,odyssey::kEvHitNotifySelf,5500);
    Frame(engine.Sample(5515),{.52f,.36f,.16f,.16f},"shield_Status=Timeout counts as unshielded self-hit");
    Switch(engine,601,odyssey::kSwShieldStatus,odyssey::kSwShieldReformed,5800);
    Switch(engine,611,odyssey::kSwShieldActiveGroup,odyssey::kSwShieldInactive,5810);  // enemy unshielded
    Post(engine,611,odyssey::kEvHitConfirmOutgoing,5810);
    Frame(engine.Sample(5820),{.08f,.10f,0,.16f},"outgoing unshielded enemy hit has meaty low+high+trigger confirm");
    Switch(engine,611,odyssey::kSwShieldActiveGroup,odyssey::kSwShieldActive,5900);    // enemy shielded
    Post(engine,611,odyssey::kEvHitConfirmOutgoing,5900);
    Frame(engine.Sample(5910),{0,.10f,0,.14f},"outgoing shielded enemy hit has crisp barrier spark");
    Post(engine,612,odyssey::kEvHitNotifySelf,6000);
    Frame(engine.Sample(6000),{.22f,.46f,.14f,.14f},"player shield_Status=Reformed survives enemy HitNotify_i switches");
    // Removed 2486334748 (KIN_BulletImpact_Shield_s world event) must stay silent
    Post(engine,612,2486334748u,6300);
    Frame(engine.Sample(6300),{},"world KIN_BulletImpact_Shield_s no longer causes false self-hit vibration");

    // RTPC bank-scale normalization: PowerLink 0..100, FieldSampler 120..480, footplant_velocity, CompAnalyser pre-inside
    Registered(engine,620); Parameter(engine,620,1497268741,1,6600);
    Switch(engine,620,1979902012,998496889,6600);  // First (before inside=1 arrives!)
    Post(engine,620,odyssey::kEvPowerLinkStart1,6600);
    Parameter(engine,620,odyssey::kRtpcPowerLinkProgress,50.0f,6610);
    Frame(engine.Sample(6620),{.125f,.155f,0,.16f},"PowerLink normalizes 0..100 bank scale (50 -> 0.5)");
    Post(engine,620,odyssey::kEvPowerLinkStop1,6650);
    Post(engine,620,odyssey::kEvAnalyserStart1,6800);
    Frame(engine.Sample(6810),{},"CompAnalyser trigger pull with no valid target stays silent");
    Parameter(engine,620,odyssey::kRtpcCompAnalyserScan,0.0f,6815);
    Frame(engine.Sample(6820),{},"CompAnalyser zero scan progress while trigger held stays silent");
    // Acquiring a valid target flips CompactAnalyserAnalysisInProgress=1 and starts AnalyserScan (even before inside=1)
    Parameter(engine,620,odyssey::kRtpcCompAnalyserAnalysisInProgress,1.0f,6825);
    Check(HapticNonzero(engine.Sample(6830)), "CompAnalyser starts cleanly on attached+First once AnalysisInProgress=1");
    Parameter(engine,620,odyssey::kRtpcCompAnalyserScan,0.75f,6835);
    const auto mid_scan = engine.Sample(6840);
    Check(mid_scan.right > 0.20f, "CompAnalyser scan progress scales scan vibration amplitude");
    // Losing target or completing scan while trigger is still held stops loop immediately
    Parameter(engine,620,odyssey::kRtpcCompAnalyserAnalysisInProgress,0.0f,6845);
    Frame(engine.Sample(6846),{},"CompAnalyser stops immediately when AnalysisInProgress returns to 0");
    // Clone/Steal mode activates via CompactAnalyserStealInProgress=1 and stops on cross-emitter AuthLevel
    Parameter(engine,620,odyssey::kRtpcCompAnalyserStealInProgress,1.0f,6848);
    Check(HapticNonzero(engine.Sample(6849)), "CompAnalyser clone/steal mode starts on StealInProgress=1");
    Post(engine,601,odyssey::kEvAuthLevel1,6850);  // cross-emitter HUD_Notification stops AnalyserScan
    Frame(engine.Sample(7000),{},"AuthLevel on HUD_Notification stops AnalyserScan loop across emitters");
    Post(engine,620,odyssey::kEvAnalyserStop1,7010);
    // Subsequent empty-target trigger pull after AuthLevel stays silent
    Post(engine,620,odyssey::kEvAnalyserStart1,7020);
    Frame(engine.Sample(7030),{},"CompAnalyser stays silent on next empty-target trigger pull after completion");
    Post(engine,620,odyssey::kEvAnalyserStop1,7040);
    // NPC analyser InProgress=1 (attached=0) must stay silent
    Registered(engine,621); Parameter(engine,621,1497268741,0,7050); Parameter(engine,621,103566125,0,7050);
    Parameter(engine,621,odyssey::kRtpcCompAnalyserAnalysisInProgress,1.0f,7055);
    Frame(engine.Sample(7060),{},"NPC CompAnalyser AnalysisInProgress=1 stays silent");
    Parameter(engine,620,103566125,1,7100);
    Parameter(engine,620,odyssey::kRtpcFootplantVelocity,1.0f,7100);
    Post(engine,620,3753075143,7100); const auto soft_land = engine.Sample(7100);
    Parameter(engine,620,odyssey::kRtpcFootplantVelocity,8.0f,7400);
    Post(engine,620,3753075143,7400); const auto heavy_land = engine.Sample(7400);
    Check(heavy_land.low > soft_land.low * 1.4f, "footplant_velocity naturally scales soft vs heavy landing impact");
    // Jump takeoff is now tactile (previously sub-stiction 0.08/0.12)
    Post(engine,620,520481603u,7800);
    Frame(engine.Sample(7815),{.18f,.22f,0,0},"FOL_HUM_Jump_L delivers crisp takeoff push-off with 20 ms plateau");
  }

  // --- New Zero-Native-Motion Space Coverage: DSS, FSS, Fuel Scoop, Neutron Supercharge, Codex, Limpet, Interdiction ---
  {
    OnFootHaptics engine; engine.SetActive(true);
    constexpr std::uint64_t kGlobal = std::numeric_limits<std::uint64_t>::max();
    Registered(engine,700);
    // DSS
    Post(engine,700,odyssey::kEvSaaFireProbe,1000);
    Frame(engine.Sample(1015),{.14f,.24f,0,.30f},"DSS SAA_FireProbe delivers crisp right-trigger launch");
    Post(engine,700,odyssey::kEvSaaRingScanImpact,1300);
    Frame(engine.Sample(1340),{.22f,.18f,.10f,.10f},"DSS SAA_RingScanImpact pulses planetary ring sweep");
    Post(engine,700,odyssey::kEvSaaReload,1700);
    Frame(engine.Sample(1710),{.05f,.12f,.14f,0},"DSS SAA_Reload clicks left trigger");
    Post(engine,700,odyssey::kEvDssComplete,2000);
    Check(HapticNonzero(engine.Sample(2020)) && HapticNonzero(engine.Sample(2190)), "DetailedSurfaceScanComplete plays rising double swell");
    // FSS
    Post(engine,700,odyssey::kEvFssZoomInFull,2600);
    Frame(engine.Sample(2620),{.14f,.18f,.08f,.08f},"FSS SystemScan_ZoomIn_Full delivers lens lock thump");
    Post(engine,700,odyssey::kEvFssTunedReticule,2900);
    Frame(engine.Sample(2910),{0,.12f,.06f,.06f},"FSS tuned reticule plays crisp harmonic notch");
    // Fuel Scooping modulated by scooping_rate & stopped on fuel_tank_full
    Post(engine,700,odyssey::kEvFuelScoopStart,3200);
    Check(HapticNonzero(engine.Sample(3250)), "fuel_scoop_start swells warm corona entry");
    Parameter(engine,kGlobal,odyssey::kRtpcScoopingRate,0.1f,3500);
    Post(engine,700,odyssey::kEvFuelReplenishStart,3500);
    const auto scoop_low = engine.Sample(3550);
    Parameter(engine,kGlobal,odyssey::kRtpcScoopingRate,1.0f,3600);
    const auto scoop_high = engine.Sample(3650);
    Check(scoop_high.low > scoop_low.low * 1.5f, "FuelScoop hum scales smoothly with global scooping_rate");
    Post(engine,700,odyssey::kEvFuelTankFull,3800);
    Frame(engine.Sample(3810),{.12f,.18f,.08f,.08f},"fuel_tank_full plays confirmation chime and stops FuelScoop");
    Frame(engine.Sample(3960),{},"FuelScoop loop fades out cleanly after tank full");
    // Neutron FSD Supercharge cancelled on Hyperdrive Jump
    Post(engine,700,odyssey::kEvFsdSuperchargeStart,4200);
    Check(engine.Sample(4250).high > 0.18f && engine.Sample(4250).left == 0.08f, "FSD supercharge delivers jet-cone buffet");
    Post(engine,700,odyssey::kEvHyperdriveJump,4400);
    Frame(engine.Sample(4560),{},"Hyperdrive jump cleanly stops FSD supercharge loop");
    // Composition Scanner (CodexScanner)
    Post(engine,700,odyssey::kEvCodexScanStart,5000);
    Parameter(engine,700,odyssey::kRtpcCodexScanProgress,1.0f,5020);
    Frame(engine.Sample(5030),{.13f,.24f,0,.20f},"CodexScanner rises with CodexScanner_ProgressProp");
    Post(engine,700,odyssey::kEvCodexScanSuccess,5200);
    Frame(engine.Sample(5210),{.12f,.20f,.10f,.10f},"CodexScanner_ScanSuccessful confirms scan and stops loop");
    // Limpet Launch spatial proximity & docked quiet guard
    Registered(engine,701);
    Post(engine,701,2595013081u,6000,1,200.0f,0.0f);
    Frame(engine.Sample(6020),{},"distant NPC LaunchLimpet > 160 m stays silent");
    Post(engine,701,2595013081u,6200,1,30.0f,0.0f);
    Check(engine.Sample(6220).low > 0.20f, "local ship LaunchLimpet delivers ventral bay thump");
    // Interdiction Capture / Success & docked suppression
    Post(engine,700,odyssey::kEvFuelReplenishStart,6600);
    Post(engine,700,odyssey::kEvInterdictionCapture,6700);
    Frame(engine.Sample(6730),{.70f,.56f,.26f,.26f},"Interdiction_Capture delivers heavy tether snap and clears FuelScoop");
    Frame(engine.Sample(7200),{},"FuelScoop remains cleared after interdiction capture");
    Post(engine,700,odyssey::kEvInterdictionSuccess,7500);
    Frame(engine.Sample(7520),{.32f,.28f,.14f,.14f},"Interdiction_Success delivers crisp evasion snap");
    // Docked-in-ship suppresses DSS/FSS/FuelScoop/Limpet/Bounty
    State(engine,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,8000);
    State(engine,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBay,8000);
    Post(engine,700,odyssey::kEvSaaFireProbe,8100);
    Post(engine,700,odyssey::kEvFuelReplenishStart,8100);
    Post(engine,701,2595013081u,8100,1,20.0f,0.0f);
    Frame(engine.Sample(8120),{},"docked-in-ship guard suppresses space utility & exploration cues");
  }

  // --- Incoming Cargo Manifest Scan & Manifest Scan Neutraliser (Law & Disorder 4.5.0.0 / 337337) ---
  {
    OnFootHaptics engine; engine.SetActive(true);
    OnFootCategoryScales enabled{};
    enabled.manifest_scanner = 1.0f;
    engine.SetScales(enabled);
    Registered(engine,710);
    Registered(engine,711); Parameter(engine,711,1497268741,0,100);  // explicitly non-player
    // 1. Start loop + progress scaling via scan_progress (4228846508)
    Post(engine,710,odyssey::kEvManifestScanLoop,1000);
    Frame(engine.Sample(1020),{.06f,.10f,.04f,.04f},"Manifest_ScanLoop starts baseline incoming scan sweep");
    Parameter(engine,710,odyssey::kRtpcManifestScanProgress,1.0f,1100);
    Frame(engine.Sample(1180),{.18f,.26f,.12f,.12f},"Manifest_ScanLoop intensifies with scan_progress");
    // 2. Out-of-range transitions to standby pulse, then resumes on Stop
    Post(engine,710,odyssey::kEvManifestScanOutOfRangeStart,1300);
    Frame(engine.Sample(1310),{.06f,.14f,0,0},"Manifest_ScanOutOfRange_Start plays alert tick");
    Frame(engine.Sample(1420),{.04f,.09f,0,0},"ManifestScan drops to slow standby pulse while out of range");
    Frame(engine.Sample(1550),{},"ManifestScan standby pulse has clean silent gap");
    Post(engine,710,odyssey::kEvManifestScanOutOfRangeStop,1600);
    Frame(engine.Sample(1720),{.18f,.26f,.12f,.12f},"Manifest_ScanOutOfRange_Stop restores active progress sweep");
    // 3. Manifest_JamSuccess stops loop and plays spoof confirmation double-tap
    Post(engine,710,odyssey::kEvManifestJamSuccess,1900);
    Frame(engine.Sample(1910),{.16f,.34f,.14f,.14f},"Manifest_JamSuccess plays crisp EM spoof first tap");
    Frame(engine.Sample(2030),{.14f,.24f,.10f,.10f},"Manifest_JamSuccess plays confirmation second tap");
    Frame(engine.Sample(2200),{},"Manifest_JamSuccess cleanly stops ManifestScan loop");
    // 4. Manifest_ScanComplete stops loop and plays exposure warning double-tap
    Post(engine,710,odyssey::kEvManifestScanLoop,3000);
    Post(engine,710,odyssey::kEvManifestScanComplete,3200);
    Frame(engine.Sample(3210),{.22f,.28f,.12f,.12f},"Manifest_ScanComplete plays exposure warning first tap");
    Frame(engine.Sample(3340),{.26f,.32f,.14f,.14f},"Manifest_ScanComplete plays heavier warning second tap");
    Frame(engine.Sample(3500),{},"Manifest_ScanComplete stops ManifestScan loop");
    // 5. Manifest_ScanEvaded stops loop and plays descending relief pulse
    Post(engine,710,odyssey::kEvManifestScanLoop,4000);
    Post(engine,710,odyssey::kEvManifestScanEvaded,4200);
    Frame(engine.Sample(4210),{.10f,.14f,.04f,.04f},"Manifest_ScanEvaded plays relief pulse");
    Frame(engine.Sample(4400),{},"Manifest_ScanEvaded cleanly ends ManifestScan loop");
    // 6. Watchdog renewal by scan_progress (including 0.0 during out-of-range stall) + terminal stop guard
    Post(engine,710,odyssey::kEvManifestScanLoop,5000);
    Post(engine,710,odyssey::kEvManifestScanOutOfRangeStart,5200);
    Parameter(engine,710,odyssey::kRtpcManifestScanProgress,0.0f,20000);
    Parameter(engine,std::numeric_limits<std::uint64_t>::max(),odyssey::kRtpcManifestScanProgress,0.0f,36000);
    // Past initial 30 s deadline (5000 + 30000 = 35000): loop must still be alive and resume cleanly!
    Post(engine,710,odyssey::kEvManifestScanOutOfRangeStop,37000);
    Parameter(engine,710,odyssey::kRtpcManifestScanProgress,0.5f,37100);
    Check(HapticNonzero(engine.Sample(37160)),
          "zero scan_progress updates renew 30 s ManifestScan watchdog during out-of-range stall and resume cleanly");
    Post(engine,710,odyssey::kEvManifestScanEvaded,38000);
    Frame(engine.Sample(38200),{},"Manifest_ScanEvaded stops resumed ManifestScan loop");
    // Terminal stop stays stopped: subsequent scan_progress=0 and OutOfRangeStop never revive a stopped loop.
    Parameter(engine,710,odyssey::kRtpcManifestScanProgress,0.0f,38300);
    Parameter(engine,std::numeric_limits<std::uint64_t>::max(),odyssey::kRtpcManifestScanProgress,0.0f,38350);
    Frame(engine.Sample(38400),{},"zero scan_progress never revives a terminated ManifestScan loop");
    Post(engine,710,odyssey::kEvManifestScanLoop,39000);
    Post(engine,710,odyssey::kEvHyperdriveJump,40100);
    Frame(engine.Sample(40250),{},"Hyperdrive jump clears active ManifestScan loop");
    // 7. Explicitly non-player and docked-in-ship guards
    Post(engine,711,odyssey::kEvManifestScanLoop,41000);
    Frame(engine.Sample(41020),{},"explicitly non-player emitter cannot trigger ManifestScan");
    State(engine,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,42000);
    State(engine,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBay,42000);
    Post(engine,710,odyssey::kEvManifestScanLoop,42100);
    Frame(engine.Sample(42120),{},"docked-in-ship guard suppresses ManifestScan");
    // 8. Independent [Space] ManifestScanner category scale
    State(engine,odyssey::kStPlayerLocation,odyssey::kStOutsideStation,43000);
    engine.SetScales({});
    Post(engine,710,odyssey::kEvManifestScanLoop,43100);
    Frame(engine.Sample(43120),{},"ManifestScan haptics are muted by default");
  }

  // --- SRV Shields (BreakShield_srv native exclusion + Reform/TurnOff) & Limpets + Ship-Size Hull Scaling ---
  {
    OnFootHaptics engine; engine.SetActive(true);
    constexpr std::uint64_t kGlobal = std::numeric_limits<std::uint64_t>::max();

    // 1. SRV Shields: BreakShield_srv (2559411847) MUST be excluded (already has restored native Motion195)
    Registered(engine,800); Parameter(engine,800,103566125,1,100);  // inside=1 (matches live Scorpion SRV trace; no attached needed)
    Registered(engine,802); Parameter(engine,802,1497268741,1,100); Parameter(engine,802,103566125,1,100);
    const auto rej_before_srv_break = engine.Stats().rejected;
    Post(engine,802,2559411847u,120);
    Check(engine.Stats().rejected == rej_before_srv_break + 1 && !HapticNonzero(engine.Sample(130)),
          "BreakShield_srv is explicitly rejected to never duplicate native SRV Motion195");
    // ReformShield_srv & TurnOffShield_srv fire cleanly on local SRV emitter (inside=1)
    Post(engine,800,odyssey::kEvSrvShieldReform,200);
    Frame(engine.Sample(225),{.14f,.22f,.08f,.08f},"ReformShield_srv delivers rising SRV shield restore swell");
    Post(engine,800,odyssey::kEvSrvShieldTurnOff,500);
    Frame(engine.Sample(510),{.18f,.10f,.06f,.06f},"TurnOffShield_srv delivers SRV shield power-down thump");
    // Explicit other-CMDR SRV (attached=0) MUST be rejected
    Registered(engine,801); Parameter(engine,801,103566125,1,700); Parameter(engine,801,1497268741,0,700);
    Post(engine,801,odyssey::kEvSrvShieldReform,720);
    Post(engine,801,odyssey::kEvSrvShieldTurnOff,740);
    Frame(engine.Sample(750),{},"other-CMDR SRV (attached=0) cannot trigger SRV shield cues");

    // 2. Collector Limpet delivery (ShipAudio: local player ship only) + hull-size scaling
    Registered(engine,810); Parameter(engine,810,1497268741,1,1000); Parameter(engine,810,103566125,1,1000);
    Registered(engine,811); Parameter(engine,811,1497268741,0,1000);  // NPC ship
    Post(engine,811,odyssey::kEvLimpetDeliverCanister,1020);
    Post(engine,811,odyssey::kEvLimpetDeliverChunk,1030);
    Frame(engine.Sample(1040),{},"NPC ship collector limpet deliveries (attached=0) stay silent");

    Parameter(engine,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,14.0f,1200);  // Small ship
    Post(engine,810,odyssey::kEvLimpetDeliverCanister,1210);
    const auto deliver_small = engine.Sample(1220);
    Parameter(engine,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,96.0f,1500);  // Large ship
    Post(engine,810,odyssey::kEvLimpetDeliverCanister,1510);
    const auto deliver_large = engine.Sample(1520);
    Check(deliver_small.low > deliver_large.low * 1.35f && deliver_large.low > 0.14f,
          "DeliverCanister scales down cleanly from Small ship to Large ship");
    Post(engine,810,odyssey::kEvLimpetDeliverChunk,1800);
    Check(engine.Sample(1810).low > 0.12f && engine.Sample(1810).low < deliver_large.low,
          "DeliverChunk plays crisp slightly lighter mineral hopper thump");

    // LaunchLimpet also scales gently by ship size
    Registered(engine,812);
    Parameter(engine,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,14.0f,2100);
    Post(engine,812,2595013081u,2110,1,30.0f,0.0f);
    const auto launch_small = engine.Sample(2130);
    Parameter(engine,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,96.0f,2400);
    Post(engine,812,2595013081u,2410,1,30.0f,0.0f);
    const auto launch_large = engine.Sample(2430);
    Check(launch_small.low > launch_large.low * 1.25f && launch_large.low > 0.10f,
          "LaunchLimpet scales gently with spaceship_size_self");
    Parameter(engine,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,0.0f,2600);  // reset to unobserved 1.0x

    // 3. Self-scoped (_s) limpet attachments: Repair/Decon/Fuel/Research/Recon + multi-limpet overlap + Progress_DroneTask
    Registered(engine,820); Registered(engine,821);
    Post(engine,820,odyssey::kEvLimpetAttachRepairStart,3000);
    Check(engine.Sample(3010).high > 0.25f, "Repair limpet _s_b fires metallic latch clank");
    const auto repair_low_prog = engine.Sample(3200);
    Parameter(engine,820,odyssey::kRtpcProgressDroneTask,100.0f,3250);
    const auto repair_high_prog = engine.Sample(3320);
    Check(repair_high_prog.high > repair_low_prog.high * 1.2f,
          "Progress_DroneTask ramps active Repair limpet hum");
    // Second friendly limpet (FuelTransfer) overlaps cleanly on separate drone emitter 821
    Post(engine,821,odyssey::kEvLimpetAttachFuelStart,3400);
    Post(engine,820,odyssey::kEvLimpetAttachRepairStop,3500);
    Check(HapticNonzero(engine.Sample(3620)), "stopping limpet #1 keeps overlapping limpet #2 alive");
    Post(engine,821,odyssey::kEvLimpetAttachFuelStop,3700);
    Frame(engine.Sample(3820),{},"stopping limpet #2 fades out cleanly");

    // Decontamination, Research, Recon _s_b/_e work & unregister cleans up mid-task
    Post(engine,820,odyssey::kEvLimpetAttachDeconStart,4000);
    Check(HapticNonzero(engine.Sample(4200)), "Decontamination limpet _s_b sustains scrubbing hum");
    Post(engine,820,odyssey::kEvLimpetAttachDeconStop,4300);
    Frame(engine.Sample(4420),{},"Decontamination _s_e stops cleanly");
    Post(engine,820,odyssey::kEvLimpetAttachResearchStart,4500);
    Check(HapticNonzero(engine.Sample(4700)), "Research limpet _s_b sustains sampling hum");
    Post(engine,820,odyssey::kEvLimpetAttachResearchStop,4750);
    Post(engine,820,odyssey::kEvLimpetAttachReconStart,4900);
    Check(HapticNonzero(engine.Sample(5100)), "Recon limpet _s_b sustains recon hum");
    Post(engine,820,odyssey::kEvLimpetAttachReconStop,5150);
    Frame(engine.Sample(5260),{},"Recon limpet _s_e stops cleanly");

    // 4. Hostile Hatch Breaker (_s) delivers unmistakable heavy clamp + urgent rhythmic drilling buzz
    Registered(engine,822);
    Post(engine,822,odyssey::kEvLimpetAttachHatchStart,5500);
    const auto hatch_impact = engine.Sample(5520);
    Check(hatch_impact.low > 0.34f && hatch_impact.high > 0.44f && hatch_impact.left > 0.20f,
          "Hostile HatchBreaker _s_b delivers unmistakable clamp impact");
    const auto hatch_drill_hi = engine.Sample(5760);
    const auto hatch_drill_lo = engine.Sample(5900);
    Check(hatch_drill_hi.high > hatch_drill_lo.high * 2.0f && hatch_drill_hi.high > 0.24f,
          "HatchBreaker sustains urgent rhythmic cargo-hatch drilling alarm");
    // Unregistering shot-down HatchBreaker immediately silences alarm
    engine.Accept({OnFootInputKind::Unregister,822,6000,0,0,0,1});
    Frame(engine.Sample(6010),{},"unregistering destroyed HatchBreaker stops alarm immediately");

    // 5. Prospector asteroid latch telemetry ping & deep-core Motherlode scanning loop
    Registered(engine,830);
    Post(engine,830,odyssey::kEvLimpetProspectorDataStart,6500,1,5000.0f,0.0f);
    Frame(engine.Sample(6510),{},"out-of-range (>4500 m) prospector telemetry stays silent");
    Post(engine,830,odyssey::kEvLimpetProspectorDataStart,6600,1,1200.0f,0.0f);
    Frame(engine.Sample(6610),{.08f,.16f,.06f,.06f},"Prospector asteroid latch plays crisp telemetry confirmation");
    Frame(engine.Sample(6720),{},"Prospector telemetry ping finishes cleanly without fatigue");
    Post(engine,830,odyssey::kEvLimpetMotherlodeScanStart,7000,1,800.0f,0.0f);
    const auto ml_start = engine.Sample(7020);
    Parameter(engine,830,odyssey::kRtpcProspectorMotherlodeProp,1.0f,7100);
    const auto ml_peak = engine.Sample(7240);
    Check(ml_peak.high > ml_start.high * 1.5f, "Prospector_Motherlode_Scanning_Prop ramps motherlode scan resonance");
    Post(engine,830,odyssey::kEvLimpetMotherlodeScanStop,7400);
    Frame(engine.Sample(7520),{},"MotherlodeScan _e stops cleanly");

    // 6. Hyperdrive jump cleans up active limpet loops; docked ship suppresses SRV/limpet cues
    Post(engine,820,odyssey::kEvLimpetAttachRepairStart,7800);
    Post(engine,830,odyssey::kEvLimpetMotherlodeScanStart,7800,1,400.0f,0.0f);
    Post(engine,810,odyssey::kEvHyperdriveJump,8000);
    Frame(engine.Sample(8120),{},"Hyperdrive jump clears active limpet & motherlode loops");

    State(engine,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,8500);
    State(engine,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBay,8500);
    Post(engine,800,odyssey::kEvSrvShieldReform,8600);
    Post(engine,810,odyssey::kEvLimpetDeliverCanister,8600);
    Post(engine,820,odyssey::kEvLimpetAttachRepairStart,8600);
    Post(engine,830,odyssey::kEvLimpetProspectorDataStart,8600,1,200.0f,0.0f);
    Frame(engine.Sample(8620),{},"docked-in-ship guard suppresses SRV shield and limpet cues");
  }
  // --- Incoming Player Ship Shield Impacts (ShipShield_s / _bs / _es / _multibeam) ---
  {
    OnFootHaptics sh; sh.SetActive(true);
    constexpr std::uint64_t kGlobal = ~std::uint64_t{0};
    Registered(sh,900); Registered(sh,901); Registered(sh,902);

    // 1. Self-scoped ShipShield_s_Impact fires on registered transient emitter (no AttachedToPlayer required)
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,100);
    const auto base_hit = sh.Sample(110);
    Check(base_hit.low > 0.30f && base_hit.high > 0.42f && base_hit.left > 0.20f && base_hit.right > 0.20f,
          "ShipShield_s_Impact delivers crisp 4-motor incoming shield hit");
    Frame(sh.Sample(230),{},"ShipShield_s_Impact finishes cleanly after 115 ms");

    // 2. Non-self (_i inflicted, _o NPC-vs-NPC) and native-covered Collision/Friction stay 100% silent
    for (std::uint32_t excluded : {2656944313u, 1482539131u, 3993646217u, 1490301642u,
                                   3615994571u, 2683449628u, 1043350251u, 1126730667u}) {
      Post(sh,900,excluded,300);
    }
    Frame(sh.Sample(310),{},"ShipShield _i/_o/Collision/Friction variants never trigger synthetic rumble");

    // 3. Explicitly non-player emitter (AttachedToPlayer=0) and docked ship are rejected
    Registered(sh,905);
    Parameter(sh,905,1497268741u,0.0f,350);
    Post(sh,905,odyssey::kEvShipShieldImpactSelf,360);
    Post(sh,905,odyssey::kEvShipShieldBeamStart,365);
    Frame(sh.Sample(370),{},"explicitly unattached emitter is rejected for ShipShield_s events");

    // 4. Sustained beam + multibeam overlap on independent transient emitters, per-object _es_ stop & 60 ms fade
    Post(sh,900,odyssey::kEvShipShieldBeamStart,500);
    const auto single_beam = sh.Sample(560);
    Check(single_beam.low > 0.11f && single_beam.high > 0.18f && single_beam.left > 0.08f,
          "ShipShield_bs_Impact sustains continuous shield-beam absorption shimmer");
    Post(sh,901,odyssey::kEvShipShieldMultiBeamStart,600);
    const auto multi_beam = sh.Sample(670);
    Check(multi_beam.low > single_beam.low * 1.3f && multi_beam.high > single_beam.high * 1.25f,
          "ShipShield_bs_Impact_multibeam hits heavier than single-beam absorption");
    Post(sh,900,odyssey::kEvShipShieldBeamStop,700);
    Check(HapticNonzero(sh.Sample(800)), "stopping attacker #1 beam leaves concurrent attacker #2 multibeam active");
    Post(sh,901,odyssey::kEvShipShieldMultiBeamStop,900);
    Check(HapticNonzero(sh.Sample(920)), "ShipShield_es_Impact_multibeam fades smoothly over 60 ms");
    Frame(sh.Sample(965),{},"ShipShield_es_Impact_multibeam reaches silence after 60 ms fade");

    // Unregistering transient impact emitter immediately terminates its beam loop
    Post(sh,902,odyssey::kEvShipShieldBeamStart,1100);
    Check(HapticNonzero(sh.Sample(1120)), "beam loop active on transient emitter 902");
    sh.Accept({OnFootInputKind::Unregister,902,1150,0,0,0,1});
    Frame(sh.Sample(1160),{},"unregistering transient shield-impact emitter immediately stops beam loop");

    // 6000 ms watchdog prevents stuck loop if _es_ is ever lost
    Post(sh,900,odyssey::kEvShipShieldBeamStart,2000);
    Check(HapticNonzero(sh.Sample(7990)), "shield beam stays active within 6 s watchdog");
    Frame(sh.Sample(8005),{},"shield beam expires cleanly at 6 s watchdog");

    // 5. Modulation by spaceship_size_self, shield_strength_self (percent-scale latched), and directional azimuth
    Parameter(sh,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,14.0f,9000);
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,9010);
    const auto hit_small_ship = sh.Sample(9020);
    Parameter(sh,kGlobal,odyssey::kRtpcSpaceshipSizeSelf,96.0f,9200);
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,9210);
    const auto hit_large_ship = sh.Sample(9220);
    Check(hit_small_ship.low > hit_large_ship.low * 1.4f && hit_large_ship.low > 0.20f,
          "incoming shield hit rocks a Small hull harder than a massive Corvette while staying clear");

    Parameter(sh,kGlobal,odyssey::kRtpcShieldStrengthSelf,100.0f,9400);
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,9410);
    const auto hit_full_shield = sh.Sample(9420);
    Parameter(sh,kGlobal,odyssey::kRtpcShieldStrengthSelf,1.0f,9600);  // 1% (must stay on latched percent scale!)
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,9610);
    const auto hit_crit_shield = sh.Sample(9620);
    Check(hit_crit_shield.high > hit_full_shield.high * 1.30f && hit_crit_shield.low > hit_full_shield.low * 1.30f,
          "low shield_strength_self intensifies incoming shield hits and latches 0..100 scale down to 1%");

    // Directional azimuth pan: starboard (+1.0) shifts weight to right motor/trigger vs port (-1.0)
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,9800,1,15.0f,1.0f);
    const auto hit_starboard = sh.Sample(9810);
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,10000,1,15.0f,-1.0f);
    const auto hit_port = sh.Sample(10010);
    Check(hit_starboard.right > hit_starboard.left * 1.2f && hit_port.left > hit_port.right * 1.2f,
          "spatial azimuth subtly pans incoming shield impacts toward impacted flank");

    // 6. Hyperdrive jump and docked-in-ship guard silence shield impacts
    Post(sh,900,odyssey::kEvShipShieldBeamStart,10200);
    Post(sh,900,odyssey::kEvHyperdriveJump,10300);
    Frame(sh.Sample(10370),{},"Hyperdrive jump cleanly stops active shield-beam loop");

    State(sh,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,10500);
    Post(sh,900,odyssey::kEvShipShieldBeamStart,10510);
    Check(HapticNonzero(sh.Sample(10530)),"shield beam active prior to entering docking bay");
    State(sh,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBay,10550);
    Frame(sh.Sample(10620),{},"entering docking bay terminates active shield-beam loop cleanly");
    Post(sh,900,odyssey::kEvShipShieldImpactSelf,10650);
    Post(sh,900,odyssey::kEvShipShieldBeamStart,10655);
    Frame(sh.Sample(10670),{},"docked-in-ship guard suppresses new ShipShield_s events");
  }
  // --- SRV Expansion: Scarab Turret, All-SRV Cargo Scoop & Thrusters, MEV Rhino Mining Rig ---
  {
    OnFootHaptics srv; srv.SetActive(true);
    // 1. Scarab dual plasma repeater turret (4004765271 / 4004765270; Goliath 682275130 excluded)
    Registered(srv,1000);
    Parameter(srv,1000,1497268741u,1.0f,10);
    Switch(srv,1000,1979902012u,931160808u,10);  // Third (vehicle mount)
    Post(srv,1000,odyssey::kEvScarabTurretFireLod0,100);
    Frame(srv.Sample(110),{.08f,.13f,.04f,.30f},"Scarab plasma repeater lod0 fires crisp trigger+chassis kick");
    // Simultaneous lod1 duplicate within 45 ms is deduped, then lod1 fires cleanly after 45 ms
    const auto dup_before = srv.Stats().duplicate_cues;
    Post(srv,1000,odyssey::kEvScarabTurretFireLod1,115);
    Check(srv.Stats().duplicate_cues == dup_before + 1, "Scarab turret dedupes simultaneous lod0/lod1");
    Frame(srv.Sample(175),{},"Scarab turret shot finishes cleanly after 70 ms");
    Post(srv,1000,odyssey::kEvScarabTurretFireLod1,200);
    Frame(srv.Sample(210),{.08f,.13f,.04f,.30f},"Scarab plasma repeater lod1 fires for local attached SRV");

    // Unattached NPC Scarab, on-foot 1P, and native Goliath turret (682275130) stay silent
    Registered(srv,1001);
    Parameter(srv,1001,1497268741u,0.0f,250);
    Switch(srv,1001,1979902012u,931160808u,250);
    Post(srv,1001,odyssey::kEvScarabTurretFireLod0,280);
    Registered(srv,1002);  // attached_known=false -> attached=false
    Post(srv,1002,odyssey::kEvScarabTurretFireLod0,285);
    Post(srv,1000,682275130u,290);  // native Motion195 Goliath large turret
    Frame(srv.Sample(295),{},"unattached NPC Scarab and native Goliath turret 682275130 stay silent");

    // 2. All-SRV Cargo Scoop Deploy & Retract (1194026000 / 3352292318; native 3689381450 / 1822880502 excluded)
    Registered(srv,1010);  // gui_shared_ship_and_srv local UI emitter (no attached/inside required)
    Post(srv,1010,odyssey::kEvSrvCargoScoopDeployed,400);
    Frame(srv.Sample(410),{.14f,.22f,.18f,.18f},"SRV cargo scoop deploy stage 1: latch release");
    Frame(srv.Sample(480),{},"SRV cargo scoop deploy has crisp inter-stage mechanical gap");
    Frame(srv.Sample(535),{.28f,.16f,.10f,.10f},"SRV cargo scoop deploy stage 2: drop-down clunk");
    Frame(srv.Sample(670),{},"SRV cargo scoop deploy completes cleanly");

    Post(srv,1010,odyssey::kEvSrvCargoScoopRetracted,800);
    Frame(srv.Sample(820),{.18f,.16f,.12f,.12f},"SRV cargo scoop retract stage 1: hydraulic pull-up");
    Frame(srv.Sample(940),{.22f,.28f,.20f,.20f},"SRV cargo scoop retract stage 2: stowed lock clunk");
    Frame(srv.Sample(1050),{},"SRV cargo scoop retract completes cleanly");

    // Native faint vehicle-side cargo scoop Motion195 events and explicitly non-player UI emitters are rejected
    Post(srv,1010,3689381450u,1100);
    Post(srv,1010,1822880502u,1105);
    Post(srv,1001,odyssey::kEvSrvCargoScoopDeployed,1110);
    Frame(srv.Sample(1120),{},"native vehicle cargo scoop Motion195 and unattached emitters stay silent");

    // 3. All-SRV Vertical Jump & Attitude Wheel Thrusters (Trigger/Pitch/Roll/wheelsOnGround_selfVehicle)
    Registered(srv,1020);  // AudioVehicleInternalReporter emitter
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,0.0f,1500);  // airborne
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,9.9f,1500);
    Parameter(srv,1020,odyssey::kRtpcSrvPitchThruster,-9.5f,1500);
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,9.5f,1500);
    Frame(srv.Sample(1510),{},"SRV thruster deadband (< 10) stays silent");

    // Cross >= 10 -> controlled ignition thump (brief trigger accent) + calm grip-only sustain
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,30.0f,1600);
    const auto ign = srv.Sample(1615);
    Check(ign.low > 0.28f && ign.low < 0.38f && ign.high > 0.16f && ign.left > 0.05f && ign.left < 0.12f,
          "SRV vertical thruster Off->On fires controlled jump-jet ignition pop");
    const auto low_burn = srv.Sample(1750);
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,100.0f,1800);
    const auto full_burn = srv.Sample(1840);
    Check(full_burn.low > low_burn.low + 0.08f && full_burn.low < 0.30f &&
          Same(full_burn.left, 0.0f) && Same(full_burn.right, 0.0f),
          "SRV vertical thruster sustain scales calmly on grips with zero trigger buzz");

    // Release vertical, test airborne attitude roll panning (grip-only, zero triggers)
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,0.0f,1900);
    Check(HapticNonzero(srv.Sample(1950)),"SRV thruster release fades smoothly over 110 ms");
    Frame(srv.Sample(2020),{},"SRV vertical thruster reaches silence after 110 ms fade");

    // Grounded driving bumps triggering Roll/PitchWheelThruster must stay 100% silent
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,4.0f,2050);
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,-90.0f,2060);
    Parameter(srv,1020,odyssey::kRtpcSrvPitchThruster,85.0f,2060);
    Frame(srv.Sample(2075),{},"grounded SRV attitude wheel thrusters stay completely silent while driving");
    {
      // Both UpdateSrvThrusters and LoopValue independently enforce grounded attitude suppression:
      // (a) grounded roll/pitch must not start a hidden zombie thruster loop, and
      // (b) grounded roll/pitch during a vertical jump-jet burn must not leak attitude rumble into sustain.
      OnFootHaptics gnd_only, gnd_jet_a, gnd_jet_b;
      gnd_only.SetActive(true); gnd_jet_a.SetActive(true); gnd_jet_b.SetActive(true);
      Registered(gnd_only, 1021); Registered(gnd_jet_a, 1021); Registered(gnd_jet_b, 1021);
      Parameter(gnd_only, 1021, odyssey::kRtpcSrvWheelsOnGround, 4.0f, 100);
      Parameter(gnd_only, 1021, odyssey::kRtpcSrvRollThruster, -90.0f, 110);
      Frame(gnd_only.Sample(1400), {}, "grounded attitude remains silent through watchdog window");
      Check(gnd_only.Stats().expired_holds == 0,
            "grounded attitude input does not start a hidden zombie thruster loop");
      Parameter(gnd_jet_a, 1021, odyssey::kRtpcSrvWheelsOnGround, 4.0f, 100);
      Parameter(gnd_jet_a, 1021, odyssey::kRtpcSrvTriggerThruster, 50.0f, 110);
      Parameter(gnd_jet_b, 1021, odyssey::kRtpcSrvWheelsOnGround, 4.0f, 100);
      Parameter(gnd_jet_b, 1021, odyssey::kRtpcSrvTriggerThruster, 50.0f, 110);
      Parameter(gnd_jet_b, 1021, odyssey::kRtpcSrvRollThruster, -90.0f, 115);
      const auto jet_only = gnd_jet_a.Sample(230);
      const auto jet_plus_roll = gnd_jet_b.Sample(230);
      Check(HapticNonzero(jet_only) && Same(jet_plus_roll.low, jet_only.low) &&
            Same(jet_plus_roll.high, jet_only.high),
            "grounded attitude input does not leak into vertical jump-jet sustain during LoopValue");
    }

    // M1: Lifting off while Roll was already held activates airborne attitude without needing a new Roll RTPC
    Parameter(srv,1020,odyssey::kRtpcSrvPitchThruster,0.0f,2080);
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,0.0f,2090);
    const auto roll_left_liftoff = srv.Sample(2100);
    Check(roll_left_liftoff.low > 0.08f && roll_left_liftoff.high > 0.08f &&
          Same(roll_left_liftoff.left, 0.0f) && Same(roll_left_liftoff.right, 0.0f),
          "airborne lift-off preserves pre-held grounded roll input immediately with zero trigger output");

    // Airborne attitude roll pans left/right main grips with zero trigger buzz
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,-90.0f,2110);
    const auto roll_left = srv.Sample(2130);
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,90.0f,2200);
    const auto roll_right = srv.Sample(2230);
    Check(roll_left.low > roll_right.low * 1.2f && roll_right.high > roll_left.high * 1.2f &&
          Same(roll_left.left, 0.0f) && Same(roll_left.right, 0.0f) &&
          Same(roll_right.left, 0.0f) && Same(roll_right.right, 0.0f),
          "airborne SRV roll wheel thruster pans main grips with zero trigger output");

    // L1: Touching down fades smoothly over 110 ms (captures pre-touchdown frame instead of cutting instantly)
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,4.0f,2250);
    Check(HapticNonzero(srv.Sample(2300)),"touchdown fades active attitude thruster smoothly over 110 ms");
    Frame(srv.Sample(2365),{},"touchdown fade reaches silence after 110 ms");

    // Global UINT64_MAX wheelsOnGround_selfVehicle path also suppresses grounded attitude thrusters
    Parameter(srv,std::numeric_limits<std::uint64_t>::max(),odyssey::kRtpcSrvWheelsOnGround,0.0f,2380);
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,90.0f,2390);
    Check(HapticNonzero(srv.Sample(2410)),"global UINT64_MAX wheelsOnGround=0 enables airborne attitude thruster");
    // Camera view switch on SRV emitter (keep_ship_loops) preserves wheelsOnGround_known so grounded stay quiet
    Parameter(srv,std::numeric_limits<std::uint64_t>::max(),odyssey::kRtpcSrvWheelsOnGround,4.0f,2420);
    Switch(srv,1020,odyssey::kSwFirstPerson,odyssey::kSwThird,2430);
    Parameter(srv,1020,odyssey::kRtpcSrvRollThruster,90.0f,2440);
    Frame(srv.Sample(2460),{},"grounded wheel state survives camera switch without leaking attitude rumble");

    // M2: Streaming wheelsOnGround updates MUST NOT extend a stale thruster past the 1.2 s watchdog
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,0.0f,2500);
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,100.0f,2500);
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,0.0f,3000);
    Parameter(srv,1020,odyssey::kRtpcSrvWheelsOnGround,0.0f,3500);
    Check(HapticNonzero(srv.Sample(3680)),"SRV thruster stays active inside 1.2 s watchdog");
    Frame(srv.Sample(3710),{},"streaming wheelsOnGround updates cannot extend thruster past 1.2 s watchdog");

    // Explicitly unattached emitter cannot drive thrusters; unregistering SRV emitter clears immediately
    Parameter(srv,1001,odyssey::kRtpcSrvTriggerThruster,100.0f,3750);
    Frame(srv.Sample(3770),{},"explicitly unattached emitter cannot drive SRV thrusters");
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,80.0f,3800);
    Check(HapticNonzero(srv.Sample(3820)),"SRV thruster re-ignites cleanly after watchdog");
    srv.Accept({OnFootInputKind::Unregister,1020,3850,0,0,0,1});
    Frame(srv.Sample(3860),{},"unregistering SRV emitter immediately clears thrusters");

    // 4. MEV Rhino Mining Rig Deploy Bar, Eject+Ground Plop, Unpack & Pack/Retract
    Registered(srv,1030);  // Rhino HUD emitter
    Registered(srv,1031);  // MiningRig entity emitter
    Registered(srv,1032);  // Unrelated distant Rhino / multiplayer rig emitter
    Post(srv,1030,odyssey::kEvMiningRigDeployBarStart,4000);
    const auto bar_early = srv.Sample(4050);
    // Distant multiplayer rig Spawned (>30 m) or failed post must NOT cancel local deploy-bar hum
    Post(srv,1032,odyssey::kEvMiningRigSpawned,4500,1,45.0f,0.0f);
    Post(srv,1032,odyssey::kEvMiningRigSpawned,4505,0,4.0f,0.0f);
    const auto bar_late = srv.Sample(5200);
    Check(bar_late.low > bar_early.low + 0.08f && bar_late.left > bar_early.left + 0.10f,
          "MEV Rhino deploy bar ramps clamp pressurization while held and ignores distant/failed rig spawns");
    Post(srv,1030,odyssey::kEvMiningRigDeployBarStop,5300);
    Frame(srv.Sample(5370),{},"MEV Rhino deploy bar stop fades out cleanly");

    // Spawned at close proximity (4 m): 3-stage eject snap -> drop gap -> heavy ground plop -> settle
    Post(srv,1031,odyssey::kEvMiningRigSpawned,5400,1,4.0f,0.0f);
    Frame(srv.Sample(5410),{.26f,.40f,.28f,.28f},"MEV Rhino rig eject stage 1: quick pneumatic clamp snap");
    Frame(srv.Sample(5470),{},"MEV Rhino rig eject has brief 50 ms drop gap before ground impact");
    Frame(srv.Sample(5525),{.56f,.28f,.18f,.18f},"MEV Rhino rig eject stage 2: heavy ground plop");
    Frame(srv.Sample(5695),{.20f,.09f,.05f,.05f},"MEV Rhino rig eject stage 3: damped chassis settle");
    Frame(srv.Sample(5775),{},"MEV Rhino rig eject completes cleanly");

    // Duplicate Spawned post within 500 ms (PlanetaryMiningModule + MiningRig) is deduped
    const auto rig_dups = srv.Stats().duplicate_cues;
    Post(srv,1031,odyssey::kEvMiningRigSpawned,5500,1,4.0f,0.0f);
    Check(srv.Stats().duplicate_cues == rig_dups + 1, "MEV Rhino rig Spawned dedupes dual-entity posts within 500 ms");

    // Unpack loop -> anchor-seated thump; Pack onset + loop -> stowed lock clunk
    Post(srv,1031,odyssey::kEvMiningRigUnpackStart,6000,1,6.0f,0.0f);
    // Distant (>30 m) or failed (playing=0) Unpack_e / Pack_e from another Rhino must NOT cancel local rig hum
    Post(srv,1032,odyssey::kEvMiningRigUnpackStop,6050,1,45.0f,0.0f);
    Post(srv,1032,odyssey::kEvMiningRigPackStop,6055,1,45.0f,0.0f);
    Post(srv,1031,odyssey::kEvMiningRigUnpackStop,6060,0,6.0f,0.0f);
    const auto unpack_hum = srv.Sample(6200);
    Check(unpack_hum.low > 0.12f && unpack_hum.high > 0.16f && unpack_hum.left > 0.08f,
          "MEV Rhino rig Unpack_b drives hydraulic leg-extension hum and resists distant/failed stops");
    Post(srv,1031,odyssey::kEvMiningRigUnpackStop,6400,1,6.0f,0.0f);
    const auto anchor_thump = srv.Sample(6415);
    Check(anchor_thump.low > 0.40f && anchor_thump.high > 0.24f,
          "MEV Rhino rig Unpack_e stops loop and fires anchor-seated thump");
    Frame(srv.Sample(6570),{},"MEV Rhino rig Unpack_e finishes cleanly");

    Post(srv,1031,odyssey::kEvMiningRigPackStart,7000,1,6.0f,0.0f);
    const auto pack_start = srv.Sample(7010);
    Check(pack_start.low > 0.24f && pack_start.high > 0.32f,"MEV Rhino rig Pack_b fires unclamp winch kick");
    Check(HapticNonzero(srv.Sample(7200)),"MEV Rhino rig Pack_b sustains retract hydraulic hum");
    Post(srv,1031,odyssey::kEvMiningRigPackStop,7500,1,6.0f,0.0f);
    const auto stow_clunk = srv.Sample(7520);
    Check(stow_clunk.low > 0.46f && stow_clunk.high > 0.34f && stow_clunk.left > 0.26f,
          "MEV Rhino rig Pack_e stops loop and fires stowed lock clunk");
    Frame(srv.Sample(7680),{},"MEV Rhino rig Pack_e finishes cleanly");

    // 5. Scorpion SRV Boarding/Stow & Deploy (wheels folding/unfolding, bay auto-rotate & lift)
    Registered(srv,1040);  // Scorpion_internal cockpit emitter
    // Orphan auto-rotate stop stays silent
    Post(srv,1040,odyssey::kEvScorpionAutoRotateStop,7800,0);
    Frame(srv.Sample(7820),{},"orphan Scorpion auto-rotate stop produces no thump");

    // Auto-rotate start/stop (accepts playing=0 since omitted from Scorpion_Int_CockpitEngines)
    Post(srv,1040,odyssey::kEvScorpionAutoRotateStart,8000,0);
    const auto rot = srv.Sample(8150);
    Check(rot.low > 0.25f && rot.high > 0.25f,"Scorpion boarding auto-rotate produces hydraulic turn rumble");
    Post(srv,1040,odyssey::kEvScorpionAutoRotateStop,8300,0);
    const auto rot_lock1 = srv.Sample(8320);
    const auto rot_lock2 = srv.Sample(8580);
    Check(rot_lock1.low > 0.50f && rot_lock2.high > 0.45f,
          "Scorpion auto-rotate stop delivers double lock-in settle thump");
    Frame(srv.Sample(8820),{},"Scorpion auto-rotate settle completes cleanly");

    // L2: Auto-rotate without _e_ tapers smoothly over 3.1..3.5 s and expires at 3.5 s
    Post(srv,1040,odyssey::kEvScorpionAutoRotateStart,8900,0);
    const auto rot_mid = srv.Sample(11900);
    const auto rot_taper = srv.Sample(12300);
    Check(rot_taper.low > 0.0f && rot_taper.low < rot_mid.low * 0.5f,
          "Scorpion auto-rotate gently tapers before 3.5 s watchdog expiry");
    Frame(srv.Sample(12410),{},"Scorpion auto-rotate watchdog expires cleanly at 3.5 s");

    // M3: Wheels folding in (stow crescendo) survives empty 0-action _e_ marker and camera view switch
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStart,12500,1);
    const auto fold_early = srv.Sample(12600);
    Switch(srv,1040,odyssey::kSwFirstPerson,odyssey::kSwThird,13000);  // view switch keeps Scorpion boarding loop
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStop,13900,1);     // 0-action Wwise marker must NOT cut lock peak
    const auto fold_peak = srv.Sample(14300);
    Check(fold_early.low > 0.10f && fold_peak.low > 0.50f && fold_peak.low > fold_early.low * 3.0f,
          "Scorpion wheels folding in builds into heavy stowed lock-in peak across 0-action _e_ marker and view switch");
    Frame(srv.Sample(14600),{},"Scorpion wheels fold completes naturally at 2.05 s");

    // Restarting stow resets cleanly from t=0
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStart,14700,1);
    Check(HapticNonzero(srv.Sample(14800)),"Scorpion wheels stow restarts cleanly");
    srv.Accept({OnFootInputKind::Unregister,1040,14850,0,0,0,1});
    Frame(srv.Sample(14860),{},"unregistering Scorpion emitter immediately clears boarding loop");
    Registered(srv,1040);

    // M3: Wheels unfolding & bay deploy survive 0-action _e_ markers so lock clunk & touchdown settle always play
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftDeployStart,15000,1);
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftDeployStop,16000,1);
    const auto unfold_peak = srv.Sample(16650);
    Check(unfold_peak.low > 0.55f && unfold_peak.high > 0.48f,
          "Scorpion wheels deploy ends with driving-stance lock clunk even after 0-action _e_ marker");
    Post(srv,1040,odyssey::kEvScorpionOriginDeployStart,17000,1);
    Check(HapticNonzero(srv.Sample(17200)),"Scorpion bay deploy plays lowering hydraulic rumble");
    Post(srv,1040,odyssey::kEvScorpionOriginDeployStop,18200,1);  // arrives during quiet gap before touchdown
    const auto bay_touchdown = srv.Sample(19270);
    Check(bay_touchdown.low > 0.50f && bay_touchdown.high > 0.40f,
          "Scorpion bay deploy delivers delayed touchdown settle thump even after 0-action _e_ marker");
    // N4: Bay deploy settle decays continuously from plateau (2294 ms -> 2296 ms has no sudden drop)
    const auto bay_plat = srv.Sample(19294);
    const auto bay_post = srv.Sample(19296);
    Check(bay_post.low > bay_plat.low * 0.95f,"Scorpion bay deploy settle decays smoothly without a step discontinuity");
    Post(srv,1040,odyssey::kEvScorpionOriginStowStart,19600,1);
    Check(HapticNonzero(srv.Sample(19800)),"Scorpion bay stow plays winch lift rumble");
    Frame(srv.Sample(21850),{},"Scorpion bay stow completes naturally at 2.2 s");

    // M4: Planetary port pad (kStInsideDockingBayPlanet) and landed ship (dock_status=Docked) ALLOW Scorpion boarding
    State(srv,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,22000);
    State(srv,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBayPlanet,22000);
    Registered(srv,1041);
    Parameter(srv,1041,odyssey::kRtpcAttached,1.0f,22000);
    Switch(srv,1041,odyssey::kSwDockStatus,odyssey::kSwDocked,22000);
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStart,22100,1);
    Check(HapticNonzero(srv.Sample(22200)),
          "Scorpion boarding works at planetary port pads and with landed ship dock_status=Docked");
    State(srv,odyssey::kStPlayerLocation,odyssey::kStOutsideStation,22250);
    Switch(srv,1041,odyssey::kSwDockStatus,odyssey::kSwUndocked,22250);
    Frame(srv.Sample(24200),{},"planetary-pad Scorpion boarding completes cleanly");

    // Failed bank-backed post (playing=0), unattached NPC emitter, and native Scarab/Rhino IDs stay silent
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStart,24400,0);
    Post(srv,1001,odyssey::kEvScorpionWheelsLeftStowStart,24405,1);
    Post(srv,1001,odyssey::kEvScorpionAutoRotateStart,24410,0);
    Post(srv,1040,2081802060u,24415,1);  // Scarab native WheelsLeft_Stow
    Post(srv,1040,4086691765u,24420,1);  // Rhino/Stag native WheelsLeft_Stow
    Post(srv,1040,3463932923u,24422,1);  // Scarab native WheelsRight_Deploy
    Post(srv,1040,610398523u,24425,1);   // Scarab native Stow_AutoRotate
    Frame(srv.Sample(24500),{},"failed Scorpion post, NPC emitter, and native Scarab/Rhino boarding IDs stay silent");

    // Proximity & ownership guards: >30 m rejected, unpositioned without recent deploy bar rejected, docked rejected
    Post(srv,1031,odyssey::kEvMiningRigSpawned,25000,1,35.0f,0.0f);
    Post(srv,1031,odyssey::kEvMiningRigUnpackStart,25005,1,35.0f,0.0f);
    Post(srv,1031,odyssey::kEvMiningRigSpawned,25010,1,-1.0f,0.0f);  // > 2.5 s after last deploy bar
    Post(srv,1001,odyssey::kEvMiningRigSpawned,25015,1,3.0f,0.0f);   // explicitly unattached
    Frame(srv.Sample(25025),{},"distant (>30 m), stale unpositioned, and unattached mining rigs stay silent");

    // Orbital docking bay suppresses Scarab turret, SRV cargo scoop, thrusters, Scorpion boarding, and Rhino mining rig
    State(srv,odyssey::kStOnFootLocation,odyssey::kStNotOnFoot,25500);
    State(srv,odyssey::kStPlayerLocation,odyssey::kStInsideDockingBay,25500);
    Post(srv,1000,odyssey::kEvScarabTurretFireLod0,25600);
    Post(srv,1010,odyssey::kEvSrvCargoScoopDeployed,25605);
    Parameter(srv,1020,odyssey::kRtpcSrvTriggerThruster,100.0f,25610);
    Post(srv,1040,odyssey::kEvScorpionWheelsLeftStowStart,25612,1);
    Post(srv,1040,odyssey::kEvScorpionAutoRotateStart,25613,0);
    Post(srv,1030,odyssey::kEvMiningRigDeployBarStart,25615);
    Post(srv,1031,odyssey::kEvMiningRigSpawned,25620,1,3.0f,0.0f);
    Frame(srv.Sample(25630),{},"orbital docking bay suppresses all new SRV, Scorpion boarding, and Rhino mining rig cues");

    // Latched 0..100 RTPC scaling: 1% health after >1.5% readings stays low (1%), not 100%
    OnFootHaptics latch;
    latch.SetActive(true);
    const std::uint64_t suit = 2000;
    Registered(latch, suit);
    Parameter(latch, suit, odyssey::kRtpcAttached, 1.0f, 1000);
    Parameter(latch, suit, odyssey::kRtpcInside, 1.0f, 1000);
    Parameter(latch, suit, odyssey::kRtpcHealthLevel, 50.0f, 1010);  // latches 0..100 scale
    Parameter(latch, suit, odyssey::kRtpcHealthLevel, 1.0f, 1020);   // 1% health (below 25% heartbeat threshold)
    bool heartbeat_seen = false;
    for (std::uint64_t t = 1020; t <= 1600; t += 10) {
      if (HapticNonzero(latch.Sample(t))) { heartbeat_seen = true; break; }
    }
    Check(heartbeat_seen, "latched 0..100 health RTPC at 1.0 remains 1% and keeps low-health heartbeat active");

    // Failed (playing==0) and explicitly non-player stop posts must not cancel active player sustain cues
    OnFootHaptics stop_guard;
    stop_guard.SetActive(true);
    const std::uint64_t ship = 3000, npc = 3001;
    Registered(stop_guard, ship);
    Registered(stop_guard, npc);
    Parameter(stop_guard, npc, odyssey::kRtpcAttached, 0.0f, 1000);
    Parameter(stop_guard, ship, odyssey::kRtpcScoopingRate, 80.0f, 1000);
    Post(stop_guard, ship, odyssey::kEvFuelReplenishStart, 1000);
    Check(HapticNonzero(stop_guard.Sample(1050)), "fuel scooping starts active sustain");
    Post(stop_guard, ship, odyssey::kEvFuelReplenishStop, 1060, 0);  // failed post
    Post(stop_guard, npc, odyssey::kEvFuelReplenishStop, 1070, 1);   // non-player emitter
    Check(HapticNonzero(stop_guard.Sample(1100)), "failed and non-player stop events cannot cancel active fuel scoop");
    Post(stop_guard, ship, odyssey::kEvFuelReplenishStop, 1110, 1);  // real player stop
    Frame(stop_guard.Sample(1240), {}, "valid player stop event cancels active fuel scoop");

    // Verified camera/menu mute states across all 4 independent Wwise state groups:
    // GUI_StationMenu, GUI_CarrierManagement, AvatarEditor, and CameraMode.
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuShipYard), "ShipYard is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuOutFitting), "OutFitting is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuFleetCarrierLivery), "FleetCarrier_Livery is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuGameStore), "GameStore is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuEngineersHome), "EngineersWorkshop_Home is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuEngineersBrowse), "EngineersWorkshop_Browse is muted");
    Check(odyssey::IsMutedStationMenuState(odyssey::kStStationMenuEngineersResults), "EngineersWorkshop_Results is muted");
    Check(!odyssey::IsMutedStationMenuState(odyssey::kStStationMenuServices), "Services stays active");
    Check(!odyssey::IsMutedStationMenuState(odyssey::kStStationMenuServicesDamaged), "Services_Damaged stays active");
    Check(!odyssey::IsMutedStationMenuState(odyssey::kStStationMenuFleetCarrierMgmt), "FleetCarrier_Management stays active");
    Check(!odyssey::IsMutedStationMenuState(odyssey::kStNoStationMenu), "_NoStationMenu stays active");
    Check(!odyssey::IsMutedStationMenuState(odyssey::kStStationMenuNone), "None stays active");
    Check(!odyssey::IsMutedStationMenuState(3862165196u), "Missions stays active");

    Check(odyssey::IsMutedAvatarEditorState(odyssey::kStAvatarEditorBody), "AvatarEditor=Body is muted");
    Check(odyssey::IsMutedAvatarEditorState(odyssey::kStAvatarEditorShoulder), "AvatarEditor=Shoulder is muted");
    Check(!odyssey::IsMutedAvatarEditorState(odyssey::kStAvatarEditorOff), "AvatarEditor=Off stays active");

    Check(odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalVanityVisible), "External_VanityGUIVisible is muted");
    Check(odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalVanityHidden), "External_VanityGUIHidden is muted");
    Check(odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalVanityLostVisible), "External_VanityCamSignalLostGUIVisible is muted");
    Check(odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalVanityLostHidden), "External_VanityCamSignalLostGUIHidden is muted");
    Check(!odyssey::IsExternalVanityCameraState(odyssey::kStCameraInternalSeat), "Internal_Seat stays active");
    Check(!odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalTurret), "External_Turret stays active");
    Check(!odyssey::IsExternalVanityCameraState(odyssey::kStCameraExternalGunner), "External_Gunner stays active");
    Check(!odyssey::IsExternalVanityCameraState(850983285u), "Internal_VanityGUIVisible stays active");
    Check(!odyssey::IsExternalVanityCameraState(2530850937u), "Internal_VanityGUIHidden stays active");

    // Bitmask isolation: overlapping independent groups never unmute each other early,
    // and outside_station clears only station-bound menus (preserving External_Vanity & AvatarEditor).
    std::uint32_t mask = 0u;
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStGuiStationMenu, odyssey::kStStationMenuShipYard);
    Check(mask == odyssey::kCameraMuteStationMenu, "ShipYard sets station menu bit");
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStAvatarEditor, odyssey::kStAvatarEditorBody);
    Check(mask == (odyssey::kCameraMuteStationMenu | odyssey::kCameraMuteAvatar), "AvatarEditor sets independent bit");
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStAvatarEditor, odyssey::kStAvatarEditorOff);
    Check(mask == odyssey::kCameraMuteStationMenu, "exiting AvatarEditor preserves active ShipYard mute");
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStGuiCarrierManagement, odyssey::kStCarrierMgmtOn3dView);
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStCameraMode, odyssey::kStCameraExternalVanityHidden);
    Check(mask == (odyssey::kCameraMuteStationMenu | odyssey::kCameraMuteCarrier3d | odyssey::kCameraMuteVanity),
          "multiple camera/menu bits combine cleanly");
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStPlayerLocation, odyssey::kStOutsideStation);
    Check(mask == odyssey::kCameraMuteVanity,
          "outside_station clears station-bound menus while preserving active External_Vanity camera mute");
    mask = odyssey::UpdateCameraMuteMask(mask, odyssey::kStPlayerVesselShutdown, odyssey::kStShutDown);
    Check(mask == 0u, "PlayerVesselShutdown=ShutDown clears all camera/menu mute bits");

    // Per-slot binding-aware trigger routing (TriggerHandedness):
    // swaps asymmetric trigger motors without disturbing low/high grips or symmetric cues.
    OnFootHaptics handed;
    handed.SetActive(true);
    const std::uint64_t fp = 4000, buggy = 4001, dss = 4002;
    Registered(handed, fp);
    Parameter(handed, fp, 1497268741u, 1.0f, 100);
    Parameter(handed, fp, 103566125u, 1.0f, 100);
    Switch(handed, fp, 1979902012u, 998496889u, 100);  // First person
    Registered(handed, buggy);
    Parameter(handed, buggy, 1497268741u, 1.0f, 100);
    Switch(handed, buggy, 1979902012u, 931160808u, 100);  // Third person (SRV)
    Registered(handed, dss);

    // On-Foot weapon onset & live mid-hold trigger flip (assaultrifle_kinetic: onset right=0.46, hold right=0.20)
    TriggerRouting swap_primary{};
    swap_primary.swap_onfoot_primary = true;
    handed.SetTriggerRouting(swap_primary);
    Post(handed, fp, 1697380578u, 200);
    Frame(handed.Sample(200), {.12f, .18f, .46f, 0.0f},
          "swapped OnFootPrimary moves kinetic rifle onset trigger kick to left trigger while keeping grips unchanged");
    Frame(handed.Sample(300), {.03f, .08f, .20f, 0.0f},
          "swapped OnFootPrimary moves kinetic rifle sustained hold to left trigger");
    handed.SetTriggerRouting({});
    Frame(handed.Sample(310), {.03f, .08f, 0.0f, .20f},
          "live routing change immediately flips active held weapon sustain back to right trigger");
    Post(handed, fp, 1119934880u, 320);  // stop rifle hold

    // Heavy rocket launcher with brace on left (0.08) + main kick on right (0.68) swaps cleanly to (0.68, 0.08)
    handed.SetTriggerRouting(swap_primary);
    Post(handed, fp, 238052904u, 500);
    Frame(handed.Sample(500), {.52f, .24f, .68f, .08f},
          "heavy rocket launcher swaps both left brace and right primary trigger channels cleanly");

    // On-Foot Arc Cutter tool loop swaps with OnFootPrimary (including during 100 ms stop fade)
    Post(handed, fp, odyssey::kEvArcCutterStart1, 1000);
    Frame(handed.Sample(1010), {.05f, .13f, .15f, 0.0f}, "Arc Cutter loop swaps trigger to left under OnFootPrimary");
    Post(handed, fp, odyssey::kEvArcCutterStop1, 1020);
    const auto arc_fade = handed.Sample(1070);
    Check(arc_fade.left > 0.05f && arc_fade.right == 0.0f, "Arc Cutter stop fade remains swapped on left trigger");
    Frame(handed.Sample(1125), {}, "Arc Cutter stopped cleanly after 100 ms fade");

    // Independent ADS, Grenade, Melee, Reload slots
    TriggerRouting swap_ads{};
    swap_ads.swap_onfoot_ads = true;
    handed.SetTriggerRouting(swap_ads);
    Post(handed, fp, odyssey::kEvLockonAcquire, 1300);
    Frame(handed.Sample(1300), {.08f, .16f, 0.0f, .24f}, "OnFootAds swaps lock-on acquire to right trigger");

    TriggerRouting swap_grenade{};
    swap_grenade.swap_onfoot_grenade = true;
    handed.SetTriggerRouting(swap_grenade);
    Post(handed, fp, 1448734228u, 1600);  // grenade throw
    Frame(handed.Sample(1600), {.16f, .14f, .18f, 0.0f}, "OnFootGrenade swaps grenade throw to left trigger");

    TriggerRouting swap_melee{};
    swap_melee.swap_onfoot_melee = true;
    handed.SetTriggerRouting(swap_melee);
    Post(handed, fp, odyssey::kEvMeleeImpactInflicted, 1900);
    Frame(handed.Sample(1915), {.36f, .44f, .48f, 0.0f}, "OnFootMelee swaps melee hit to left trigger");

    TriggerRouting swap_reload{};
    swap_reload.swap_onfoot_reload = true;
    handed.SetTriggerRouting(swap_reload);
    Post(handed, fp, 3211071105u, 2200);  // kinetic rifle reload
    Frame(handed.Sample(2200), {.06f, .16f, 0.0f, .18f}, "OnFootReload swaps reload pulse to right trigger");

    // SRV independent primary vs secondary trigger routing (Scarab turret, Scorpion repeater, Scorpion missile)
    TriggerRouting swap_srv_pri{};
    swap_srv_pri.swap_srv_primary = true;
    handed.SetTriggerRouting(swap_srv_pri);
    Post(handed, buggy, odyssey::kEvScarabTurretFireLod0, 2600);
    Frame(handed.Sample(2600), {.08f, .13f, .30f, .04f}, "SrvPrimary swaps Scarab turret trigger channels");
    Post(handed, buggy, 476288594u, 2800);  // Scorpion repeater
    Frame(handed.Sample(2800), {.04f, .07f, .26f, 0.0f}, "SrvPrimary swaps Scorpion repeater to left trigger");
    Post(handed, buggy, 313889439u, 3000);  // Scorpion missile (not swapped yet!)
    Frame(handed.Sample(3030), {.40f, .12f, .60f, 0.0f},
          "SrvPrimary swap does not alter Scorpion missile when SrvSecondary is unswapped");

    TriggerRouting swap_srv_sec{};
    swap_srv_sec.swap_srv_secondary = true;
    handed.SetTriggerRouting(swap_srv_sec);
    Post(handed, buggy, 313889439u, 3400);  // Scorpion missile swapped
    Frame(handed.Sample(3430), {.40f, .12f, 0.0f, .60f}, "SrvSecondary swaps Scorpion missile to right trigger");

    // DSS probe fire & reload + Composition Scanner loop follow DssProbe slot
    TriggerRouting swap_dss{};
    swap_dss.swap_dss_probe = true;
    handed.SetTriggerRouting(swap_dss);
    Post(handed, dss, odyssey::kEvSaaFireProbe, 3800);
    Frame(handed.Sample(3800), {.14f, .24f, .30f, 0.0f}, "DssProbe swaps DSS probe fire to left trigger");
    Post(handed, dss, odyssey::kEvSaaReload, 4000);
    Frame(handed.Sample(4000), {.05f, .12f, 0.0f, .14f}, "DssProbe swaps DSS reload cue to right trigger");
    Post(handed, dss, odyssey::kEvCodexScanStart, 4200);
    const auto codex_swapped = handed.Sample(4210);
    Check(codex_swapped.left > 0.05f && codex_swapped.right == 0.0f,
          "DssProbe swaps Composition Scanner loop to left trigger");
    Post(handed, dss, odyssey::kEvCodexScanStop, 4220);

    // Symmetric cues remain completely unaffected even when all swap bits (0xFF) are set
    handed.SetTriggerRouting(TriggerRouting::FromMask(0xFFu));
    Post(handed, fp, odyssey::kEvShieldBreakSelf, 4600);
    Frame(handed.Sample(4615), {.74f, .66f, .32f, .32f},
          "symmetric suit shield break stays unchanged under full trigger swap");
  }

  // --- Batch 1/5 regressions: staggered SRV timers, Rhino seat routing, ManifestScan in-range watchdog,
  //     health alarm clear, context switches, StopLoop fade past deadline, Scorpion restart, and guarded stops ---
  {
    OnFootHaptics reg;
    reg.SetActive(true);
    const std::uint64_t player = 5000, npc = 5001, srv = 5002;
    Registered(reg, player);
    Parameter(reg, player, 1497268741u, 1.0f, 100);
    Parameter(reg, player, 103566125u, 1.0f, 100);
    Switch(reg, player, 1979902012u, 998496889u, 100);  // First person
    Registered(reg, npc);
    Parameter(reg, npc, 1497268741u, 0.0f, 100);        // Explicitly non-player
    Registered(reg, srv);
    Parameter(reg, srv, 1497268741u, 1.0f, 100);
    Parameter(reg, srv, 103566125u, 1.0f, 100);

    // 1. Staggered SRV thruster timers: repeated zero pitch/roll updates cannot keep vertical thrust alive past 1.2 s
    Parameter(reg, srv, odyssey::kRtpcSrvTriggerThruster, 100.0f, 1000);
    Check(HapticNonzero(reg.Sample(1050)), "SRV vertical thruster activates");
    for (std::uint64_t t = 1400; t <= 2600; t += 400) {
      Parameter(reg, srv, odyssey::kRtpcSrvPitchThruster, 0.0f, t);
      Parameter(reg, srv, odyssey::kRtpcSrvRollThruster, 0.0f, t + 10);
    }
    Frame(reg.Sample(2250), {}, "repeated pitch/roll updates cannot keep an old SRV vertical thrust alive");

    // Grounded vertical + attitude updates use srv_vertical_until_ without creating zombie loops or spurious expired_holds
    Parameter(reg, srv, odyssey::kRtpcSrvWheelsOnGround, 1.0f, 3000);
    Parameter(reg, srv, odyssey::kRtpcSrvTriggerThruster, 100.0f, 3010);
    Parameter(reg, srv, odyssey::kRtpcSrvPitchThruster, 60.0f, 3020);
    Check(HapticNonzero(reg.Sample(3050)), "grounded SRV vertical thrust starts cleanly");
    const auto expired_before = reg.Stats().expired_holds;
    Parameter(reg, srv, odyssey::kRtpcSrvPitchThruster, 60.0f, 4500);
    Frame(reg.Sample(4510), {}, "grounded SRV vertical thrust expires even while pitch continues updating");
    Parameter(reg, srv, odyssey::kRtpcSrvPitchThruster, 60.0f, 6000);
    Frame(reg.Sample(6010), {}, "subsequent grounded pitch updates do not revive zombie SRV thruster loop");
    Check(reg.Stats().expired_holds <= expired_before + 1,
          "grounded attitude updates do not repeatedly increment expired_holds");

    // Liftoff after grounded thrust reuses the existing SrvThrusters slot cleanly
    Parameter(reg, srv, odyssey::kRtpcSrvTriggerThruster, 100.0f, 7000);
    Parameter(reg, srv, odyssey::kRtpcSrvWheelsOnGround, 0.0f, 7050);
    Parameter(reg, srv, odyssey::kRtpcSrvTriggerThruster, 0.0f, 7100);
    Parameter(reg, srv, odyssey::kRtpcSrvPitchThruster, 0.0f, 7100);
    Frame(reg.Sample(7260), {}, "liftoff reuses single SrvThrusters slot and fades cleanly on release");

    // 2. Rhino Mining Rig routes into SeatEffects::srv
    SeatEffects seat{};
    Post(reg, srv, odyssey::kEvMiningRigSpawned, 8000, 1, 4.0f, 0.0f);
    const auto rig_pad = reg.Sample(8125, nullptr, &seat);
    Check(rig_pad.low > 0.50f && seat.srv > 0.50f, "Rhino Mining Rig drives both controller and seat SRV channel");
    Frame(reg.Sample(8600), {}, "Rhino Mining Rig spawn settles cleanly");

    // 3. ManifestScan: 0.0 scan_progress does NOT renew 30 s watchdog when in-range (not stalled out-of-range)
    OnFootCategoryScales scan{};
    scan.manifest_scanner = 1.0f;
    reg.SetScales(scan);
    Post(reg, srv, odyssey::kEvManifestScanLoop, 10000);
    Parameter(reg, srv, odyssey::kRtpcManifestScanProgress, 0.0f, 25000);
    Parameter(reg, srv, odyssey::kRtpcManifestScanProgress, 0.0f, 39500);
    Frame(reg.Sample(40100), {}, "in-range zero scan_progress does not keep ManifestScan watchdog alive forever");

    // 4. LowVitalsHeartbeat: HealthLevel >= 0.30 and kSwHealthOk both clear vital_health_alarm_
    Post(reg, player, odyssey::kEvAlertHealthLowStart, 42000);
    Check(HapticNonzero(reg.Sample(42050)), "AlertHealthLowStart starts heartbeat alarm");
    Parameter(reg, player, odyssey::kRtpcHealthLevel, 0.45f, 42200);
    Frame(reg.Sample(42450), {}, "HealthLevel >= 0.30 clears vital_health_alarm_ and stops heartbeat");
    Post(reg, player, odyssey::kEvAlertHealthLowStart, 43000);
    Check(HapticNonzero(reg.Sample(43050)), "AlertHealthLowStart restarts heartbeat alarm");
    Switch(reg, player, odyssey::kSwHealthLevel, odyssey::kSwHealthOk, 43200);
    Frame(reg.Sample(43450), {}, "Health_Level=OK clears vital_health_alarm_ and stops heartbeat");

    // 5. StopLoop near watchdog deadline completes smooth fade without clipping or incrementing expired_holds
    const auto exp_arc = reg.Stats().expired_holds;
    Post(reg, player, odyssey::kEvArcCutterStart1, 45000);
    Post(reg, player, odyssey::kEvArcCutterStop1, 52980);  // 20 ms before 8000 ms watchdog (53000)
    Check(HapticNonzero(reg.Sample(53030)) && reg.Stats().expired_holds == exp_arc,
          "StopLoop near watchdog deadline completes 100 ms fade past original deadline without watchdog fault");
    Frame(reg.Sample(53090), {}, "StopLoop fade finishes cleanly at stop + 100 ms");
    Check(reg.Stats().expired_holds == exp_arc, "completed StopLoop fade never increments expired_holds");

    // 6. Context switches: kStNotOnFoot clears on-foot loops/holds; on-foot state clears vehicle loops; docking clears CausticBurn
    Post(reg, player, odyssey::kEvArcCutterStart1, 60000);
    Post(reg, player, 3666194424u, 60010);  // Jetpack start
    Check(HapticNonzero(reg.Sample(60050)), "on-foot tool and jetpack active prior to boarding");
    State(reg, odyssey::kStOnFootLocation, odyssey::kStNotOnFoot, 60100);
    Frame(reg.Sample(60350), {}, "kStNotOnFoot clears active on-foot tools and jetpacks");

    Post(reg, srv, odyssey::kEvFuelReplenishStart, 61000);
    Post(reg, srv, odyssey::kEvCausticStart, 61010);
    Check(HapticNonzero(reg.Sample(61100)), "ship FuelScoop and CausticBurn active prior to disembarking");
    State(reg, odyssey::kStOnFootLocation, 123456789u, 61200);  // any non-zero on-foot state (e.g. planetary surface)
    Frame(reg.Sample(61450), {}, "entering any on-foot state clears vehicle loops");

    State(reg, odyssey::kStOnFootLocation, odyssey::kStNotOnFoot, 62000);
    State(reg, odyssey::kStPlayerLocation, odyssey::kStOutsideStation, 62000);
    Post(reg, srv, odyssey::kEvCausticStart, 62100);
    Check(HapticNonzero(reg.Sample(62150)), "CausticBurn active outside station");
    State(reg, odyssey::kStPlayerLocation, odyssey::kStInsideDockingBay, 62200);
    Frame(reg.Sample(62450), {}, "docking inside bay clears active CausticBurn");
    State(reg, odyssey::kStPlayerLocation, odyssey::kStOutsideStation, 62600);

    // 7. Guarded event handlers ignore failed posts (!playing) and explicitly non-player emitters
    Post(reg, srv, odyssey::kEvFuelReplenishStart, 63000);
    Post(reg, srv, odyssey::kEvHyperdriveJump, 63100, 0);     // playing == 0
    Post(reg, npc, odyssey::kEvHyperdriveJump, 63110, 1);     // NPC emitter
    Post(reg, srv, odyssey::kEvFuelTankFull, 63120, 0);       // playing == 0
    Post(reg, npc, odyssey::kEvFuelTankFull, 63130, 1);       // NPC emitter
    Check(HapticNonzero(reg.Sample(63300)),
          "failed or NPC HyperdriveJump/FuelTankFull posts never stop the player's active FuelScoop");
    Post(reg, srv, odyssey::kEvFuelTankFull, 63400, 1);
    Frame(reg.Sample(63650), {}, "valid player FuelTankFull stops active FuelScoop cleanly");
  }
  // Each Scorpion shot fades over 60 ms, so rapid fire changes the level on almost every 20 ms update.
  // A Bluetooth controller takes about 27 ms per report and must not fall behind a long burst.
  for (const std::uint64_t interval : {66u, 80u, 100u, 125u}) {
    auto engine = std::make_unique<OnFootHaptics>(); engine->SetActive(true);
    Registered(*engine,7); Parameter(*engine,7,1497268741,1);
    Switch(*engine,7,odyssey::kSwFirstPerson,odyssey::kSwThird);
    constexpr std::uint64_t kLink = 27, kStop = 16000;
    XboxRumbleQueue queue; XboxRumbleReport report{};
    std::uint32_t wait = 0;
    std::uint64_t shot = 1000, last_shot = 0, link_free = 0, worst = 0, silent = 0;
    unsigned shots = 0, delivered = 0;
    bool waiting = false;
    for (std::uint64_t now = 1000; now < kStop+1000; now += 20) {
      for (; shot <= now && shot < kStop; shot += interval) {
        Post(*engine,7,476288594,shot);
        last_shot = shot; waiting = true; ++shots;
      }
      const auto frame = engine->Sample(now);
      const auto level = [](float value) { return static_cast<unsigned char>(HapticUnit(value)*100.f+.5f); };
      XboxRumbleReport next{3,15,level(frame.left),level(frame.right),level(frame.low),level(frame.high),12,0,0};
      if (!HapticNonzero(frame)) next = kXboxRumbleStop;
      queue.Push(next);
      if (!queue.Take(now,report,wait)) continue;
      link_free = std::max(link_free,now)+kLink;
      worst = std::max(worst,link_free-now);
      if (waiting && report[3] >= 15) { ++delivered; waiting = false; }
      if (report == kXboxRumbleStop) silent = link_free;
    }
    Check(engine->Stats().accepted == shots,"every mounted Scorpion shot creates a pulse");
    Check(delivered == shots,"every Scorpion shot reaches a Bluetooth controller during sustained fire");
    Check(worst <= 2*kLink,"sustained Scorpion fire never queues more than two Bluetooth reports");
    Check(silent > last_shot && silent-last_shot <= 150,"the controller goes quiet right after the last Scorpion shot");
  }
  std::puts("PASS on-foot actor gates, terrain surfaces, spatial proximity, attachedToPlayer/docked guards, FP/HUD & global RTPC fixes, tools, combat, vitals, caustic, Titan, DSS/FSS/scoop/supercharge/codex/limpet/SRV(Scarab+Scorpion+thrusters+scoop+shields+Rhino-rig)/ship-shield-impacts/hull-size/interdiction, trigger handedness & channel mixing");
}
