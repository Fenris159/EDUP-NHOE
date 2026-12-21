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
};
inline EffectTrace trace{};
// The Motion generator identifies the effect before mixing. The Wwise grip
// submission supplies the final ceiling after attenuation and the noise gate.
struct SeatPeak {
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
      if (prev_time > now) return;
      const auto merged = (now - prev_time < 25) ? std::max(prev_val, value) : value;
      if (sample.compare_exchange_weak(prev, (now << 16) | merged, std::memory_order_relaxed)) return;
    }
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
inline SeatPeak seat_grip, seat_engine, seat_travel, seat_impact, seat_jets;
inline std::atomic<bool> enabled{false};
inline std::atomic<unsigned> stop_epoch{0};
inline unsigned frame_epoch = 0;
inline std::atomic<int> context{-1};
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
  const float raw_low = f.low, raw_high = f.high;
  f.low = HapticUnit(f.low * main_gain);
  f.high = HapticUnit(f.high * main_gain);
  f.left = HapticUnit(f.left * trigger_gain);
  f.right = HapticUnit(f.right * trigger_gain);
  if (!(mask & 4) && !raw_low && main_gain > 0.f) f.low = HapticTriggerFallback(f.left);
  if (!(mask & 8) && !raw_high && main_gain > 0.f) f.high = HapticTriggerFallback(f.right);
  return {mask & 1 ? f.low * levels.gain(mode,0) : 0.f, mask & 2 ? f.high * levels.gain(mode,1) : 0.f,
          mask & 4 ? f.left * levels.gain(mode,2) : 0.f, mask & 8 ? f.right * levels.gain(mode,3) : 0.f};
}
inline bool paused = false;
inline HapticFrame categories[4]{}, frames[FeedbackRoutes::capacity]{};
inline void Configure(const FeedbackRoutes& routes) {
  plan = routes;
  context = -1;
  paused = false;
  for (auto& frame : frames) frame = {};
  for (auto& frame : categories) frame = {};
  enabled.store(plan.count != 0);
}
inline HapticFrame For(std::string_view id) {
  const int index = plan.Find(id);
  return index < 0 || frame_epoch != stop_epoch.load() ? HapticFrame{} : frames[index];
}
inline void Mix(HapticFrame native, HapticFrame ceiling, bool ready) {
  frame_epoch = stop_epoch.load();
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
