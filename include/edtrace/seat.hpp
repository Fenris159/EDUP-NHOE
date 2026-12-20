#pragma once
#include "edtrace/haptic_frame.hpp"
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace edtrace::seat {
enum Model { Off, HF8, Freyja, ShakeKit, UShake6, ButtKicker, Custom };
using Levels = std::array<float, 8>;
#ifdef _WIN32
using Text = std::wstring;
#else
using Text = std::string;
#endif
struct Device {
  std::string id;
  Text name;
  int channels;
  Text path;
};
struct Profile {
  int model = Off, gain = 15, hz = 40;
  bool ship = true, srv = true, landing = false, damage = false;
  std::array<int,8> strength{100, 75, 60, 100, 100, 85, 100, 100};
  std::string zones, id;
  MotorLevels motors;
  bool Linux() const { return id.rfind("linux-", 0) == 0; }
  HapticFrame Mix(const SeatEffects& effects, int mode) const;
  Levels Channels(HapticFrame mix) const;
  std::string Encode() const;
  static Profile Parse(const std::string& text);
};
using Digest = std::string (*)(const std::wstring&);
std::vector<Device> Devices(int model, Digest hash);

std::string PadCommands(const Levels& levels, int (&previous)[8]);

struct Tone {
  double phase = 0;
  Levels last{};
  void Fill(float* out, unsigned frames, unsigned channels, unsigned rate, const Levels& levels, int hz);
};
#ifdef _WIN32
class Output {
 public:
  ~Output();
  void Start(Profile profile, Digest hash);
  void Stop();
  void Submit(const SeatEffects& effects, int context, std::uint64_t now);
  bool Test(const Profile& profile, int channel, Digest hash);
  std::atomic<bool> connected{false};
 private:
  bool Run(const Profile& profile, int test, Digest hash);
  std::thread worker;
  std::atomic<bool> stop{false};
  std::mutex lock;
  SeatEffects current{};
  int mode = -1;
  std::uint64_t updated = 0;
};
#else
class Output {
 public:
  ~Output();
  bool Test(const Profile& profile, int channel, Digest);
  unsigned Select(std::string_view selection);
  bool Apply(HapticFrame frame, unsigned milliseconds);
  unsigned MotorMask() const { return device ? 1 : 0; }
  bool DirectHid() const { return false; }
  unsigned DeviceEpoch() const { return epoch; }
 private:
  struct Native;
  Native* device = nullptr;
  Profile profile;
  unsigned epoch = 0;
};
#endif
}
