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
enum Model { Off, HF8, Freyja, ShakeKit, UShake6, ButtKicker, Custom, JetPad };
inline bool IsAudio(int model) { return model >= ShakeKit && model <= Custom; }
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
  std::string layout{};
  bool primary = false;
};
constexpr int voices = 11;
constexpr int all_events = (1 << voices) - 1;
constexpr std::size_t kMaxOutputs = 8;
using Signals = std::array<float,voices>;
struct Profile {
  int model = Off, gain = 15, hz = 40;
  bool ship = true, srv = true, landing = false, damage = false;
  std::array<int,8> strength{100, 75, 60, 100, 100, 85, 100, 100};
  std::string zones, id;
  MotorLevels motors;
  bool muted = false, shared = false;
  std::string layout, locations;
  std::array<int,3> activity{100,100,100};
  std::array<int,voices> tones{};
  std::array<int,8> events{all_events,all_events,all_events,all_events,all_events,all_events,all_events,all_events};
  int boost_gain = 100, travel_gain = 100, shield_gain = 100, sweep = 0;
  bool NeedsV2() const;
  bool Matches(const Device& d) const;
  bool SameRouting(const Profile& p) const {
    return model==p.model && id==p.id && shared==p.shared && layout==p.layout &&
           zones==p.zones && locations==p.locations;
  }
  float Peak(const SeatEffects& e,int mode) const;
  HapticFrame AudioFrame(const SeatEffects& e,int mode) const;
  bool Linux() const { return id.rfind("linux-", 0) == 0; }
  HapticFrame Mix(const SeatEffects& effects, int mode) const;
  Levels Channels(HapticFrame mix) const;
  std::string Encode() const;
  static Profile Parse(const std::string& text);
};
std::string SrsLocations(int model, std::string_view layout);
using Digest = std::string (*)(const std::wstring&);
std::vector<Profile> ParseOutputs(const std::string& text);
std::string EncodeOutputs(const std::vector<Profile>& profiles);
struct AudioScan {
  struct Entry { Text name; std::string details; };
  std::string error;
  std::vector<Entry> entries;
  void Record(const Device& device, unsigned rate, const std::string& format, const std::string& reason);
};
std::vector<Device> Devices(int model, Digest hash, bool shared = false, AudioScan* scan = nullptr);

std::string PadCommands(const Levels& levels, int (&previous)[8]);

inline bool JetPadId(unsigned vendor, unsigned product) {
  return (vendor==0x231d && (product==0x2001 || product==0x2002)) ||
         (vendor==0x16c0 && (product==0x0613 || product==0x0125));
}
std::array<unsigned char,9> JetPadReport(const Levels& levels);

struct Tone {
  std::array<double,voices> phases{};
  std::array<Levels,voices> previous{};
  double travel_seconds = 0;
  void Render(float* out, unsigned frames, unsigned rate, const Profile& p, HapticFrame audio);
  double phase = 0;
  Levels last{};
  void Fill(float* out, unsigned frames, unsigned channels, unsigned rate, const Levels& levels, int hz);
};
#ifdef _WIN32
class Output {
 public:
  ~Output();
  void Start(Profile profile, Digest hash);
  void Tune(const Profile& profile);
  void Stop();
  void Submit(const SeatEffects& effects, int context, std::uint64_t now, MotorPulse pulse = {});
  bool Test(const Profile& profile, int channel, Digest hash, int level = -1);
  std::atomic<bool> connected{false};
 private:
  bool Run(Profile& profile, int test, Digest hash, int level = -1);
  Profile pending;
  std::thread worker;
  std::atomic<bool> stop{false};
  std::mutex lock;
  SeatEffects current{};
  MotorPulse sample{};
  int mode = -1;
  std::uint64_t updated = 0;
};
#else
class Output {
 public:
  ~Output();
  bool Test(const Profile& profile, int channel, Digest, int level = -1);
  unsigned Select(std::string_view selection);
  void Tune(const Profile& next) { profile=next; }
  bool Apply(HapticFrame frame, unsigned milliseconds, MotorPulse pulse = {});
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
