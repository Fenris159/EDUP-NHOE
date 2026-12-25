#include "edtrace/feedback_mix.hpp"
#include "edtrace/onfoot_runtime.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/xinput_output.hpp"
#include <array>
#include <atomic>
#include <mutex>

namespace edtrace {
namespace {
constexpr std::size_t kCapacity = 2048;
struct Slot {
  std::atomic<std::size_t> sequence{0};
  OnFootInput input{};
  std::uint64_t activity = 0;
  std::uint64_t sco_activity = 0;
};
std::array<Slot,kCapacity> queue{};
std::atomic<std::size_t> write_position{0};
std::size_t read_position = 0;
std::atomic<bool> configured{false}, accepting{false}, active{false}, faulted{false};
std::atomic<bool> onfoot_configured{false};
std::atomic<bool> ship_configured{false}, ship_active{false};
std::atomic<bool> sco_configured{false}, sco_active{false};
std::atomic<OnFootTelemetrySink> telemetry_sink{nullptr};
std::atomic<std::uint8_t> trigger_routing_mask{0};
// One worker advances this epoch; callbacks tag admission before reserving a
// slot. A producer delayed across a focus/enable transition cannot revive cues.
std::atomic<std::uint64_t> activity{0}, ship_activity{0}, sco_activity{0};
// A stripe keeps the in-flight count in the low word and advances a
// generation on overlap. Calls from colliding emitters fail quiet too.
constexpr std::uint64_t kNextGeneration = 1ULL << 32;
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
struct ShipCallbackState {
  std::atomic<std::uint64_t> in_flight{0};
  std::atomic<std::uint32_t> queued{0};
};
std::array<ShipCallbackState, 4096> ship_calls{};
// A single recursive ordering gate avoids cross-emitter lock cycles when a
// native call reenters a hook for another object. The worker never waits for it.
std::recursive_mutex ship_gate;
std::atomic<std::uint64_t> queued{0}, dropped{0}, processed{0}, accepted{0}, rejected{0};
std::atomic<std::uint64_t> duplicate_cues{0}, expired_holds{0}, actor_overflows{0}, output_frames{0};
std::atomic<std::uint64_t> ship_motion_posts{0}, ship_motion_rejected{0};
OnFootHaptics engine;
ShipWeaponHaptics ship_engine, seat_weapons;
ScoHaptics sco_engine, seat_sco;
float strength = 0, ship_strength = 0, sco_strength = 0;
bool use_config_masters = false;
bool space_controller_enabled = false;
float flight_dynamics_scale = 1.0f;
float dynamics_gain = 0, boost_gain = 0, travel_gain = 0, impact_gain = 0, srv_contact_gain = 0;
ShipMotionPost post_ship_motion = nullptr;
ShipMotionCancel cancel_ship_motion = nullptr;
struct MotionState {
  std::uint64_t impact = 0, boost = 0, detonation = 0, suspension = 0;
  struct Spool {
    struct Sample { std::uint64_t until = 0, limit = 0; float last = 0; };
    std::array<Sample,2> charge{}, countdown{};
    void Stop() {
      for (auto& sample:charge) sample.until=sample.limit=0;
      for (auto& sample:countdown) sample.until=sample.limit=0;
    }
    std::uint64_t Charging() const { return std::max(charge[0].until,charge[1].until); }
    std::uint64_t Countdown() const { return std::max(countdown[0].until,countdown[1].until); }
  } spool;
  bool collision = false;
  float jump_bridge = 0, weapon_level = 0, weapon_buffer = 0;
  std::uint64_t weapon_until = 0, weapon_seen = 0;
  bool weapon_early = false;
  std::uint64_t jump = 0, drop = 0, last_exit = 0, last_travel = 0;
  std::uint64_t boost_window_until = 0;
  bool boost_engines_seen = false;
  std::uint64_t dynamics = 0;
  float change = 0, previous[5]{};
  unsigned seen = 0, percent_scale = 0;
  std::uint64_t grip_until = 0, last_stop = 0;
  NativeMotionCategory paired = NativeMotionCategory::Other;
  bool had_grip = false, native_contact = false, contact_grip = false;
  float previous_grip = 0;
  std::uint64_t since = 0, wheel_owner = 0;
  float blast = 0;
  int wheels = -1;
};
MotionState motion{};

ShipCallbackState& ShipCalls(std::uint64_t object) noexcept {
  return ship_calls[(object ^ (object >> 12) ^ (object >> 24) ^ (object >> 36)) % ship_calls.size()];
}
bool ShipCallPending(std::uint64_t object) noexcept {
  const auto& stripe = ShipCalls(object);
  return static_cast<std::uint32_t>(stripe.in_flight.load(std::memory_order_acquire)) != 0 ||
         stripe.queued.load(std::memory_order_acquire) != 0;
}
bool ShipMotionClosed() noexcept {
  return dropped.load(std::memory_order_acquire) || faulted.load(std::memory_order_acquire) ||
         !accepting.load(std::memory_order_acquire);
}
ShipMotionResult PostShipMotion(std::uint32_t event, std::uint64_t object) noexcept {
  try {
    if (ShipMotionClosed()) return ShipMotionResult::Rejected;
    std::unique_lock<std::recursive_mutex> lock(ship_gate, std::try_to_lock);
    if (!lock.owns_lock() || ShipCallPending(object)) return ShipMotionResult::Deferred;
    if (ShipMotionClosed()) return ShipMotionResult::Rejected;
    // Lifecycle hooks use this gate through native completion and publication.
    // The native post may reenter a hook on this thread.
    const auto result = post_ship_motion ? post_ship_motion(event,object) : ShipMotionResult::Rejected;
    if (result == ShipMotionResult::Posted && (ShipCallPending(object) || ShipMotionClosed())) {
      if (cancel_ship_motion) cancel_ship_motion(object);
      return ShipMotionResult::Rejected;
    }
    return result;
  } catch (...) {
    faulted.store(true,std::memory_order_release);
    return ShipMotionResult::Rejected;
  }
}
std::uint64_t SetActivity(std::atomic<std::uint64_t>& state, bool ready) noexcept {
  auto value = state.load(std::memory_order_relaxed);
  if (static_cast<bool>(value & 1) != ready) state.store(++value,std::memory_order_release);
  return value;
}
bool TelemetryRelevant(const OnFootInput& input) noexcept {
  switch (input.kind) {
    case OnFootInputKind::Post:
    case OnFootInputKind::Register:
    case OnFootInputKind::Unregister:
    case OnFootInputKind::State:
      return true;
    case OnFootInputKind::Parameter:
      return input.id == odyssey::kRtpcAttached || input.id == odyssey::kRtpcInside;
    case OnFootInputKind::Switch:
      return input.id == odyssey::kSwDockStatus;
    default:
      return false;
  }
}
bool Pop(OnFootInput& input, std::uint64_t& admitted, std::uint64_t& sco_admitted) noexcept {
  auto& slot = queue[read_position % kCapacity];
  if (slot.sequence.load(std::memory_order_acquire) != read_position + 1) return false;
  input = slot.input; admitted = slot.activity; sco_admitted = slot.sco_activity;
  slot.sequence.store(read_position + kCapacity,std::memory_order_release); ++read_position;
  return true;
}
}
void StartOnFootFeedback(float value, bool ship_enabled, float ship_value, bool onfoot_enabled,
                         ShipMotionPost post_motion, ShipMotionCancel cancel_motion,
                         bool sco_enabled, float sco_value) noexcept {
  if (configured.load(std::memory_order_acquire)) return;
  strength = HapticUnit(value);
  ship_strength = HapticUnit(ship_value);
  sco_strength = HapticUnit(sco_value);
  post_ship_motion = post_motion;
  cancel_ship_motion = cancel_motion;
  ship_engine.SetMotionCancel(cancel_motion);
  ship_engine.SetNativeMotionScaling(ship_enabled);
  onfoot_configured.store(onfoot_enabled,std::memory_order_relaxed);
  ship_configured.store(ship_enabled,std::memory_order_relaxed);
  sco_configured.store(sco_enabled,std::memory_order_relaxed);
  for (std::size_t i = 0; i < queue.size(); ++i) queue[i].sequence.store(i,std::memory_order_relaxed);
  configured.store(true,std::memory_order_release); accepting.store(true,std::memory_order_release);
}
ShipWeaponAdmission BeginShipWeaponInput(OnFootInputKind kind, std::uint64_t object, std::uint32_t id) noexcept {
  if (!accepting.load(std::memory_order_acquire) ||
      (!ship_configured.load(std::memory_order_relaxed) && !routing::seat_enabled.load(std::memory_order_relaxed)) ||
      !object || object == UINT64_MAX || !ShipWeaponHaptics::Observes(kind,id)) return {};
  const auto admitted = ship_activity.load(std::memory_order_acquire);
  auto& calls = ShipCalls(object).in_flight;
  const auto state = calls.fetch_add(1,std::memory_order_acq_rel);
  const bool overlapping = static_cast<std::uint32_t>(state) != 0;
  if (overlapping) calls.fetch_add(kNextGeneration,std::memory_order_acq_rel);
  try {
    ship_gate.lock();
  } catch (...) {
    calls.fetch_sub(1,std::memory_order_acq_rel);
    faulted.store(true,std::memory_order_release);
    return {};
  }
  return {admitted,static_cast<std::uint32_t>(state >> 32),true,overlapping,true};
}
static int BoardingContext(std::uint32_t id) noexcept {
  switch (id) {
    case 222914603u: case 2237272529u: return 1; // Ship/Foot to Buggy
    case 2915967545u: case 3429838343u: case 323703240u: case 2631541530u: return 0;
    case 3960764619u: case 1245033695u: return 2;
  }
  return -1;
}
static int VehicleImpact(const OnFootInput& input) noexcept {
  if (input.kind != OnFootInputKind::Post || !input.playing) return -1;
  switch (input.id) {
    // Cockpit impacts and collisions, including the scoped motion events.
    case 1851848329u: case 4090524289u: case 3007528978u: case 998620921u:
    case 4145254907u: case 1899271952u: case 4081466u: case 3876454066u: return 0;
    // Hull and physics emitters can also belong to another ship.
    case 685855539u: case 1419391917u: case 4086201380u:
    case 2040158284u: case 2315646605u: case 2632285979u: case 3655933990u:
    case 3597983935u: case 3199816812u: case 2879602485u: case 671569890u:
      return engine.LocalShipEmitter(input.object) ? 0 : -1;
    // SRV physics, glass, metal and wheel collision motion.
    case 597193552u: case 1071413036u: case 580460731u: case 3634833907u:
    case 4083192092u: case 3867266485u: case 4221643043u: return 1;
    default: return -1;
  }
}
static bool RoutingContextRelevant(const OnFootInput& input) noexcept {
  if (input.kind == OnFootInputKind::Post) return input.playing && BoardingContext(input.id) >= 0;
  if (input.result != 1) return false;
  return (input.kind == OnFootInputKind::Parameter && input.id == 570145812u) ||
         (input.kind == OnFootInputKind::State &&
          (input.id == odyssey::kStMainGameflow || input.id == odyssey::kStOnFootLocation));
}
static void Enqueue(const OnFootInput& input) noexcept {
  if (!accepting.load(std::memory_order_acquire)) {
    if (faulted.load(std::memory_order_acquire)) dropped.fetch_add(1,std::memory_order_relaxed);
    return;
  }
  const bool sco_relevant = sco_configured.load(std::memory_order_relaxed) &&
                            ScoHaptics::Observes(input.kind, input.id);
  const bool ship_global = (ship_configured.load(std::memory_order_relaxed) ||
                            routing::seat_enabled.load(std::memory_order_relaxed)) &&
                           (input.object == UINT64_MAX || input.kind == OnFootInputKind::State) &&
                           ShipWeaponHaptics::Observes(input.kind, input.id);
  const bool telemetry_relevant = telemetry_sink.load(std::memory_order_acquire) != nullptr &&
                                  TelemetryRelevant(input);
  if (!input.ship.tracked && !ship_global && !sco_relevant && !telemetry_relevant &&
      !onfoot_configured.load(std::memory_order_relaxed) &&
      !((routing::track_motors.load(std::memory_order_relaxed) || routing::enabled.load(std::memory_order_relaxed)) && RoutingContextRelevant(input))) return;
  const auto admitted = activity.load(std::memory_order_acquire);
  const auto sco_admitted = sco_activity.load(std::memory_order_acquire);
  auto position = write_position.load(std::memory_order_relaxed);
  for (unsigned attempt = 0; attempt < 16; ++attempt) {
    auto& slot = queue[position % kCapacity];
    const auto difference = static_cast<std::intptr_t>(slot.sequence.load(std::memory_order_acquire)) - static_cast<std::intptr_t>(position);
    if (difference == 0) {
      if (write_position.compare_exchange_weak(position,position+1,std::memory_order_relaxed)) {
        slot.input = input;
        if (input.ship.tracked) {
          // Check overlap after reserving queue order. A later overlapping
          // call either already invalidated this record, or queues behind it.
          auto& stripe = ShipCalls(input.object);
          const auto latest = stripe.in_flight.load(std::memory_order_acquire) >> 32;
          slot.input.ship.overlapping |= input.ship.generation != latest;
          stripe.queued.fetch_add(1,std::memory_order_release);
        }
        slot.activity = admitted;
        slot.sco_activity = sco_admitted;
        slot.sequence.store(position+1,std::memory_order_release);
        queued.fetch_add(1,std::memory_order_relaxed); return;
      }
    } else if (difference < 0) break;
    else position = write_position.load(std::memory_order_relaxed);
  }
  dropped.fetch_add(1,std::memory_order_release);
  faulted.store(true,std::memory_order_release);
  accepting.store(false,std::memory_order_release);
}
void QueueOnFootInput(const OnFootInput& input) noexcept {
  Enqueue(input);
  // Leave the stripe after publication. A later isolated call can never
  // overtake the native result or lifecycle record of an earlier one.
  if (input.ship.tracked) {
    auto& stripe = ShipCalls(input.object);
    stripe.in_flight.fetch_sub(1,std::memory_order_acq_rel);
    if (input.ship.owns_gate) ship_gate.unlock();
  }
}
bool ShipMotionAdmissionOpen(std::uint64_t object) noexcept {
  return !ShipMotionClosed() && ship_strength > 0 &&
         (ship_activity.load(std::memory_order_acquire) & 1) && !ShipCallPending(object);
}
void SetOnFootFeedbackStrength(float value) noexcept { strength = HapticUnit(value); }
void SetShipWeaponFeedbackStrength(float value) noexcept {
  const auto next = HapticUnit(value);
  if ((ship_strength > 0) != (next > 0)) {
    ship_activity.fetch_add(2,std::memory_order_acq_rel);
    if (!next) ship_engine.SetActive(false);
  }
  ship_strength = next;
}
void SetScoFeedbackStrength(float value) noexcept {
  const auto next = HapticUnit(value);
  if ((sco_strength > 0) != (next > 0)) {
    sco_activity.fetch_add(2,std::memory_order_acq_rel);
    if (!next) sco_engine.SetActive(false);
  }
  sco_strength = next;
}
void SetOnFootTelemetrySink(OnFootTelemetrySink sink) noexcept {
  telemetry_sink.store(sink, std::memory_order_release);
}
void SetOnFootTriggerRouting(const TriggerRouting& routing) noexcept {
  trigger_routing_mask.store(routing.ToMask(), std::memory_order_release);
}
void ApplyHapticsConfig(const HapticsConfig& config) noexcept {
  use_config_masters = true;
  onfoot_configured.store(config.AnyOnFootEngineEnabled() || routing::seat_enabled || routing::HasOverrides(),std::memory_order_relaxed);
  const bool overrides = routing::HasOverrides();
  sco_configured.store(config.sco_enabled || overrides,std::memory_order_relaxed);
  ship_configured.store(config.ship_combat_enabled || overrides,std::memory_order_relaxed);
  ship_engine.SetNativeMotionScaling(config.ship_combat_enabled);
  space_controller_enabled = config.space_enabled && config.space_strength > 0.0f;
  flight_dynamics_scale = config.onfoot_scales.flight_dynamics;
  dynamics_gain = config.EffectiveOnFootScales().space_group_scale * flight_dynamics_scale;
  const auto main = config.native.EffectiveMainScale();
  boost_gain = space_controller_enabled ? main * config.native.Category(NativeMotionCategory::ShipEnginesAndModules) : 0.0f;
  travel_gain = space_controller_enabled ? main * config.native.Category(NativeMotionCategory::FsdAndSupercruise) : 0.0f;
  impact_gain = space_controller_enabled ? main * config.native.Category(NativeMotionCategory::ShipImpacts) : 0.0f;
  srv_contact_gain = config.EffectiveOnFootScales().srv_group_scale * main * config.native.Category(NativeMotionCategory::Srv);
  engine.SetScales(config.EffectiveOnFootScales());
  ship_engine.SetScales(config.EffectiveShipWeaponScales());
  sco_engine.SetScales(config.EffectiveScoScales());
  SetOnFootFeedbackStrength(config.onfoot_enabled ? config.onfoot_strength : 0.0f);
  SetShipWeaponFeedbackStrength(config.ship_combat_enabled ? config.ship_combat_strength : 0.0f);
  SetScoFeedbackStrength(config.sco_enabled ? config.sco_strength : 0.0f);
}
static void ObserveContext(const OnFootInput& input) {
  using namespace routing;
  int next = context;
  if (input.kind == OnFootInputKind::Parameter && input.result == 1 && input.id == 570145812u) {
    if (input.value == 0) next = 2;
    if (input.value == 1) next = 1;
    if (input.value == 2) next = 0;
  } else if (input.kind == OnFootInputKind::State && input.result == 1) {
    if (input.id == odyssey::kStMainGameflow) {
      if (input.state == odyssey::kStMainGameflowGame) paused = false;
      else if (odyssey::IsCameraMuteTrackedState(input.id,input.state) ||
               input.state == odyssey::kStMainGameflowPause) paused = true;
      if (input.state == odyssey::kStMainGameflowMenu) next = -1;
    } else if (input.id == odyssey::kStOnFootLocation && input.state) {
      if (input.state != odyssey::kStNotOnFoot) next = 2;
      else if (context == 2) next = -1;
    }
  } else if (input.kind == OnFootInputKind::Post && input.playing) {
    const int boarding = BoardingContext(input.id);
    if (boarding >= 0) next = boarding;
  }
  context = next;
}

void TickOnFootFeedback(bool ready, std::uint64_t now, HapticFrame travel, bool ship_ready, bool sco_ready, bool seat_ready) noexcept {
  const bool input_ready = ready;
  const bool input_ship_ready = ship_ready;
  const bool input_sco_ready = sco_ready;
  const bool track_seat = routing::seat_enabled.load();
  bool seat = track_seat && seat_ready && input_ready && !routing::paused;
  routing::seat_effects = {};
  routing::sources={};
  auto* sources=routing::HasOverrides() ? &routing::sources : nullptr;
  routing::supplemental = {};
  auto& trace = routing::trace;
  trace.travel = trace.dynamics = 0;
  trace.expires = 0;
  trace.phase = "idle";
  if (trace.enabled) for (auto& stick:trace.sticks) stick={};
  if (!input_ready || routing::paused) motion = {};
  else if (!motion.since) motion.since = now;
  seat_weapons.SetActive(seat && routing::context == 0);
  seat_sco.SetActive(seat && routing::context == 0);
  for (auto& frame : routing::categories) frame = {};
  if (!configured.load(std::memory_order_acquire)) {
    XInputOutputSetOnFootFrame(travel,HapticNonzero(travel));
    return;
  }
  if (dropped.load(std::memory_order_acquire)) faulted.store(true,std::memory_order_release);
  const bool available = accepting.load(std::memory_order_acquire) && !faulted.load(std::memory_order_acquire);
  const bool track_onfoot = onfoot_configured.load(std::memory_order_relaxed);
  const auto sink = telemetry_sink.load(std::memory_order_acquire);
  const bool track_telemetry = sink != nullptr;
  const bool track_sco = sco_configured.load(std::memory_order_relaxed);
  const bool track_ship = ship_configured.load(std::memory_order_relaxed);
  const bool ship_levels=ship_strength>0 || sources;
  const bool sco_levels=sco_strength>0 || sources;
  ready = ready && available && track_onfoot && !routing::paused;
  ship_ready = ship_ready && available && track_ship && ship_levels && !routing::paused;
  sco_ready = sco_ready && available && track_sco && sco_levels && !routing::paused;
  auto current_activity = SetActivity(activity,ready);
  auto current_ship_activity = SetActivity(ship_activity,ship_ready);
  auto current_sco_activity = SetActivity(sco_activity,sco_ready);
  const auto pre_unpause_activity = current_activity;
  const auto pre_unpause_ship_activity = current_ship_activity;
  const auto pre_unpause_sco_activity = current_sco_activity;
  bool unpaused_this_tick = false;
  engine.SetActive(ready);
  engine.SetTriggerRouting(TriggerRouting::FromMask(trigger_routing_mask.load(std::memory_order_acquire)));
  ship_engine.SetActive(ship_ready);
  sco_engine.SetActive(sco_ready);
  OnFootInput input{}; std::uint64_t admitted = 0, sco_admitted = 0;
  for (std::size_t consumed = 0; consumed < kCapacity && !dropped.load(std::memory_order_acquire) &&
       Pop(input,admitted,sco_admitted); ++consumed) {
    const int previous = routing::context;
    const bool was_paused = routing::paused;
    ObserveContext(input);
    if (previous != routing::context || was_paused != routing::paused || routing::paused) {
      motion = {};
      motion.since = input.milliseconds;
      if (was_paused != routing::paused) {
        ready = input_ready && available && track_onfoot && !routing::paused;
        ship_ready = input_ship_ready && available && track_ship && ship_levels && !routing::paused;
        sco_ready = input_sco_ready && available && track_sco && sco_levels && !routing::paused;
        current_activity = SetActivity(activity, ready);
        current_ship_activity = SetActivity(ship_activity, ship_ready);
        current_sco_activity = SetActivity(sco_activity, sco_ready);
        engine.SetActive(ready);
        ship_engine.SetActive(ship_ready);
        sco_engine.SetActive(sco_ready);
        unpaused_this_tick = was_paused && !routing::paused;
      }
      seat = track_seat && seat_ready && input_ready && !routing::paused;
      seat_weapons.SetActive(seat && routing::context == 0);
      seat_sco.SetActive(seat && routing::context == 0);
    }
    const bool act_ok = admitted == current_activity || (unpaused_this_tick && admitted == pre_unpause_activity);
    const bool ship_act_ok = input.ship.activity == current_ship_activity ||
                             (unpaused_this_tick && input.ship.activity == pre_unpause_ship_activity);
    const bool sco_act_ok = sco_admitted == current_sco_activity ||
                            (unpaused_this_tick && sco_admitted == pre_unpause_sco_activity);
    const bool vehicle_cue = ready && act_ok && !routing::paused &&
                             input.milliseconds >= motion.since && routing::context >= 0;
    bool trace_relevant = false;
    if (vehicle_cue) {
      if (routing::context == 0 && input.kind == OnFootInputKind::Parameter && input.result == 1 &&
          std::isfinite(input.value)) {
        const auto t = input.milliseconds;
        switch (input.id) {
          case 617468459u: case 1411114275u: // Local charge RTPCs can use different scales.
          case 4016730644u: case 1427199980u: {
            if (!engine.AllowVehicleCue(input.object)) break;
            const bool countdown = input.id == 4016730644u || input.id == 1427199980u;
            const bool cruise = input.id == 1411114275u || input.id == 1427199980u;
            auto& sample = (countdown ? motion.spool.countdown : motion.spool.charge)[cruise];
            if (input.value <= 0) sample = {};
            else {
              const bool changed = countdown ? input.value != sample.last : input.value > sample.last;
              if ((changed || (!countdown && input.value == sample.last)) &&
                  (!motion.jump || t > motion.jump+1200) && (!motion.last_exit || t > motion.last_exit+1200)) {
                if (changed) sample.limit = t + (countdown ? 1100 : 20000);
                sample.until = std::min(sample.limit,t+(countdown ? 1100 : 200));
                trace_relevant = true;
              }
              sample.last = input.value;
            }
            break;
          }
        }
        // The self RTPCs have different units. Use changes only, never steady gravity.
        constexpr std::uint32_t ids[]{2768911319u,2658624464u,3034663837u,3353101338u,1587172898u};
        for (unsigned i = 0; i < std::size(ids); ++i) {
          if (input.id != ids[i]) continue;
          if (!engine.AllowVehicleCue(input.object)) break;
          auto& last = motion.previous[i];
          if (i != 0 && i != 3 && std::fabs(input.value) > 2.0f) motion.percent_scale |= 1u << i;
          const float range = (i == 0 || i == 3) ? 10.f : (motion.percent_scale & (1u << i)) ? 100.f : 1.f;
          const float delta = HapticUnit(std::fabs(input.value-last)/range);
          if ((motion.seen & (1u << i)) && delta > .05f) {
            const float active_change = motion.dynamics && input.milliseconds >= motion.dynamics &&
                input.milliseconds - motion.dynamics < 160
                ? motion.change * (1.0f - (input.milliseconds - motion.dynamics) / 160.0f) : 0.0f;
            if (delta >= active_change) {
              motion.change = delta;
              motion.dynamics = input.milliseconds;
              trace_relevant = true;
            }
          }
          motion.seen |= 1u << i;
          last = input.value;
          break;
        }
      }
      if (VehicleImpact(input) == routing::context && engine.AllowVehicleCue(input.object)) {
        motion.impact = input.milliseconds;
        motion.collision = true;
        motion.native_contact = false;
        trace_relevant = true;
      }
      if (routing::context == 0 && input.kind == OnFootInputKind::Post && input.playing) {
        if (ShipBoostStart(input.id) && engine.LocalShipEmitter(input.object)) {
          motion.boost = input.milliseconds;
          motion.boost_window_until = input.milliseconds + 3500;
          motion.boost_engines_seen = false;
          trace_relevant = true;
        }
        // Local FSD transitions also provide a fallback when no Motion voice reaches the grips.
        switch (input.id) {
          case 3653161438u: // supercruise_jump
          case 676814074u: // hyperdrive_jump_internal
          case odyssey::kEvHyperdriveJump:
            if (engine.AllowVehicleCue(input.object)) {
              motion.boost = motion.drop = motion.last_exit = motion.boost_window_until = 0;
              motion.boost_engines_seen = false;
              motion.jump_bridge = input.milliseconds < motion.spool.Countdown() ? .3f :
                                   input.milliseconds < motion.spool.Charging() ? .16f : 0.f;
              motion.spool.Stop();
              motion.jump = input.milliseconds;
              trace_relevant = true;
            }
            break;
          case 1361975294u: case 3669379673u: case 4285165709u: // Supercruise exit
          case 1683990792u: case 279486371u: case 3428583486u: // Hyperspace exit
          case odyssey::kEvSupercruiseManualExit:
            if (engine.AllowVehicleCue(input.object)) {
              motion.spool.Stop();
              motion.boost = motion.jump = motion.dynamics = motion.boost_window_until = 0;
              motion.boost_engines_seen = false;
              motion.seen = 0;
              if (motion.paired == NativeMotionCategory::FsdAndSupercruise)
                motion.grip_until = std::min(motion.grip_until,input.milliseconds+1000);
              if (!motion.last_exit || input.milliseconds >= motion.last_exit + 1200) {
                motion.last_exit = input.milliseconds;
                motion.drop = motion.last_travel && input.milliseconds <= motion.last_travel + 200 ? 0 : input.milliseconds;
              }
              trace_relevant = true;
            }
            break;
          case 367594288u: // hyperdrive_cancel_internal
            if (engine.AllowVehicleCue(input.object)) {
              motion.spool.Stop();
              motion.jump = motion.drop = motion.grip_until = motion.boost_window_until = 0;
              motion.last_exit = input.milliseconds;
              trace.phase="cancel";
              motion.boost_engines_seen = false;
              trace_relevant = true;
            }
            break;
        }
        // Primary Motherlode shockwaves only. Flybys and countdown sounds are separate events.
        switch (input.id) {
          case 2790721491u: case 1629721711u: case 1697057251u: case 798175562u:
            if (engine.AllowVehicleCue(input.object) && input.distance >= 0 && input.distance < 4500) {
              motion.detonation = input.milliseconds;
              motion.blast = 1.0f - input.distance / 4500.0f;
              trace_relevant = true;
            }
            break;
        }
      }
      if (routing::context == 1 && input.kind == OnFootInputKind::Parameter && input.result == 1 &&
          input.id == odyssey::kRtpcSrvWheelsOnGround && input.value >= 0 && input.value <= 6 &&
          engine.AllowVehicleCue(input.object)) {
        if (motion.wheel_owner != input.object) {
          motion.wheel_owner = input.object;
          motion.wheels = -1;
        }
        const int wheels = static_cast<int>(input.value);
        if (motion.wheels == 0 && wheels > 0) { motion.collision=false; motion.native_contact=false; motion.impact = input.milliseconds; trace_relevant = true; }
        else if (motion.wheels > 0 && wheels > 0 && wheels != motion.wheels) { motion.suspension = input.milliseconds; trace_relevant = true; }
        motion.wheels = wheels;
      }
      if (input.kind == OnFootInputKind::Parameter && input.result == 1 && std::fabs(input.value) > 0.0f &&
          (input.id == odyssey::kRtpcSrvTriggerThruster ||
           input.id == odyssey::kRtpcSrvPitchThruster ||
           input.id == odyssey::kRtpcSrvRollThruster)) {
        trace_relevant = true;
      }
    }
    if (trace.enabled && (trace_relevant || (input.ship.tracked && input.kind==OnFootInputKind::Post) ||
        (input.kind == OnFootInputKind::State && input.result == 1 &&
         (input.id == odyssey::kStMainGameflow || input.id == odyssey::kStOnFootLocation ||
          input.id == odyssey::kStPlayerVesselShutdown)) ||
        (input.kind == OnFootInputKind::Switch && input.result == 1 &&
         (input.id == odyssey::kSwScoBoost || input.id == odyssey::kSwDockStatus)))) {
      trace.event = input.id;
      trace.time = input.milliseconds;
    }
    if (track_onfoot && input.kind != OnFootInputKind::StopPlayedEvent) {
      const auto accepted_before = engine.Stats().accepted;
      engine.Accept(input, ready && act_ok && !routing::paused);
      if (trace.enabled && engine.Stats().accepted != accepted_before) {
        trace.event = input.id;
        trace.time = input.milliseconds;
      }
      if (track_telemetry && input.kind == OnFootInputKind::Post) {
        sink(engine.ClassifyPostForTelemetry(input));
      }
    } else if (track_telemetry && input.kind != OnFootInputKind::StopPlayedEvent) {
      if (input.kind == OnFootInputKind::Post) {
        sink(engine.ClassifyPostForTelemetry(input));
      } else {
        engine.AcceptTelemetryMetadata(input);
      }
    }
    if (track_seat) {
      const bool permitted = seat && vehicle_cue && routing::context == 0;
      if (input.ship.tracked ||
          ((input.object == UINT64_MAX || input.kind == OnFootInputKind::State) &&
           ShipWeaponHaptics::Observes(input.kind, input.id)))
        seat_weapons.Accept(input, permitted, input.ship.overlapping);
      if (ScoHaptics::Observes(input.kind,input.id)) seat_sco.Accept(input, permitted);
    }
    if (track_sco && ScoHaptics::Observes(input.kind,input.id))
      sco_engine.Accept(input,sco_ready && sco_act_ok && !routing::paused);
    if (input.ship.tracked) {
      if (track_ship)
        ship_engine.Accept(input,ship_ready && ship_act_ok && !routing::paused,input.ship.overlapping);
      ShipCalls(input.object).queued.fetch_sub(1,std::memory_order_release);
    } else if (track_ship &&
               (input.object == UINT64_MAX || input.kind == OnFootInputKind::State) &&
               ShipWeaponHaptics::Observes(input.kind, input.id)) {
      ship_engine.Accept(input, ship_ready && !routing::paused, false);
    }
    processed.fetch_add(1,std::memory_order_relaxed);
  }
  if (routing::paused) {
    ready = ship_ready = sco_ready = seat = false;
    motion = {};
  }
  if (dropped.load(std::memory_order_acquire)) {
    faulted.store(true,std::memory_order_release); accepting.store(false,std::memory_order_release);
    ready = ship_ready = sco_ready = seat = false;
  }
  const auto policy = engine.Stats();
  accepted.store(policy.accepted); rejected.store(policy.rejected); duplicate_cues.store(policy.duplicate_cues);
  expired_holds.store(policy.expired_holds); actor_overflows.store(policy.actor_overflows);
  if (policy.actor_overflows || (track_ship && ship_engine.Overflowed())) {
    faulted.store(true); accepting.store(false); ready = ship_ready = sco_ready = seat = false;
  }
  if (!ready) { SetActivity(activity,false); engine.SetActive(false); }
  if (!ship_ready) { SetActivity(ship_activity,false); ship_engine.SetActive(false); }
  if (!sco_ready) { SetActivity(sco_activity,false); sco_engine.SetActive(false); }
  if (!seat) { seat_weapons.SetActive(false); seat_sco.SetActive(false); }
  if (ship_ready && post_ship_motion) {
    const auto dispatch = ship_engine.DispatchMotion(now,&PostShipMotion,&ShipCallPending);
    if (dispatch.posted) ship_motion_posts.fetch_add(dispatch.posted,std::memory_order_relaxed);
    if (dispatch.rejected) ship_motion_rejected.fetch_add(dispatch.rejected,std::memory_order_relaxed);
  }
  if (faulted.load(std::memory_order_acquire) || dropped.load(std::memory_order_acquire)) {
    ready = ship_ready = sco_ready = seat = false;
    routing::paused = false;
    motion = {};
    SetActivity(activity,false); SetActivity(ship_activity,false); SetActivity(sco_activity,false);
    engine.SetActive(false); ship_engine.SetActive(false); sco_engine.SetActive(false);
    seat_weapons.SetActive(false); seat_sco.SetActive(false);
  }
  // A ship voice with unresolved calls can have a release in flight. Other
  // emitters remain audible after the completed results have been drained.
  routing::seat_effects.since = motion.since;
  const auto onfoot_frame = use_config_masters ?
      engine.Sample(now, routing::enabled.load() ? routing::categories : nullptr,
                    seat || trace.enabled ? &routing::seat_effects : nullptr,sources) : HapticScale(engine.Sample(now,nullptr,nullptr,sources),strength);
  const auto ship_frame = ship_ready ?
      (use_config_masters ? ship_engine.Sample(now,&ShipCallPending,nullptr,sources)
                          : HapticScale(ship_engine.Sample(now,&ShipCallPending,nullptr,sources),ship_strength)) : HapticFrame{};
  HapticFrame raw_sco{};
  const auto sco_frame = sco_ready ?
      (use_config_masters ? sco_engine.Sample(now,&raw_sco)
                          : HapticScale(sco_engine.Sample(now,&raw_sco),sco_strength)) : HapticFrame{};
  HapticFrame movement{}, impact{};
  if (ready && !routing::paused) {
    auto& effects = routing::seat_effects;
    const auto decay = [now](std::uint64_t start, unsigned duration) {
      return start && now >= start && now-start < duration ? 1.0f-(now-start)/static_cast<float>(duration) : 0.0f;
    };
    const auto fallback_decay = [now](std::uint64_t start, unsigned active_ms, unsigned grace = 40) {
      return start && now >= start + grace && now - start - grace < active_ms
          ? 1.0f - (now - start - grace) / static_cast<float>(active_ms) : 0.0f;
    };
    auto grip = routing::seat_grip.Read(now,motion.since);
    const auto onset = routing::seat_onset.Take(now,motion.since);
    const float current_grip=grip;
    const bool retrigger=onset>0 && onset<=motion.previous_grip;
    grip=std::max(grip,onset);
    const bool rising = grip > motion.previous_grip || retrigger;
    motion.previous_grip=current_grip;
    const auto grip_time = routing::seat_grip.Time();
    if (!grip && motion.had_grip)
      motion.last_stop = (grip_time >= motion.since && grip_time <= now) ? grip_time + 1 : now;
    // Keep voices from the same Wwise buffer together, but retire earlier
    // tags when a different voice takes over without an intervening stop.
    const auto latest=std::max({routing::seat_engine.Time(),routing::seat_weapon.Time(),routing::seat_impact.Time(),
        routing::seat_travel.Time(),routing::seat_environment.Time(),routing::docking.Time(),routing::touchdown.Time(),
        routing::seat_srv.Time(),routing::seat_jets.Time(),routing::srv_shield.Time(),routing::srv_equipment.Time()});
    const auto pulse_since = std::max(motion.last_stop,motion.since);
    const auto since = latest>25 && latest<=now+20 ? std::max(pulse_since,latest-25) : pulse_since;
    effects.separated=true;
    const auto tag=[&](fx::Kind kind,const routing::NativePeak& peak,float level) {
      if (!sources && !seat) return;
      const auto cutoff = kind==fx::Weapons || kind==fx::Hull ? pulse_since : since;
      HapticFrame raw{peak.low.Read(now,cutoff),peak.high.Read(now,cutoff)};
      HapticFrame normal{};
      if (level) {
        if (!HapticNonzero(raw)) normal=raw={level,level};
        else normal={peak.scaled_low.Read(now,cutoff),peak.scaled_high.Read(now,cutoff)};
      } else {
        raw={peak.muted_low.Read(now,motion.since,35),peak.muted_high.Read(now,motion.since,35)};
      }
      effects.raw[kind]=std::max({effects.raw[kind],raw.low,raw.high});
      if (sources) sources->Add(0,kind,normal,raw);
    };
    if (routing::context == 0) {
      if (seat && !seat_weapons.Overflowed()) seat_weapons.Sample(now,&ShipCallPending,&effects);
      const auto weapon_time = routing::seat_weapon.Time();
      float attack = grip ? routing::seat_weapon.Take(now,pulse_since) : 0.f;
      // Follow the pad until its next Wwise buffer, which can span a whole tick. A tick can also
      // land between a weapon voice and the submission that carries it.
      if (attack) {
        motion.weapon_buffer = attack;
        motion.weapon_seen = weapon_time;
        motion.weapon_early = grip_time < weapon_time;
      } else if (grip && motion.weapon_seen >= pulse_since && (motion.weapon_early || grip_time < motion.weapon_seen+5)) {
        attack = motion.weapon_buffer;
        motion.weapon_early = false;
      }
      auto engines = std::min(grip,routing::seat_engine.Read(now,since));
      auto travel_level = std::min(grip,routing::seat_travel.Read(now,since));
      auto collision = std::min(grip,routing::seat_impact.Read(now,pulse_since,60));
      const auto dock=std::min(grip,routing::docking.Read(now,since));
      const auto ambient=std::min(grip,routing::seat_environment.Read(now,since));
      effects.touchdown=std::min(grip,routing::touchdown.Read(now,since));
      const auto environment=std::max({dock,ambient,effects.touchdown});
      if (!grip || engines || travel_level || collision || environment || grip>current_grip || retrigger)
        motion.weapon_until = 0;
      if (attack && !engines && !travel_level && !collision && !environment && grip==current_grip && rising) {
        motion.weapon_level = attack;
        motion.weapon_until = now+150;
      }
      const auto weapon = std::min(grip,std::max(attack,now<motion.weapon_until ? motion.weapon_level : 0.f));
      effects.weapons = std::max(effects.weapons,weapon);
      // Some sinks lack Motion source IDs. Only follow a new grip that coincides
      // with a local cue, and never carry it across a stop or another category.
      if (!grip || engines || travel_level || collision || weapon || environment) motion.grip_until = 0;
      else if (!motion.had_grip || rising) {
        const auto recent = [now](std::uint64_t cue) { return cue && now >= cue && now-cue < 150; };
        if (recent(motion.jump) || recent(motion.drop)) {
          motion.paired = NativeMotionCategory::FsdAndSupercruise;
          motion.grip_until = now + (recent(motion.jump) ? 45000 : 1000);
        } else if (recent(motion.boost)) {
          motion.paired = NativeMotionCategory::ShipEnginesAndModules;
          motion.grip_until = now + 5000;
        } else if (recent(motion.impact)) {
          motion.paired = NativeMotionCategory::ShipImpacts;
          motion.grip_until = now + 500;
        }
      }
      if (now < motion.grip_until) {
        if (motion.paired == NativeMotionCategory::FsdAndSupercruise) travel_level = grip;
        if (motion.paired == NativeMotionCategory::ShipEnginesAndModules) engines = grip;
        if (motion.paired == NativeMotionCategory::ShipImpacts) collision = grip;
      }
      if (motion.boost_window_until && now >= motion.boost_window_until) {
        motion.boost_window_until = 0;
        motion.boost_engines_seen = false;
      }
      // Once native Motion takes over, a zero grip must end the cue on every output.
      if (engines > 0) {
        motion.boost = motion.dynamics = 0;
        if (motion.boost_window_until) motion.boost_engines_seen = true;
      } else if (motion.boost_engines_seen) {
        motion.boost_window_until = 0;
        motion.boost_engines_seen = false;
      }
      if (travel_level > 0) {
        motion.spool.Stop();
        motion.last_travel = now;
        motion.jump = motion.drop = motion.dynamics = 0;
      }
      if (collision > 0) motion.impact = 0;
      const bool native_boost = engines > 0 && now < motion.boost_window_until;
      const float boost = .6f*fallback_decay(motion.boost,1200);
      const float charging = travel_level ? 0.f : now<motion.spool.Countdown() ? .3f : now<motion.spool.Charging() ? .16f : 0.f;
      const float bridge = motion.jump && now < motion.jump+40 ? motion.jump_bridge : 0.f;
      const float transition = std::max({charging,bridge,.7f*fallback_decay(motion.jump,1000), .85f*fallback_decay(motion.drop,150)});
      const float hit = .9f*fallback_decay(motion.impact,100);
      const float dynamics_raw = .32f*motion.change*decay(motion.dynamics,160);
      const float dynamics_pad = HapticUnit(dynamics_raw * dynamics_gain);
      const float dynamics_seat = HapticUnit(dynamics_raw * flight_dynamics_scale);
      if (space_controller_enabled) {
        const float force = HapticUnit(std::max({boost*boost_gain,transition*travel_gain,dynamics_pad}));
        movement = {force,force*.45f};
        impact = {HapticUnit(hit*impact_gain),HapticUnit(hit*impact_gain*.8f)};
      }
      if (sources) {
        const auto move=[&](fx::Kind kind,float raw,float gain) {
          const auto f=HapticUnit(raw*gain);
          sources->Add(1,kind,{f,f*.45f},{raw,raw*.45f});
        };
        move(fx::Boost,boost,boost_gain);
        move(fx::Travel,transition,travel_gain);
        move(fx::Acceleration,dynamics_raw,space_controller_enabled ? dynamics_gain : 0.f);
        sources->Add(3,fx::Hull,impact,{hit,hit*.8f});
      }
      tag(now<motion.boost_window_until ? fx::Boost : fx::Engines,routing::seat_engine,engines);
      tag(fx::Travel,routing::seat_travel,travel_level);
      tag(fx::Hull,routing::seat_impact,collision);
      tag(fx::Weapons,routing::seat_weapon,weapon);
      tag(fx::Other,routing::seat_environment,ambient);
      tag(fx::Other,routing::docking,dock);
      tag(fx::Landing,routing::touchdown,effects.touchdown);
      if (travel_level) trace.phase="travel";
      else if (charging) trace.phase=now<motion.spool.Countdown() ? "countdown" : "charge";
      else if (motion.jump && now<motion.jump+1040) trace.phase="departure";
      else if (motion.drop && now<motion.drop+190) trace.phase="arrival";
      trace.travel = std::max(travel_level,transition);
      trace.dynamics = std::max(dynamics_pad, dynamics_seat);
      if (trace.enabled) {
        trace.expires = std::max({motion.spool.Charging(),motion.spool.Countdown(),motion.grip_until, boost ? motion.boost+1240 : 0, hit ? motion.impact+140 : 0,
                                  dynamics_raw > 0 ? motion.dynamics+160 : 0,
                                  motion.jump && now < motion.jump + 1040 ? motion.jump+1040 : 0,
                                  motion.drop && now < motion.drop + 190 ? motion.drop+190 : 0});
      }
      effects.boost = native_boost ? engines : boost;
      effects.travel = std::max({effects.travel,travel_level,transition});
      effects.sco=seat ? HapticUnit(seat_sco.Sample(now).low) : 0.f;
      effects.propulsion=std::max(effects.engine,native_boost ? 0.f : engines);
      effects.acceleration=dynamics_seat;
      effects.raw[fx::Acceleration]=dynamics_raw;
      effects.environment=std::max(dock,ambient);
      effects.engine_only=std::max({effects.propulsion,effects.sco,dynamics_seat,environment});
      effects.engine = std::max(effects.engine_only,effects.travel);
      effects.shields = HapticUnit(1.6f*effects.impacts);
      effects.impacts = std::max(collision,hit);
      effects.equipment = std::max(effects.equipment,motion.blast*decay(motion.detonation,600));
    } else if (routing::context == 1) {
      trace.expires = engine.ActiveSrvThrustersUntil();
      const auto jets = std::min(grip,routing::seat_jets.Read(now,since));
      const auto srv = std::min(grip,routing::seat_srv.Read(now,since));
      const auto collision = std::min(grip,routing::seat_impact.Read(now,pulse_since,60));
      const auto shield=std::min(grip,routing::srv_shield.Read(now,since));
      const auto equipment=std::min(grip,routing::srv_equipment.Read(now,since));
      effects.srv_shields=std::max(effects.srv_shields,shield);
      effects.rig=std::max(effects.rig,equipment);
      tag(fx::Shields,routing::srv_shield,shield);
      tag(fx::Equipment,routing::srv_equipment,equipment);
      const unsigned grace = motion.collision ? 40 : 0;
      const auto end = motion.impact+grace+160;
      if (!grip || jets || srv || shield || equipment || collision || retrigger) motion.contact_grip=false;
      if (!motion.native_contact && motion.impact && now<end && (collision || (grip && !jets && !srv && !shield && !equipment && (rising || !motion.had_grip)))) {
        motion.native_contact=true;
        motion.contact_grip=!collision;
      }
      const float bump=.8f*fallback_decay(motion.impact,160,grace);
      const float suspension=.25f*decay(motion.suspension,100);
      const float contact=std::max(bump,suspension);
      const auto contact_kind=motion.collision ? fx::Hull : fx::Landing;
      if (!motion.native_contact || now>=end) {
        const float force=HapticUnit(contact*srv_contact_gain);
        impact={force,force*.65f};
        if (sources) {
          const auto add=[&](fx::Kind kind,float raw) {
            const auto f=HapticUnit(raw*srv_contact_gain);
            sources->Add(3,kind,{f,f*.65f},{raw,raw*.65f});
          };
          add(contact_kind,bump);
          add(fx::Movement,suspension);
        }
      }
      const float native = motion.native_contact && motion.contact_grip && now<end+1000 ? grip : 0.f;
      const auto kind=motion.native_contact && motion.impact ? contact_kind : fx::Hull;
      tag(fx::Movement,routing::seat_jets,jets);
      tag(fx::Movement,routing::seat_srv,srv);
      tag(kind,routing::seat_impact,std::max(collision,native));
      const bool fallback=!motion.native_contact || now>=end;
      effects.srv_motion=std::max({effects.srv_motion,jets,srv,fallback ? suspension : 0.f});
      (kind==fx::Landing ? effects.touchdown : effects.srv_collision)=std::max(collision,native);
      if (fallback) {
        auto& contact_level=motion.collision ? effects.srv_collision : effects.touchdown;
        contact_level=std::max(contact_level,bump);
      }
      effects.srv=std::max({effects.srv,effects.srv_motion,effects.touchdown,effects.srv_collision,shield,equipment});
      if (!grip && now>=end) motion.native_contact=false;
      if (contact) trace.expires=std::max({trace.expires,end,motion.suspension+100});
    }
    motion.had_grip = grip > 0;
  }
  if (trace.enabled) trace.expired_holds = engine.Stats().expired_holds;
  if (sources) {
    sources->Add(1,fx::Travel,sco_frame,raw_sco);
    sources->Add(4,fx::Travel,travel,travel);
  }
  routing::categories[0] = HapticMaximum(routing::categories[0], HapticMaximum(sco_frame,movement));
  routing::categories[2] = HapticMaximum(routing::categories[2], impact);
  routing::categories[1] = HapticMaximum(routing::categories[1], ship_frame);
  routing::categories[3] = HapticMaximum(routing::categories[3], travel);
  const auto frame = HapticMaximum(HapticMaximum(onfoot_frame,ship_frame),
                                   HapticMaximum(sco_frame,HapticMaximum(movement,impact)));
  if (HapticNonzero(frame)) output_frames.fetch_add(1,std::memory_order_relaxed);
  routing::supplemental=HapticMaximum(frame,travel);
  XInputOutputSetOnFootFrame(routing::supplemental, ready || ship_ready || sco_ready || HapticNonzero(travel));
  active.store(ready,std::memory_order_release);
  ship_active.store(ship_ready,std::memory_order_release);
  sco_active.store(sco_ready,std::memory_order_release);
}
bool StopOnFootFeedback() noexcept {
  accepting.store(false,std::memory_order_release); active.store(false,std::memory_order_release);
  ship_active.store(false,std::memory_order_release);
  sco_active.store(false,std::memory_order_release);
  SetActivity(activity,false);
  SetActivity(ship_activity,false);
  SetActivity(sco_activity,false);
  // Called on the policy worker after sources are detached. Storage remains
  // resident so an already-entered callback can safely observe accepting=false.
  engine.SetActive(false); ship_engine.SetActive(false); ship_engine.ResetShipSize(); sco_engine.SetActive(false); sco_engine.Reset();
  seat_weapons.SetActive(false); seat_weapons.ResetShipSize(); seat_sco.SetActive(false); seat_sco.Reset();
  motion = {};
  routing::paused = false;
  XInputOutputSetOnFootFrame({},false);
  return !cancel_ship_motion || cancel_ship_motion(0);
}
void ResetOnFootFeedback() noexcept {
  StopOnFootFeedback();
  configured.store(false, std::memory_order_release);
  faulted.store(false, std::memory_order_release);
  onfoot_configured.store(false, std::memory_order_release);
  ship_configured.store(false, std::memory_order_release);
  sco_configured.store(false, std::memory_order_release);
  write_position.store(0, std::memory_order_relaxed);
  read_position = 0;
  for (std::size_t i = 0; i < queue.size(); ++i) queue[i].sequence.store(i, std::memory_order_relaxed);
  for (auto& stripe : ship_calls) {
    stripe.in_flight.store(0, std::memory_order_relaxed);
    stripe.queued.store(0, std::memory_order_relaxed);
  }
  queued.store(0, std::memory_order_relaxed);
  dropped.store(0, std::memory_order_relaxed);
  processed.store(0, std::memory_order_relaxed);
  accepted.store(0, std::memory_order_relaxed);
  rejected.store(0, std::memory_order_relaxed);
  duplicate_cues.store(0, std::memory_order_relaxed);
  expired_holds.store(0, std::memory_order_relaxed);
  actor_overflows.store(0, std::memory_order_relaxed);
  output_frames.store(0, std::memory_order_relaxed);
  ship_motion_posts.store(0, std::memory_order_relaxed);
  ship_motion_rejected.store(0, std::memory_order_relaxed);
  engine = OnFootHaptics{};
  trigger_routing_mask.store(0, std::memory_order_release);
  ship_engine = ShipWeaponHaptics{};
  seat_weapons = ShipWeaponHaptics{};
  seat_sco.Reset();
  sco_engine.Reset();
  motion = {};
  strength = 0.0f;
  ship_strength = 0.0f;
  sco_strength = 0.0f;
  use_config_masters = false;
  space_controller_enabled = false;
  flight_dynamics_scale = 1.0f;
  dynamics_gain = boost_gain = travel_gain = impact_gain = srv_contact_gain = 0;
  post_ship_motion = nullptr;
  cancel_ship_motion = nullptr;
}
OnFootRuntimeStats GetOnFootRuntimeStats() noexcept {
  return {onfoot_configured.load(),active.load(),faulted.load(),queued.load(),processed.load(),dropped.load(),
          accepted.load(),rejected.load(),duplicate_cues.load(),expired_holds.load(),actor_overflows.load(),output_frames.load(),
          ship_configured.load(),ship_active.load(),ship_motion_posts.load(),ship_motion_rejected.load(),
          sco_configured.load(),sco_active.load()};
}
}  // namespace edtrace
