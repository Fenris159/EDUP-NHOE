#include "edtrace/comfort_limiter.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
using edtrace::ComfortConfig;
using edtrace::ComfortLimiter;
using edtrace::HapticFrame;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    std::exit(1);
  }
}

bool Near(float a, float b, float eps = 0.002f) {
  return std::fabs(a - b) <= eps;
}

bool FrameNear(HapticFrame a, HapticFrame b, float eps = 0.002f) {
  return Near(a.low, b.low, eps) && Near(a.high, b.high, eps) &&
         Near(a.left, b.left, eps) && Near(a.right, b.right, eps);
}
}  // namespace

int main() {
  // 1. Default config values
  {
    ComfortLimiter limiter;
    Check(limiter.Enabled() && limiter.ApplyToNative() && limiter.Config().sustain_taper,
          "default ComfortLimiter enables peak cap, native protection, and sustain taper");
    Check(Near(limiter.Config().peak_ceiling, 0.85f) &&
          Near(limiter.Config().sustain_grip_ceiling, 0.32f) &&
          Near(limiter.Config().sustain_trigger_ceiling, 0.18f),
          "default ComfortLimiter ceilings match 85% / 32% / 18%");
  }

  // 2. Disabled limiter passes native + added frames through unmodified
  {
    ComfortConfig cfg{};
    cfg.enabled = false;
    ComfortLimiter limiter(cfg);
    const auto out = limiter.Apply({1.0f, 0.95f, 0.90f, 1.0f}, {0.5f, 1.0f, 0.2f, 0.95f}, 100);
    Check(FrameNear(out, {1.0f, 1.0f, 0.90f, 1.0f}), "disabled ComfortLimiter is exact HapticMaximum passthrough");
  }

  // 3. PeakCeiling caps catastrophic 1.0 frames to 0.85 while leaving moderate frames untouched
  {
    ComfortLimiter limiter;
    const auto capped = limiter.Apply({1.0f, 0.95f, 0.90f, 0.60f}, {}, 1000);
    Check(FrameNear(capped, {0.85f, 0.85f, 0.85f, 0.60f}),
          "PeakCeiling=85 caps >0.85 channels and preserves channels below ceiling");
  }

  // 4. ApplyToNative=0 leaves native 100% unmodified while still capping & tapering added haptics
  {
    ComfortConfig cfg{};
    cfg.apply_to_native = false;
    ComfortLimiter limiter(cfg);
    // Native 1.0 passes unmodified even after 5 seconds of continuous rumble
    for (std::uint64_t t = 0; t <= 5000; t += 20) {
      const auto out = limiter.Apply({1.0f, 0.92f, 0.80f, 0.70f}, {}, t);
      Check(FrameNear(out, {1.0f, 0.92f, 0.80f, 0.70f}),
            "ApplyToNative=0 leaves native Frontier output 100% unmodified");
    }
    limiter.Reset();
    // Added 1.0 still respects PeakCeiling and sustains down to 0.32 / 0.18
    const auto added_peak = limiter.Apply({}, {1.0f, 0.95f, 0.90f, 0.90f}, 0);
    Check(FrameNear(added_peak, {0.85f, 0.85f, 0.85f, 0.85f}),
          "ApplyToNative=0 still enforces PeakCeiling on added haptics");
    HapticFrame added_late{};
    for (std::uint64_t t = 20; t <= 3600; t += 20) {
      added_late = limiter.Apply({}, {0.80f, 0.80f, 0.60f, 0.60f}, t);
    }
    Check(FrameNear(added_late, {0.32f, 0.32f, 0.18f, 0.18f}),
          "ApplyToNative=0 still tapers prolonged added haptics");
    // Strong native cue wins over tapered added cue without native attenuation
    const auto mixed = limiter.Apply({0.95f, 0.0f, 0.0f, 0.0f}, {0.80f, 0.80f, 0.60f, 0.60f}, 3620);
    Check(FrameNear(mixed, {0.95f, 0.32f, 0.18f, 0.18f}),
          "ApplyToNative=0 merges unmodified native with comfort-limited added haptics");
  }

  // 5. 1.5 s grace window + 1.5..3.5 s smooth linear taper + steady plateau (zero pumping) + 2x quiet recovery
  {
    ComfortLimiter limiter;
    // Short catastrophic hit (1200 ms Titan shockwave) stays 100% untouched at peak 0.85
    for (std::uint64_t t = 0; t <= 1200; t += 20) {
      const auto out = limiter.Apply({0.85f, 0.74f, 0.34f, 0.34f}, {}, t);
      Check(FrameNear(out, {0.85f, 0.74f, 0.34f, 0.34f}),
            "1.5 s grace window preserves short catastrophic bursts at full peak");
    }
    // Continue sustained rumble through grace boundary (1500 ms)
    HapticFrame at_grace{};
    for (std::uint64_t t = 1220; t <= 1500; t += 20) {
      at_grace = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, t);
    }
    Check(FrameNear(at_grace, {0.85f, 0.85f, 0.85f, 0.85f}),
          "grace boundary at exactly 1500 ms still delivers full peak ceiling");

    // Midpoint of taper ramp at 2500 ms: grip = (0.85+0.32)/2 = 0.585, trigger = (0.85+0.18)/2 = 0.515
    HapticFrame at_mid{};
    for (std::uint64_t t = 1520; t <= 2500; t += 20) {
      at_mid = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, t);
    }
    Check(FrameNear(at_mid, {0.585f, 0.585f, 0.515f, 0.515f}, 0.004f),
          "sustain taper midpoint (2500 ms) sits halfway between peak and sustain ceilings");

    // End of ramp at 3500 ms and sustained hold to 5000 ms (must NOT oscillate/pump!)
    for (std::uint64_t t = 2520; t <= 3500; t += 20) {
      (void)limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, t);
    }
    for (std::uint64_t t = 3520; t <= 5000; t += 20) {
      const auto steady = limiter.Apply({0.75f, 0.75f, 0.50f, 0.50f}, {}, t);
      Check(FrameNear(steady, {0.32f, 0.32f, 0.18f, 0.18f}),
            "prolonged high input holds steady at sustain ceiling without pumping");
    }

    // Quiet recovery at 1:1 speed: 1.75 s recovers half (still partially tapered),
    // and 3.5 s recovers full headroom for the next catastrophic impact.
    (void)limiter.Apply({}, {}, 5020);
    const auto half_recovered = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 6770);
    Check(half_recovered.low > 0.70f && half_recovered.low < 0.84f,
          "1.75 s of quiet recovers halfway without instant full reset");
    (void)limiter.Apply({}, {}, 6790);
    const auto recovered = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 10290);
    Check(FrameNear(recovered, {0.85f, 0.85f, 0.85f, 0.85f}),
          "3.5 s of quiet recovers full headroom for the next catastrophic impact");
  }

  // 5b. High-duty-cycle pulsed bursts (65% on / 35% off) accumulate fatigue and taper,
  // while intermittent bursts (40% on / 60% off) stay at full peak headroom.
  {
    ComfortLimiter limiter;
    HapticFrame pulsed_onset{};
    HapticFrame pulsed_mid{};
    std::uint64_t t = 0;
    for (int cycle = 0; cycle < 130; ++cycle) {
      pulsed_onset = limiter.Apply({0.85f, 0.85f, 0.60f, 0.60f}, {}, t);
      t += 40;
      pulsed_mid = limiter.Apply({0.85f, 0.85f, 0.60f, 0.60f}, {}, t);
      t += 25;
      (void)limiter.Apply({}, {}, t);
      t += 35;
    }
    Check(pulsed_onset.low < 0.34f && pulsed_onset.left < 0.20f &&
          FrameNear(pulsed_mid, {0.32f, 0.32f, 0.18f, 0.18f}),
          "rapid high-duty-cycle bursts (65% on / 35% off) accumulate fatigue and taper to sustain ceiling");

    limiter.Reset();
    HapticFrame intermittent_late{};
    t = 0;
    for (int cycle = 0; cycle < 60; ++cycle) {
      intermittent_late = limiter.Apply({0.85f, 0.85f, 0.60f, 0.60f}, {}, t);
      t += 40;
      (void)limiter.Apply({}, {}, t);
      t += 60;
    }
    Check(FrameNear(intermittent_late, {0.85f, 0.85f, 0.60f, 0.60f}),
          "intermittent bursts (40% on / 60% off) recover between shots without premature damping");
  }

  // 5c. Live ApplyToNative toggle resets accumulated fatigue load cleanly
  {
    ComfortLimiter limiter;
    for (std::uint64_t t = 0; t <= 3600; t += 20) {
      (void)limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, t);
    }
    ComfortConfig added_only = limiter.Config();
    added_only.apply_to_native = false;
    limiter.SetConfig(added_only);
    const auto fresh_added = limiter.Apply({}, {0.85f, 0.85f, 0.85f, 0.85f}, 3620);
    Check(FrameNear(fresh_added, {0.85f, 0.85f, 0.85f, 0.85f}),
          "toggling ApplyToNative 1->0 resets stale native fatigue before limiting added cues");

    for (std::uint64_t t = 3640; t <= 7240; t += 20) {
      (void)limiter.Apply({}, {0.85f, 0.85f, 0.85f, 0.85f}, t);
    }
    ComfortConfig both = limiter.Config();
    both.apply_to_native = true;
    limiter.SetConfig(both);
    const auto fresh_native = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 7260);
    Check(FrameNear(fresh_native, {0.85f, 0.85f, 0.85f, 0.85f}),
          "toggling ApplyToNative 0->1 resets stale added fatigue before limiting native cues");
  }

  // 6. Independent per-channel load tracking & comfortable sustain never builds fatigue
  {
    ComfortLimiter limiter;
    // Hold left grip hot (0.70) while right grip stays at comfortable 0.32 and triggers at 0.18
    for (std::uint64_t t = 0; t <= 4000; t += 20) {
      const auto out = limiter.Apply({0.70f, 0.32f, 0.18f, 0.0f}, {}, t);
      if (t >= 3500) {
        Check(FrameNear(out, {0.32f, 0.32f, 0.18f, 0.0f}),
              "hot channel tapers while channels at or below sustain ceiling stay steady");
      }
    }
    // Fresh impact on high grip and right trigger still fires at full 0.85 headroom!
    const auto fresh = limiter.Apply({0.70f, 0.85f, 0.18f, 0.70f}, {}, 4020);
    Check(FrameNear(fresh, {0.32f, 0.85f, 0.18f, 0.70f}),
          "per-channel fatigue on left grip never dampens fresh peaks on right grip or triggers");
  }

  // 7. SustainTaper=0 enforces PeakCeiling only; SustainCeiling > PeakCeiling clamps safely
  {
    ComfortConfig peak_only{};
    peak_only.sustain_taper = false;
    peak_only.peak_ceiling = 0.70f;
    ComfortLimiter limiter(peak_only);
    for (std::uint64_t t = 0; t <= 6000; t += 100) {
      const auto out = limiter.Apply({0.95f, 0.60f, 0.80f, 0.40f}, {}, t);
      Check(FrameNear(out, {0.70f, 0.60f, 0.70f, 0.40f}),
            "SustainTaper=0 enforces PeakCeiling without time-based attenuation");
    }

    ComfortConfig inverted{};
    inverted.peak_ceiling = 0.40f;
    inverted.sustain_grip_ceiling = 0.80f;
    inverted.sustain_trigger_ceiling = 0.80f;
    limiter.SetConfig(inverted);
    for (std::uint64_t t = 0; t <= 4000; t += 100) {
      const auto out = limiter.Apply({0.90f, 0.90f, 0.90f, 0.90f}, {}, t);
      Check(FrameNear(out, {0.40f, 0.40f, 0.40f, 0.40f}),
            "sustain ceiling above PeakCeiling never exceeds PeakCeiling");
    }
  }

  // 8. Focus reset, backward clock jump safety, large gaps, and non-finite input sanitization
  {
    ComfortLimiter limiter;
    (void)limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 1000);
    // Large gap while motor was held above sustain accumulates to max load
    const auto after_held_gap = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 6000);
    Check(FrameNear(after_held_gap, {0.32f, 0.32f, 0.18f, 0.18f}),
          "steady motor held across a long timestamp gap tapers cleanly");
    // Reset clears load immediately
    limiter.Reset();
    const auto after_reset = limiter.Apply({0.85f, 0.85f, 0.85f, 0.85f}, {}, 6020);
    Check(FrameNear(after_reset, {0.85f, 0.85f, 0.85f, 0.85f}),
          "Reset clears accumulated fatigue load immediately");
    // Backward timestamp cannot underflow or corrupt output
    const auto backward = limiter.Apply({0.80f, 0.80f, 0.50f, 0.50f}, {}, 100);
    Check(FrameNear(backward, {0.80f, 0.80f, 0.50f, 0.50f}),
          "backward clock timestamp is handled safely without underflow");
    // Non-finite config and frame inputs sanitize safely
    ComfortConfig bad{};
    bad.peak_ceiling = std::numeric_limits<float>::quiet_NaN();
    bad.sustain_grip_ceiling = std::numeric_limits<float>::infinity();
    bad.sustain_trigger_ceiling = -5.0f;
    limiter.SetConfig(bad);
    Check(Near(limiter.Config().peak_ceiling, 0.85f) &&
          Near(limiter.Config().sustain_grip_ceiling, 0.32f) &&
          Near(limiter.Config().sustain_trigger_ceiling, 0.0f),
          "non-finite and out-of-range ComfortConfig fields sanitize safely");
    const auto bad_frame = limiter.Apply({std::numeric_limits<float>::quiet_NaN(), 2.0f, -1.0f,
                                          std::numeric_limits<float>::infinity()}, {}, 200);
    Check(FrameNear(bad_frame, {0.0f, 0.85f, 0.0f, 0.0f}),
          "non-finite motor amplitudes cannot escape unit/ceiling bounds");
  }

  std::puts("PASS ComfortLimiter peak ceiling, native toggle, grace window, sustain taper, recovery and safety guards");
  return 0;
}
