#pragma once
#include "edtrace/feedback_routes.hpp"
#include <atomic>
#include <string>

namespace edtrace::routing {
// The control worker owns the plan, context, and per-device frames.
inline FeedbackRoutes plan{};
inline std::string pulse_id;
inline MotorPulse pulse{};
inline bool Pulsing(std::string_view id) { return !pulse_id.empty() && id == pulse_id; }
inline float pad_main = 1, pad_triggers = 1;
inline std::atomic<bool> seat_enabled{false};
inline SeatEffects seat_effects{};
struct EffectTrace {
  bool enabled = false;
  std::uint32_t event = 0;
  std::uint64_t time = 0, expires = 0, expired_holds = 0;
  float travel = 0, dynamics = 0;
  const char* phase = "idle";
  struct Stick { HapticFrame source{}; unsigned base=0, grip=0; bool sent=false; };
  Stick sticks[std::size(kFlightStickModels)]{};
};
inline EffectTrace trace{};
// A native pulse can start and stop between two worker polls. Deliver an
// unseen onset once, never prolong a signal already observed by the worker.
struct PulseWindow {
  struct Channel {
    float previous = 0, peak = 0;
    std::uint64_t at = 0;
    void Record(float value, std::uint64_t now) noexcept {
      if (value > previous && (value >= peak || now-at > 40)) {
        peak = value;
        at = now;
      }
      previous = value;
    }
    float Take(float value, std::uint64_t now) noexcept {
      const float result = now-at <= 40 ? std::max(peak,value) : value;
      peak = 0;
      previous = value;
      return result;
    }
  } low, high, left, right;
  void Record(HapticFrame f, std::uint64_t now) noexcept {
    low.Record(f.low,now); high.Record(f.high,now);
    left.Record(f.left,now); right.Record(f.right,now);
  }
  HapticFrame Take(HapticFrame f, std::uint64_t now) noexcept {
    return {low.Take(f.low,now),high.Take(f.high,now),left.Take(f.left,now),right.Take(f.right,now)};
  }
};
// The Motion generator identifies the effect before mixing. The Wwise grip
// submission supplies the final ceiling after attenuation and the noise gate.
struct SeatPeak {
  bool consumed = false;
  std::atomic<std::uint64_t> sample{0};
  void Record(std::uint64_t now, float level, bool overwrite = false) noexcept {
    const auto value = static_cast<std::uint64_t>(HapticUnit(level) * 65535);
    if (overwrite) {
      sample.store((now << 16) | value, std::memory_order_relaxed);
      return;
    }
    auto prev = sample.load(std::memory_order_relaxed);
    for (;;) {
      const auto prev_time = prev >> 16;
      const auto prev_val = prev & 65535;
      if (prev_time > now || (consumed && now-prev_time<25 && prev_val>value)) return;
      const auto merged = (now/25 == prev_time/25) ? std::max(prev_val, value) : value;
      if (sample.compare_exchange_weak(prev, (now << 16) | merged, std::memory_order_relaxed)) return;
    }
  }
  float Take(std::uint64_t now,std::uint64_t since) noexcept {
    const auto value=sample.exchange(0,std::memory_order_relaxed);
    const auto time=value>>16;
    return time>=since && time<=now+20 && now<time+40 ? (value&65535)/65535.f : 0.f;
  }
  std::uint64_t Time() const noexcept {
    return sample.load(std::memory_order_relaxed) >> 16;
  }
  float Read(std::uint64_t now, std::uint64_t since, unsigned lease = 150) const noexcept {
    const auto value = sample.load(std::memory_order_relaxed);
    const auto time = value >> 16;
    return time >= since && time <= now + 20 && now < time + lease ? (value & 65535) / 65535.f : 0.f;
  }
};
inline SeatPeak seat_grip, seat_onset{true}, seat_engine, seat_weapon{true}, seat_travel, seat_impact, seat_jets, seat_srv, seat_environment;
inline std::atomic<bool> enabled{false};
inline std::atomic<int> context{-1};
inline std::atomic<bool> vr_enabled{true};
inline std::array<std::atomic<int>,3> vr_activity{100,100,100};
inline void SetVrActivity(int ship, int srv, int onfoot) noexcept {
  vr_activity[0].store(ship, std::memory_order_relaxed);
  vr_activity[1].store(srv, std::memory_order_relaxed);
  vr_activity[2].store(onfoot, std::memory_order_relaxed);
}
inline bool VrActivityDefault() noexcept {
  return vr_activity[0].load(std::memory_order_relaxed) == 100 &&
         vr_activity[1].load(std::memory_order_relaxed) == 100 &&
         vr_activity[2].load(std::memory_order_relaxed) == 100;
}
inline int VrActivityGain(int mode) noexcept {
  if (!vr_enabled.load(std::memory_order_relaxed)) return 0;
  const int ship = vr_activity[0].load(std::memory_order_relaxed);
  const int srv = vr_activity[1].load(std::memory_order_relaxed);
  const int onfoot = vr_activity[2].load(std::memory_order_relaxed);
  return mode == 0 ? ship : mode == 1 ? srv : mode == 2 ? onfoot : std::min({ship, srv, onfoot});
}
inline MotorLevels pad_levels, route_levels[FeedbackRoutes::capacity], stick_levels[std::size(kFlightStickModels)];
inline std::atomic<bool> track_motors{false};
inline HapticFrame PadOutput(HapticFrame f, unsigned mask, const MotorLevels& levels,
                             float main_gain = 1.f, float trigger_gain = 1.f) {
  const int mode = context.load(std::memory_order_relaxed);
  f.low = HapticUnit(f.low * main_gain);
  f.high = HapticUnit(f.high * main_gain);
  f.left = HapticUnit(f.left * trigger_gain);
  f.right = HapticUnit(f.right * trigger_gain);
  if (!(mask & 4)) f.low = std::max(f.low,HapticUnit(main_gain)*HapticTriggerFallback(f.left));
  if (!(mask & 8)) f.high = std::max(f.high,HapticUnit(main_gain)*HapticTriggerFallback(f.right));
  return {mask & 1 ? f.low * levels.gain(mode,0) : 0.f, mask & 2 ? f.high * levels.gain(mode,1) : 0.f,
          mask & 4 ? f.left * levels.gain(mode,2) : 0.f, mask & 8 ? f.right * levels.gain(mode,3) : 0.f};
}
inline std::atomic<bool> paused{false}, camera_muted{false};
inline bool Muted() noexcept { return paused.load() || camera_muted.load(); }
inline HapticFrame categories[4]{}, frames[FeedbackRoutes::capacity]{}, supplemental{};
// The control thread knows which quiet samples are part of a generated effect.
inline HapticFrame FfbCue(bool direct) {
  if (!enabled.load()) return supplemental;
  HapticFrame cue{};
  for (unsigned i=0;i<plan.count;++i) {
    const auto& row=plan.rows[i];
    if (!(direct ? IsDirectInputFfbId(row.id) : IsGameInputFfbId(row.id))) continue;
    for (unsigned k=0;k<4;++k)
      if (row.gain[4+k]) cue=HapticMaximum(cue,categories[k]);
  }
  return cue;
}
inline void Configure(const FeedbackRoutes& routes) {
  plan = routes;
  supplemental={};
  context = -1;
  paused = false;
  camera_muted = false;
  for (auto& frame : frames) frame = {};
  for (auto& frame : categories) frame = {};
  enabled.store(plan.count != 0);
}
inline HapticFrame For(std::string_view id) {
  const int index = plan.Find(id);
  return index < 0 ? HapticFrame{} : frames[index];
}
inline void Mix(HapticFrame native, HapticFrame ceiling, bool ready) {
  for (unsigned i=0; i<plan.count; ++i) {
    const auto* g = plan.rows[i].gain;
    const int gain = context >= 0 ? g[context] : std::min({g[0],g[1],g[2]});
    auto& out = frames[i];
    out = {};
    if (!ready || paused || !gain) continue;
    auto frame = HapticScale(native, g[3]*0.01f);
    for (unsigned k=0; k<4; ++k)
      frame = HapticMaximum(frame, HapticScale(categories[k],g[4+k]*0.01f));
    out = HapticScale({std::min(frame.low,ceiling.low),std::min(frame.high,ceiling.high),
                       std::min(frame.left,ceiling.left),std::min(frame.right,ceiling.right)}, gain*0.01f);
  }
}
}
