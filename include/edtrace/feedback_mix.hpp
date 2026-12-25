#pragma once
#include "edtrace/feedback_routes.hpp"
#include "edtrace/comfort_limiter.hpp"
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
inline SeatPeak seat_grip, seat_onset{true};
struct NativePeak : SeatPeak {
  SeatPeak low{}, high{}, scaled_low{}, scaled_high{}, muted_low{}, muted_high{};
};
inline NativePeak seat_engine, seat_weapon{{true}}, seat_travel, seat_impact, seat_jets, seat_srv, seat_environment, docking, touchdown, srv_shield, srv_equipment;
inline fx::Sources sources{};
inline ComfortLimiter limiters[FeedbackRoutes::capacity][5]{};
inline HapticFrame motor_frames[FeedbackRoutes::capacity][4]{};
// Worker-owned hand mixes. Slots 2 and 3 trim the matching trigger.
inline MotorBanks<4> vr_mix{};
inline ComfortLimiter vr_limiters[2]{};
inline HapticFrame vr_frame{};
inline unsigned char vr_flags=0;
inline std::atomic<bool> vr_custom{false};
inline bool vr_filtered=false;
inline bool HasOverrides() {
  if (vr_filtered) return true;
  for (unsigned i=0;i<plan.count;++i) {
    const auto& row=plan.rows[i];
    if (row.effects.active()) return true;
    for (const auto& activity : row.motors)
      for (const auto& motor : activity) if (motor.filtered()) return true;
  }
  return false;
}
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
inline HapticFrame categories[4]{}, frames[FeedbackRoutes::capacity]{}, supplemental{}, route_cues[FeedbackRoutes::capacity]{};
// The control thread knows which quiet samples are part of a generated effect.
inline HapticFrame FfbCue(bool direct) {
  if (!enabled.load()) return supplemental;
  HapticFrame cue{};
  for (unsigned i=0;i<plan.count;++i) {
    const auto& row=plan.rows[i];
    if (!(direct ? IsDirectInputFfbId(row.id) : IsGameInputFfbId(row.id))) continue;
    cue=HapticMaximum(cue,route_cues[i]);
  }
  return cue;
}
inline void Configure(const FeedbackRoutes& routes) {
  plan = routes;
  sources={};
  for (auto& row : limiters) for (auto& limiter : row) limiter.Reset();
  for (auto& row : motor_frames) for (auto& frame : row) frame={};
  supplemental={};
  context = -1;
  paused = false;
  camera_muted = false;
  for (auto& frame : frames) frame = {};
  for (auto& cue : route_cues) cue={};
  for (auto& frame : categories) frame = {};
  enabled.store(plan.count != 0);
}
inline HapticFrame For(std::string_view id) {
  const int index = plan.Find(id);
  return index < 0 ? HapticFrame{} : frames[index];
}
inline HapticFrame RoutePad(unsigned i, unsigned mask) {
  const auto& levels=route_levels[i];
  const auto output=[&](unsigned m){ return PadOutput(motor_frames[i][m],mask,levels); };
  return {output(0).low,output(1).high,output(2).left,output(3).right};
}
inline void Mix(HapticFrame native, HapticFrame ceiling, bool ready,
                const ComfortConfig* comfort=nullptr, std::uint64_t now=0, const HapticFrame* pre_gain=nullptr, float native_scale=1.f) {
  const auto raw=pre_gain ? *pre_gain : native;
  auto& tagged=sources.groups[0];
  bool identified=false;
  for (unsigned k=0;k<fx::Native;++k) {
    auto& s=tagged[k];
    if (!HapticNonzero(s.inherited)) continue;
    identified=true;
    if (!raw.low) s.raw.low=0;
    if (!raw.high) s.raw.high=0;
    s.inherited={std::min(s.inherited.low*native_scale,native.low),std::min(s.inherited.high*native_scale,native.high)};
  }
  tagged[fx::Native].raw=identified ? HapticFrame{0,0,raw.left,raw.right} : raw;
  tagged[fx::Native].inherited=identified ? HapticFrame{0,0,native.left,native.right} : native;
  if (vr_custom.load(std::memory_order_relaxed)) {
    const int mode=context.load();
    vr_frame={};
    vr_flags=1;
    for (int hand=0;hand<2;++hand) {
      auto& limiter=vr_limiters[hand];
      const auto& local=vr_mix[mode<0 ? 0 : mode][hand];
      const auto level=[&](int slot) {
        return mode<0 ? std::min({vr_mix[0][slot].level,vr_mix[1][slot].level,vr_mix[2][slot].level})
                      : vr_mix[mode][slot].level;
      };
      if (!ready || Muted() || !vr_enabled || !level(hand) ||
          (mode<0 && std::any_of(vr_mix.begin(),vr_mix.end(),[hand](const auto& bank){return bank[hand].filtered();}))) {
        limiter.Reset();
        continue;
      }
      auto f=ceiling;
      if (local.filtered()) {
        constexpr int trims[]{100,100,100,100,100};
        const auto authored=sources.Mix(local.effects,trims,0,1,local);
        const auto generated=sources.Mix(local.effects,trims,1,5,local);
        if (comfort) limiter.SetConfig(*comfort);
        f=comfort ? limiter.Apply(authored,generated,now) : HapticMaximum(authored,generated);
      } else limiter.Reset();
      f=HapticScale(f,level(hand)*.01f);
      if (f.high>f.low) vr_flags|=2u<<hand;
      (hand ? vr_frame.high : vr_frame.low)=std::max(f.low,f.high);
      (hand ? vr_frame.right : vr_frame.left)=(hand ? f.right : f.left)*(level(hand+2)*.01f);
    }
  }
  for (unsigned i=0; i<plan.count; ++i) {
    const auto& row=plan.rows[i];
    const int mode=context.load();
    const float gain=row.master*.01f*(mode>=0 ? row.gain[mode] : std::min({row.gain[0],row.gain[1],row.gain[2]}));
    const bool live=ready && !Muted() && gain;
    route_cues[i]={};
    const auto mix=[&](const MotorMix& local,ComfortLimiter& limiter,bool cue) -> HapticFrame {
      if (!live) { limiter.Reset(); return {}; }
      int trims[5];
      for (unsigned k=0;k<5;++k)
        trims[k]=row.gain[k+3];
      if (row.effects.active() || local.filtered()) {
        auto effects=local.effects;
        for (unsigned k=0;k<fx::Count;++k)
          if (effects.level[k]<0) effects.level[k]=row.effects.level[k];
        const auto authored=sources.Mix(effects,trims,0,1,local);
        const auto generated=sources.Mix(effects,trims,1,5,local);
        if (cue) route_cues[i]=generated;
        if (comfort) limiter.SetConfig(*comfort);
        return HapticScale(comfort ? limiter.Apply(authored,generated,now) : HapticMaximum(authored,generated),gain*.01f);
      }
      auto frame=HapticScale(native,trims[0]*.01f);
      for (unsigned k=0;k<4;++k) {
        const auto part=HapticScale(categories[k],trims[k+1]*.01f);
        if (cue) route_cues[i]=HapticMaximum(route_cues[i],part);
        frame=HapticMaximum(frame,part);
      }
      return HapticScale({std::min(frame.low,ceiling.low),std::min(frame.high,ceiling.high),
                          std::min(frame.left,ceiling.left),std::min(frame.right,ceiling.right)},gain*.01f);
    };
    frames[i]=mix({},limiters[i][0],true);
    for (unsigned m=0;m<4;++m) {
      if (mode<0) {
        const bool filtered=std::any_of(row.motors.begin(),row.motors.end(),[m](const auto& a){return a[m].filtered();});
        const int level=std::min({row.motors[0][m].level,row.motors[1][m].level,row.motors[2][m].level});
        limiters[i][m+1].Reset();
        motor_frames[i][m]=filtered ? HapticFrame{} : HapticScale(frames[i],level*.01f);
      } else {
        const auto& motor=row.motors[mode][m];
        if (!motor.filtered()) limiters[i][m+1].Reset();
        motor_frames[i][m]=HapticScale(motor.filtered() ? mix(motor,limiters[i][m+1],m==0) : frames[i],motor.level*.01f);
      }
    }
    if (IsFfbControllerId(row.id)) {
      frames[i]=motor_frames[i][0];
      if (!HapticNonzero(frames[i])) route_cues[i]={};
    }
  }
}
}
