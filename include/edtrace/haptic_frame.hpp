#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <charconv>
#include <string>
#include <string_view>
#include <cstdint>

namespace edtrace {
struct MotorLevels {
  using Row = std::array<int,8>;
  static constexpr Row full{100,100,100,100,100,100,100,100};
  std::array<Row,3> activity{full,full,full};
  float gain(int mode, unsigned i) const {
    const int level = mode >= 0 && mode < 3 ? activity[mode][i] :
        std::min(activity[0][i],std::min(activity[1][i],activity[2][i]));
    return level * .01f;
  }
};
namespace fx {
enum Kind { Engines, Acceleration, Boost, Travel, Weapons, Equipment, Hull, Shields, Landing,
            Movement, Damage, Other, Native, Count };
struct Overrides {
  std::array<int,Count> level{-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
  bool active() const { return std::any_of(level.begin(),level.end(),[](int v){return v>=0;}); }
  std::string Encode() const {
    std::string s="fx";
    for (int v : level) s+=','+std::to_string(v);
    return s;
  }
  bool Parse(std::string_view s) {
    if (s.substr(0,2)!="fx") return false;
    s.remove_prefix(2);
    for (int& v : level) {
      if (s.empty() || s.front()!=',') return false;
      s.remove_prefix(1);
      auto r=std::from_chars(s.data(),s.data()+s.size(),v);
      if (r.ec!=std::errc{} || v < -1 || v > 100) return false;
      s.remove_prefix(r.ptr-s.data());
    }
    return s.empty();
  }
};
}
inline unsigned EffectGroup(unsigned k) {
  switch (k) {
    case fx::Engines: case fx::Acceleration: case fx::Boost: case fx::Travel: case fx::Movement: return 1;
    case fx::Weapons: return 2;
    case fx::Hull: case fx::Shields: case fx::Landing: case fx::Damage: return 3;
    case fx::Equipment: return 4;
    default: return 0;
  }
}
struct MotorMix {
  int level=100;
  std::array<int,5> groups{-1,-1,-1,-1,-1};
  fx::Overrides effects{};
  bool operator==(const MotorMix& other) const {
    return level==other.level && groups==other.groups && effects.level==other.effects.level;
  }
  bool filtered() const { return groups!=MotorMix{}.groups || effects.active(); }
  bool active() const { return level!=100 || filtered(); }
  float group(unsigned k) const {
    const int v=groups[EffectGroup(k)];
    return v<0 ? 1.f : v*.01f;
  }
};
template<unsigned N> using MotorBanks = std::array<std::array<MotorMix,N>,3>;
using MotorMixes=MotorBanks<8>;

// Fixed-width records keep eight fully tuned outputs within the profile limit.
template<std::size_t N>
std::string EncodeMix(const std::array<std::array<MotorMix,N>,3>& banks) {
  std::string text;
  const auto put=[&](int v) {
    constexpr char digits[]="0123456789abcdef";
    text+=digits[(v+1)/16];
    text+=digits[(v+1)%16];
  };
  for (unsigned a=0;a<3;++a) for (unsigned m=0;m<N;++m) {
    const auto& motor=banks[a][m];
    if (!motor.active()) continue;
    text+='m';
    text+=char('0'+a);
    text+=char('1'+m);
    put(motor.level);
    for (int v:motor.groups) put(v);
    for (int v:motor.effects.level) put(v);
  }
  return text;
}
template<std::size_t N>
bool ParseMix(std::string_view text,std::array<std::array<MotorMix,N>,3>& banks) {
  const auto get=[&](int& v) {
    const auto r=std::from_chars(text.data(),text.data()+2,v,16);
    text.remove_prefix(2);
    if (r.ec!=std::errc{} || r.ptr!=text.data() || v<0 || v>101) return false;
    --v;
    return true;
  };
  unsigned next=0;
  while (!text.empty()) {
    if (text.size()<3+2*(6+fx::Count) || text[0]!='m' || text[1]<'0' || text[1]>'2' ||
        text[2]<'1' || text[2]>char('0'+N)) return false;
    const unsigned a=text[1]-'0',m=text[2]-'1';
    if (a*N+m<next) return false;
    next=a*N+m+1;
    text.remove_prefix(3);
    auto& motor=banks[a][m];
    if (!get(motor.level) || motor.level<0) return false;
    for (auto& v:motor.groups) if (!get(v)) return false;
    for (auto& v:motor.effects.level) if (!get(v)) return false;
  }
  return next!=0;
}
struct SeatEffects {
  float engine = 0, boost = 0, weapons = 0, equipment = 0, impacts = 0;
  float srv = 0, turret = 0, landing = 0, hit = 0;
  std::uint64_t hit_start = 0, since = 0;
  float travel = 0, engine_only = 0, shields = 0;
  bool separated = false;
  std::array<float,fx::Count> raw{};
  float propulsion = 0, srv_motion = 0, sco = 0, acceleration = 0, environment = 0, touchdown = 0, srv_collision = 0, srv_shields = 0, rig = 0;
  unsigned audio_preview = 0;
};
struct HapticFrame {
  float low = 0, high = 0, left = 0, right = 0;
};
constexpr unsigned kMotorPulseMs = 1500;
struct MotorPulse {
  unsigned char motor = 0, level = 0, master = 0, hz = 0;
  bool Valid() const { return motor < 8 && level <= 100 && master <= 60 && hz >= 25 && hz <= 80; }
  float SeatGain() const { return master * level * .0001f; }
  HapticFrame Pad(unsigned mask) const {
    const float v = (mask & (1u << motor)) ? level * .01f : 0;
    return {motor==0 ? v : 0, motor==1 ? v : 0, motor==2 ? v : 0, motor==3 ? v : 0};
  }
};
inline float HapticUnit(float value) noexcept {
  return !std::isfinite(value) || value <= 0 ? 0 : value >= 1 ? 1 : value;
}
inline HapticFrame HapticScale(HapticFrame value, float scale) noexcept {
  scale = HapticUnit(scale);
  return {HapticUnit(value.low) * scale, HapticUnit(value.high) * scale,
          HapticUnit(value.left) * scale, HapticUnit(value.right) * scale};
}
inline HapticFrame HapticMaximum(HapticFrame first, HapticFrame second) noexcept {
  const auto maximum = [](float a, float b) { a = HapticUnit(a); b = HapticUnit(b); return a > b ? a : b; };
  return {maximum(first.low, second.low), maximum(first.high, second.high),
          maximum(first.left, second.left), maximum(first.right, second.right)};
}
inline bool HapticNonzero(HapticFrame value) noexcept {
  return HapticUnit(value.low) > 0 || HapticUnit(value.high) > 0 || HapticUnit(value.left) > 0 || HapticUnit(value.right) > 0;
}
// Preserve a trigger-only cue when its corresponding grip channel is silent.
inline float HapticTriggerFallback(float trigger) noexcept {
  return 0.5f * HapticUnit(trigger);
}
namespace fx {
struct Sources {
  struct Signal { HapticFrame inherited{}, raw{}; };
  Signal groups[5][Count]{};
  void Add(unsigned group, Kind kind, HapticFrame inherited, HapticFrame raw) {
    auto& s=groups[group][kind];
    s.inherited=HapticMaximum(s.inherited,inherited);
    s.raw=HapticMaximum(s.raw,raw);
  }
  HapticFrame Mix(const Overrides& overrides, const int* trims, unsigned begin, unsigned end, const MotorMix& motor={}) const {
    HapticFrame result{};
    for (unsigned g=begin;g<end;++g)
      for (unsigned k=0;k<Count;++k) {
        const auto& s=groups[g][k];
        const int level=overrides.level[k];
        const auto signal=level<0 ? s.inherited : HapticScale(s.raw,level*.01f);
        result=HapticMaximum(result,HapticScale(signal,trims[g]*.01f*motor.group(k)));
      }
    return result;
  }
};
}
}  // namespace edtrace
