#pragma once
#include "edtrace/haptic_frame.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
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
// Fixed-size transient status, shared by the Windows runtime and both installers.
struct LiveLevels {
  std::uint32_t serial=0, config=0;
  struct Output { std::uint32_t id=0, connected=0, peak=0, effects=0; };
  std::array<Output,kMaxOutputs> outputs{};
  std::uint32_t commit=0;
  bool Valid() const {
    return serial && serial==commit && std::all_of(outputs.begin(),outputs.end(),[](const auto& o){
      return o.connected<=1 && o.peak<=1000 && o.effects<=all_events;
    });
  }
  static std::uint32_t Tag(std::string_view s) {
    std::uint32_t h=2166136261u;
    for (unsigned char c : s) h=(h^c)*16777619u;
    return h;
  }
};
using Signals = std::array<float,voices>;
// Reserve the original first eleven pulse IDs for full-strength previews.
constexpr int preview_count = 3 * voices;
int PreviewPercent(int preview);
inline int PreviewMode(int preview) {
  const int voice=preview%voices;
  return voice==4 || voice==5 ? 1 : voice==6 || voice==7 ? 2 : 0;
}
inline unsigned PreviewDuration(int voice) {
  switch (voice%voices) {
    case 1: case 5: case 7: return 120;
    case 3: case 6: case 10: return 160;
    case 9: return 2000;
    default: return kMotorPulseMs;
  }
}
SeatEffects PreviewEffects(int voice,int channel=-1);
inline SeatEffects PreviewRequest(int request,int channel) {
  return request>=preview_count ? PreviewEffects(request-preview_count,channel) : PreviewEffects(request);
}
// Keep unconsumed effects separate until after the relay polls. Audio frames
// contain packed bytes, so taking a maximum after encoding loses other voices.
struct EffectWindow {
  SeatEffects peak{};
  std::uint64_t start = 0;
  int mode = -1;
  SeatEffects Record(SeatEffects e, int context, std::uint64_t now) {
    if (!start || now-start>40 || context!=mode || e.since!=peak.since || e.audio_preview!=peak.audio_preview) {
      mode=context;
      start=now;
    } else {
      for (auto field : {&SeatEffects::engine,&SeatEffects::engine_only,&SeatEffects::boost,
                         &SeatEffects::travel,&SeatEffects::weapons,&SeatEffects::equipment,
                         &SeatEffects::impacts,&SeatEffects::shields,&SeatEffects::srv,
                         &SeatEffects::propulsion,&SeatEffects::srv_motion,&SeatEffects::sco,&SeatEffects::acceleration,&SeatEffects::environment,&SeatEffects::touchdown,
                         &SeatEffects::srv_collision,&SeatEffects::srv_shields,&SeatEffects::rig,
                         &SeatEffects::turret,&SeatEffects::landing})
        e.*field=std::max(e.*field,peak.*field);
      for (unsigned k=0;k<fx::Count;++k) e.raw[k]=std::max(e.raw[k],peak.raw[k]);
      if (!e.hit || e.hit_start==peak.hit_start) {
        e.hit=std::max(peak.hit,e.hit);
        e.hit_start=peak.hit_start;
      }
    }
    return peak=e;
  }
};
struct AudioResponse {
  int curve=0, custom=200, minimum=0;
  std::array<int,voices> amplification{100,100,100,100,100,100,100,100,100,100,100};
  bool adjusted() const;
  float Apply(float input,int voice) const;
};

struct AudioChannel {
  int hz=40, sweep=0;
  std::array<int,voices> tones{};
  AudioResponse response;
  int Frequency(int voice) const { return tones[voice] ? tones[voice] : hz; }
  bool operator==(const AudioChannel& b) const {
    return hz==b.hz && sweep==b.sweep && tones==b.tones && response.curve==b.response.curve &&
        response.minimum==b.response.minimum && (response.curve!=3 || response.custom==b.response.custom) &&
        response.amplification==b.response.amplification;
  }
};

struct Profile : AudioChannel {
  int model = Off, gain = 15;
  bool ship = true, srv = true, landing = false, damage = false;
  std::array<int,8> strength{100, 75, 60, 100, 100, 85, 100, 100};
  std::string zones, id;
  MotorLevels motors;
  bool muted = false, shared = false;
  std::string layout, locations;
  std::array<int,3> activity{100,100,100};
  std::array<int,8> events{all_events,all_events,all_events,all_events,all_events,all_events,all_events,all_events};
  int boost_gain = 100, travel_gain = 100, shield_gain = 100;
  std::array<std::optional<AudioChannel>,8> channels{};
  const AudioChannel& Channel(unsigned i) const { return channels[i] ? *channels[i] : static_cast<const AudioChannel&>(*this); }
  unsigned channel_mask() const {
    unsigned mask=0;
    for (unsigned i=0;i<channels.size() && i<zones.size();++i)
      if (zones[i]!='X' && channels[i]) mask|=1u<<i;
    return mask;
  }
  bool split() const { return channel_mask()!=0; }
  fx::Overrides effects;
  MotorMixes mix{};
  bool detailed() const {
    if (split()) return true;
    for (const auto& bank:mix) for (const auto& m:bank) if (m.active()) return true;
    return false;
  }
  bool NeedsV2() const;
  bool Matches(const Device& d) const;
  bool SameRouting(const Profile& p) const {
    return model==p.model && id==p.id && shared==p.shared && layout==p.layout &&
           zones==p.zones && locations==p.locations;
  }
  float Peak(const SeatEffects& e,int mode,std::uint32_t* voices_active=nullptr,
             std::array<unsigned,voices>* active_channels=nullptr) const;
  HapticFrame Preview(int request,int channel=-1) const { return AudioFrame(PreviewRequest(request,channel),PreviewMode(request)); }
  HapticFrame AudioFrame(const SeatEffects& e,int mode,int solo=-1) const;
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
  std::array<std::array<double,voices>,8> phases{};
  std::array<Levels,voices> previous{};
  double travel_seconds = 0;
  std::array<double,7> other_travel_seconds{};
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
  bool Test(const Profile& profile, int channel, Digest hash, int level = -1, int voice = -1);
  std::atomic<bool> connected{false};
 private:
  bool Run(Profile& profile, int test, Digest hash, int level = -1, int voice = -1);
  Profile pending;
  std::thread worker;
  std::atomic<bool> stop{false};
  std::mutex lock;
  std::condition_variable wake;
  bool submitted = false;
  SeatEffects current{};
  EffectWindow window;
  MotorPulse sample{};
  int mode = -1;
  std::uint64_t updated = 0;
};
#else
class Output {
 public:
  ~Output();
  bool Test(const Profile& profile, int channel, Digest, int level = -1, int voice = -1);
  unsigned Select(std::string_view selection);
  void Tune(const Profile& next) { profile=next; }
  bool Apply(HapticFrame frame, unsigned milliseconds, MotorPulse pulse = {});
  // Extends the last applied frame on audio devices. Call it between frames.
  bool Refill();
  unsigned MotorMask() const { return device ? 1 : 0; }
  bool DirectHid() const { return false; }
  unsigned DeviceEpoch() const { return epoch; }
 private:
  struct Native;
  Native* device = nullptr;
  Profile profile;
  HapticFrame held{};
  MotorPulse held_pulse{};
  bool held_active = false;
  unsigned epoch = 0;
};
#endif
}
