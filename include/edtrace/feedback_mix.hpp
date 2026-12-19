#pragma once
#include "edtrace/feedback_routes.hpp"
#include <atomic>

namespace edtrace::routing {
// The control worker owns the plan, context, and per-device frames.
inline FeedbackRoutes plan{};
inline std::atomic<bool> seat_enabled{false};
inline SeatEffects seat_effects{};
inline std::atomic<bool> enabled{false};
inline std::atomic<unsigned> stop_epoch{0};
inline unsigned frame_epoch = 0;
inline int context = -1;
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
