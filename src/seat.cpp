#include "edtrace/seat.hpp"
#include <algorithm>
#include <sstream>

namespace edtrace::seat {
std::string Profile::Encode() const {
  if (!model) return "off";
  std::ostringstream out;
  out << model << ' ' << gain << ' ' << hz << ' ' << ship << ' ' << srv << ' '
      << landing << ' ' << damage << ' ' << zones << ' ' << id;
  for (int value : strength) out << ' ' << value;
  if (motors.activity != MotorLevels{}.activity)
    for (const auto& row : motors.activity) for (int level : row) out << ' ' << level;
  return out.str();
}
Profile Profile::Parse(const std::string& text) {
  Profile p;
  std::istringstream in(text);
  std::string extra;
  if (!(in >> p.model >> p.gain >> p.hz >> p.ship >> p.srv >> p.landing >> p.damage >> p.zones >> p.id)
      || p.model < HF8 || p.model > Custom || p.gain < 1 || p.gain > 60 ||
      p.hz < 25 || p.hz > 80 || p.zones.size() > 8 || p.zones.find_first_not_of("XPBA") != p.zones.npos)
    return {};
  if (in >> std::ws && !in.eof()) {
    for (int& value : p.strength) if (!(in >> value) || value < 0 || value > 100) return {};
    if (in >> std::ws && !in.eof()) {
      for (auto& row : p.motors.activity)
        for (auto& level : row) if (!(in >> level) || level < 0 || level > 100) return {};
      if (in >> extra) return {};
    }
  }
  return p;
}

// The relay carries pan, back, individual hit and normalized hit channel.
HapticFrame Profile::Mix(const SeatEffects& e, int mode) const {
  const auto level = [&](unsigned i, float x) { return HapticUnit(x) * strength[i] * .01f; };
  float pan = 0, back = 0, hit = 0, index = 0;
  if (mode == 0 && ship) {
    pan = back = std::max({level(0,e.engine),level(1,e.weapons),level(2,e.equipment),level(3,e.impacts)});
    pan = std::max(pan, level(0,e.boost)*.45f);
    back = std::max(back, level(0,e.boost));
  } else if (mode == 1 && srv) {
    pan = back = std::max(level(4,e.srv),level(5,e.turret));
  } else if (mode == 2) {
    if (landing) pan = level(6,e.landing);
    if (damage && e.hit > 0) {
      const bool pan_only = zones.find_first_of("BA") == zones.npos;
      unsigned targets[8]{}, count = 0;
      for (unsigned i=0; i<zones.size(); ++i)
        if ((pan_only ? zones[i] == 'P' : zones[i] == 'B' || zones[i] == 'A') && motors.activity[2][i]) targets[count++] = i;
      if (count) {
        const auto seed = static_cast<std::uint32_t>(e.hit_start) * 2654435769u;
        index = targets[(seed >> 16) % count] / 8.0f;
        hit = level(7,e.hit);
      }
    }
  }
  if (pan == 0 && back == 0 && hit == 0) return {};
  // Only on-foot hits need the fourth relay channel for a motor index.
  return {pan,back,hit,hit > 0 ? index : mode == 1 ? .25f : mode == 2 ? .5f : 0.f};
}

Levels Profile::Channels(HapticFrame mix) const {
  Levels levels{};
  const int mode = mix.left > 0 || mix.right == .5f ? 2 : mix.right == .25f ? 1 : 0;
  for (unsigned i=0; i<zones.size(); ++i) {
    const char z = zones[i];
    if (z == 'X') continue;
    float value = z == 'P' ? mix.low : z == 'B' ? mix.high : std::max(mix.low,mix.high);
    if (mix.left > 0 && i == static_cast<unsigned>(std::lround(mix.right*8))) value = std::max(value, mix.left);
    levels[i] = HapticUnit(value)*gain*.01f*motors.gain(mode,i);
  }
  return levels;
}

std::string PadCommands(const Levels& levels, int (&previous)[8]) {
  std::string cmd;
  for (int i=0; i<8; ++i) {
    // Keep an already running motor on through the last fractional percent of its fade.
    const int value = std::max(previous[i] > 0 && levels[i] > 0 ? 1L : 0L, std::lround(levels[i]*100));
    if (previous[i] == value) continue;
    cmd += "M"+std::to_string(i)+std::to_string(value)+"\r";
    previous[i] = value;
  }
  return cmd;
}

void Tone::Fill(float* out, unsigned frames, unsigned channels, unsigned rate, const Levels& levels, int hz) {
  constexpr double tau = 6.283185307179586;
  for (unsigned i=0; i<frames; ++i) {
    const auto tone = static_cast<float>(std::sin(phase));
    phase += tau*hz/rate;
    if (phase >= tau) phase -= tau;
    for (unsigned c=0; c<channels; ++c) {
      last[c] += (levels[c]-last[c]) * (1000.0f/(3*rate));
      *out++ = tone * last[c];
    }
  }
}
}
