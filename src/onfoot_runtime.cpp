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
ShipWeaponHaptics ship_engine;
ScoHaptics sco_engine;
float strength = 0, ship_strength = 0, sco_strength = 0;
bool use_config_masters = false;
ShipMotionPost post_ship_motion = nullptr;
ShipMotionCancel cancel_ship_motion = nullptr;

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
  if (!accepting.load(std::memory_order_acquire) || !ship_configured.load(std::memory_order_relaxed) ||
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
  const bool ship_global = ship_configured.load(std::memory_order_relaxed) &&
                           input.object == UINT64_MAX &&
                           ShipWeaponHaptics::Observes(input.kind, input.id);
  const bool telemetry_relevant = telemetry_sink.load(std::memory_order_acquire) != nullptr &&
                                  TelemetryRelevant(input);
  if (!input.ship.tracked && !ship_global && !sco_relevant && !telemetry_relevant &&
      !onfoot_configured.load(std::memory_order_relaxed) &&
      !(routing::enabled.load(std::memory_order_relaxed) && RoutingContextRelevant(input))) return;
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

void TickOnFootFeedback(bool ready, std::uint64_t now, HapticFrame travel, bool ship_ready, bool sco_ready) noexcept {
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
  ready = ready && available && track_onfoot;
  ship_ready = ship_ready && available && ship_configured.load(std::memory_order_relaxed) && ship_strength > 0;
  sco_ready = sco_ready && available && track_sco && sco_strength > 0;
  const auto current_activity = SetActivity(activity,ready);
  const auto current_ship_activity = SetActivity(ship_activity,ship_ready);
  const auto current_sco_activity = SetActivity(sco_activity,sco_ready);
  engine.SetActive(ready);
  engine.SetTriggerRouting(TriggerRouting::FromMask(trigger_routing_mask.load(std::memory_order_acquire)));
  ship_engine.SetActive(ship_ready);
  sco_engine.SetActive(sco_ready);
  OnFootInput input{}; std::uint64_t admitted = 0, sco_admitted = 0;
  for (std::size_t consumed = 0; consumed < kCapacity && !dropped.load(std::memory_order_acquire) &&
       Pop(input,admitted,sco_admitted); ++consumed) {
    if (routing::enabled.load()) ObserveContext(input);
    if (track_onfoot && input.kind != OnFootInputKind::StopPlayedEvent) {
      engine.Accept(input, ready && admitted == current_activity);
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
    if (track_sco && ScoHaptics::Observes(input.kind,input.id))
      sco_engine.Accept(input,sco_ready && sco_admitted == current_sco_activity);
    if (input.ship.tracked) {
      ship_engine.Accept(input,ship_ready && input.ship.activity == current_ship_activity,input.ship.overlapping);
      ShipCalls(input.object).queued.fetch_sub(1,std::memory_order_release);
    } else if (ship_configured.load(std::memory_order_relaxed) &&
               input.object == UINT64_MAX &&
               ShipWeaponHaptics::Observes(input.kind, input.id)) {
      ship_engine.Accept(input, ship_ready, false);
    }
    processed.fetch_add(1,std::memory_order_relaxed);
  }
  if (dropped.load(std::memory_order_acquire)) {
    faulted.store(true,std::memory_order_release); accepting.store(false,std::memory_order_release);
    ready = ship_ready = sco_ready = false;
  }
  const auto policy = engine.Stats();
  accepted.store(policy.accepted); rejected.store(policy.rejected); duplicate_cues.store(policy.duplicate_cues);
  expired_holds.store(policy.expired_holds); actor_overflows.store(policy.actor_overflows);
  if (policy.actor_overflows || ship_engine.Overflowed()) {
    faulted.store(true); accepting.store(false); ready = ship_ready = sco_ready = false;
  }
  if (!ready) { SetActivity(activity,false); engine.SetActive(false); }
  if (!ship_ready) { SetActivity(ship_activity,false); ship_engine.SetActive(false); }
  if (!sco_ready) { SetActivity(sco_activity,false); sco_engine.SetActive(false); }
  if (ship_ready && post_ship_motion) {
    const auto dispatch = ship_engine.DispatchMotion(now,&PostShipMotion,&ShipCallPending);
    if (dispatch.posted) ship_motion_posts.fetch_add(dispatch.posted,std::memory_order_relaxed);
    if (dispatch.rejected) ship_motion_rejected.fetch_add(dispatch.rejected,std::memory_order_relaxed);
  }
  if (faulted.load(std::memory_order_acquire) || dropped.load(std::memory_order_acquire)) {
    ready = ship_ready = sco_ready = false;
    SetActivity(activity,false); SetActivity(ship_activity,false); SetActivity(sco_activity,false);
    engine.SetActive(false); ship_engine.SetActive(false); sco_engine.SetActive(false);
  }
  // A ship voice with unresolved calls can have a release in flight. Other
  // emitters remain audible after the completed results have been drained.
  const auto onfoot_frame = use_config_masters ?
      engine.Sample(now, routing::enabled.load() ? routing::categories : nullptr) : HapticScale(engine.Sample(now),strength);
  const auto ship_frame = ship_ready ?
      (use_config_masters ? ship_engine.Sample(now,&ShipCallPending)
                          : HapticScale(ship_engine.Sample(now,&ShipCallPending),ship_strength)) : HapticFrame{};
  const auto sco_frame = sco_ready ?
      (use_config_masters ? sco_engine.Sample(now)
                          : HapticScale(sco_engine.Sample(now),sco_strength)) : HapticFrame{};
  routing::categories[0] = HapticMaximum(routing::categories[0], sco_frame);
  routing::categories[1] = HapticMaximum(routing::categories[1], ship_frame);
  routing::categories[3] = HapticMaximum(routing::categories[3], travel);
  const auto frame = HapticMaximum(HapticMaximum(onfoot_frame,ship_frame),sco_frame);
  if (HapticNonzero(frame)) output_frames.fetch_add(1,std::memory_order_relaxed);
  XInputOutputSetOnFootFrame(HapticMaximum(frame, travel), ready || ship_ready || sco_ready || HapticNonzero(travel));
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
  sco_engine.Reset();
  strength = 0.0f;
  ship_strength = 0.0f;
  sco_strength = 0.0f;
  use_config_masters = false;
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
