#include "../src/steam_controller.cpp"
#include <cmath>
#include <cstdlib>
#include <functional>
#include <sys/socket.h>
#include <vector>

namespace edtrace {
namespace {
void Check(bool ok, const char* what) {
  if (ok) return;
  std::fprintf(stderr, "FAIL: %s\n", what);
  std::exit(1);
}

// Trackpad playback as disassembled from Valve's IBEX_FW_6B19C043: 4000 Hz samples, whole 250 us steps,
// and new messages taken at 8 ms block boundaries, where they replace the pulse in progress.
struct Trackpad {
  unsigned on = 0, period = 0, repeat = 0, count = 0, high = 0, clicks = 0;
  bool playing = false, waiting = false;
  unsigned char next[8]{};
  std::vector<unsigned> blocks;
  void Take(const unsigned char* report) { std::copy_n(report,8,next); waiting = true; }
  void Block() {
    if (waiting) {
      const auto word = [&](unsigned at) { return next[at] + next[at+1]*256u; };
      waiting = false;
      if (!word(2)) playing = false;
      else if (word(6) == 3 || word(6) == 4) { ++clicks; playing = false; }
      else if (word(6)) {
        on = word(2) / 250;
        period = (word(2) + word(4)) / 250;
        repeat = word(6);
        count = 0;
        playing = true;
      }
    }
    blocks.push_back(0);
    for (unsigned i = 0; i < 32 && playing; ++i) {
      if (count < on) { ++high; ++blocks.back(); }
      if (++count == period) { count = 0; playing = --repeat > 0; }
    }
  }
};

struct Tally {
  unsigned grips = 0, pads = 0, stops = 0, starts[2]{};
  double playing_ms[2]{}, behind_ms = 0, stop_ms = 0, grip_gap_ms = 0;
  double playing_until[2]{};
  Trackpad trackpads[2];
  // Share of the ten seconds a trackpad spends pushed out, which sets how strong it feels.
  double strength(unsigned side) const { return trackpads[side].high / 40000.; }
};

// Drive the real writer for ten simulated seconds at the interval its worker uses.
Tally Drive(unsigned product, const std::function<HapticFrame(double)>& effect) {
  int ends[2];
  Check(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, ends) == 0, "socket pair opens");
  Endpoint device;
  device.product = product;
  device.pads = true;
  device.file = ends[0];
  MotorWriter writer;
  Tally t;
  double link_free = 0, grips_at = 0, block = 0;
  const Clock::time_point start{1h};
  const auto step = [&](double ms, HapticFrame frame) {
    for (; block < ms; block += 8) for (auto& pad : t.trackpads) pad.Block();
    Check(writer.Send(device, frame, start + std::chrono::microseconds(static_cast<long>(ms * 1000))), "report is accepted");
    unsigned char r[16];
    while (read(ends[1], r, sizeof(r)) > 0) {
      link_free = std::max(link_free, ms) + 30;
      t.behind_ms = std::max(t.behind_ms, link_free - ms);
      if (r[0] == 0x80) {
        t.grip_gap_ms = std::max(t.grip_gap_ms, ms - grips_at);
        grips_at = ms;
        ++t.grips;
        continue;
      }
      const unsigned side = r[1] ^ 1, on = r[2] + r[3]*256;
      t.trackpads[side].Take(r);
      const double length = (on + r[4] + r[5]*256) * (r[6] + r[7]*256) / 1000.;
      ++t.pads;
      if (on) ++t.starts[side];
      else ++t.stops;
      t.playing_ms[side] += std::max(0., ms + length - std::max(ms, t.playing_until[side]));
      if (!on) t.playing_ms[side] -= std::max(0., t.playing_until[side] - ms);
      t.playing_until[side] = ms + length;
    }
  };
  const double refresh = std::chrono::duration<double, std::milli>(device.refresh()).count();
  double ms = 0;
  for (; ms < 10000; ms += refresh) step(ms, effect(ms));
  const double busiest = t.behind_ms;
  t.behind_ms = 0;
  step(ms, {});
  t.stop_ms = t.behind_ms;
  t.behind_ms = busiest;
  for (const double until : t.playing_until) Check(until <= ms + 40, "trackpads stop with the effect");
  close(ends[1]);
  return t;
}
}
}

int main() {
  using namespace edtrace;
  constexpr unsigned kBluetooth = 0x1303;
  const auto grips = Drive(kBluetooth, [](double) { return HapticFrame{.5f, .5f, 0, 0}; });
  Check(grips.grips == 251 && !grips.pads, "Bluetooth grips repeat every 40 ms");

  const auto one = Drive(kBluetooth, [](double) { return HapticFrame{.5f, .5f, 0, .5f}; });
  const auto both = Drive(kBluetooth, [](double) { return HapticFrame{.5f, .5f, .5f, .5f}; });
  for (const auto& t : {one, both}) {
    Check(t.grip_gap_ms <= 80, "trackpads leave grip refreshes inside the 100 ms limit of older firmware");
    Check(t.behind_ms <= 60, "a 30 ms Bluetooth link never holds more than two reports");
    Check(t.stop_ms <= 120, "stopping the grips and both trackpads takes at most 120 ms");
    Check(t.playing_ms[1] >= 9800, "a held trigger cue has no lasting gaps");
  }
  Check(both.playing_ms[0] >= 9800, "both held trigger cues keep playing");

  // Ten shots a second fade on the right trigger while the engines rumble.
  const auto shots = Drive(kBluetooth, [](double ms) {
    return HapticFrame{.3f, .2f, 0, static_cast<float>(std::max(0., .6 * (1 - std::fmod(ms, 100) / 60)))};
  });
  Check(shots.behind_ms <= 60 && shots.grip_gap_ms <= 80, "sustained fire never falls behind");
  Check(shots.starts[1] >= 70 && shots.playing_ms[1] < 8500, "sustained fire stays a series of separate pulses");

  for (const unsigned product : {0x1302u, 0x1304u}) {
    const auto direct = Drive(product, [](double) { return HapticFrame{.5f, .5f, .5f, .5f}; });
    Check(direct.grips == 501 && direct.pads == 1000 && !direct.stops, "USB and Puck keep their 20 ms refresh");
  }

  // Many trigger cues sit between 4% and 16%, and warnings pulse between full and a quarter of that.
  for (const unsigned product : {kBluetooth, 0x1302u}) {
    double last = 0;
    for (int percent = 1; percent <= 100; ++percent) {
      const auto t = Drive(product, [&](double) { return HapticFrame{0, 0, 0, percent*.01f}; });
      const double strength = t.strength(1);
      Check(percent < 3 ? !strength : percent < 4 || strength > .01, "trackpads play every cue from 4%");
      Check(strength >= last * .97, "a stronger cue never feels weaker");
      Check(!t.trackpads[1].clicks, "a pulse never turns into a click effect");
      last = strength;
    }
    // A warning that plays at full strength for 90 ms of every 200 ms, over engine rumble.
    for (const float cue : {.12f, .16f, .20f, .28f}) {
      const auto t = Drive(product, [&](double ms) { return HapticFrame{.3f, .2f, 0, std::fmod(ms, 200) < 90 ? cue : cue*.25f}; });
      double loud = 0, quiet = 0;
      for (unsigned i = 0; i < t.trackpads[1].blocks.size(); ++i) (i*8 % 200 < 90 ? loud : quiet) += t.trackpads[1].blocks[i];
      Check(quiet/110 < loud/90 * .7, "a pulsing warning keeps its rhythm");
    }
    const auto steady = [&](float level) { return Drive(product, [=](double) { return HapticFrame{0, 0, 0, level}; }).strength(1); };
    for (const float cue : {.08f, .12f, .20f, .28f})
      Check(steady(cue*.25f) < steady(cue)*.6, "a quarter-strength cue feels weaker");
    Check(steady(1) > .3 && steady(.17f) > .055 && steady(.17f) < .07, "levels from 17% keep their strength");
  }

  std::printf("steam controller pacing verified: shots %u starts, %.0f ms playing, %u stops\n",
              shots.starts[1], shots.playing_ms[1], shots.stops);
}
