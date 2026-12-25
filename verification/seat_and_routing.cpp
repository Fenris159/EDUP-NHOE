#include "edtrace/feedback_mix.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/mac_haptics.hpp"
#include "edtrace/seat.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

bool Near(float a, float b, float eps = 0.002f) {
  return std::fabs(a - b) <= eps;
}

void TestSeatProfileRoundTripAndValidation() {
  using namespace edtrace;
  using seat::Profile;

  Profile off{};
  Check(off.Encode() == "off", "off profile encodes to off");
  Check(Profile::Parse("off").model == seat::Off, "off parses back to Off");

  // Compact encoding (default MotorLevels omitted)
  Profile hf8{};
  hf8.model = seat::HF8;
  hf8.gain = 30;
  hf8.hz = 42;
  hf8.ship = true;
  hf8.srv = true;
  hf8.landing = true;
  hf8.damage = true;
  hf8.zones = "PPBBBBPP";
  hf8.id = "hf8-com3";
  hf8.strength = {100, 80, 55, 95, 90, 75, 85, 70};
  const auto encoded_default_motors = hf8.Encode();
  const auto parsed_default_motors = Profile::Parse(encoded_default_motors);
  Check(parsed_default_motors.model == seat::HF8 && parsed_default_motors.gain == 30 &&
        parsed_default_motors.hz == 42 && parsed_default_motors.ship && parsed_default_motors.srv &&
        parsed_default_motors.landing && parsed_default_motors.damage &&
        parsed_default_motors.zones == "PPBBBBPP" && parsed_default_motors.id == "hf8-com3" &&
        parsed_default_motors.strength == hf8.strength &&
        parsed_default_motors.motors.activity == MotorLevels{}.activity,
        "HF8 profile round-trips cleanly with compact default motors");

  // Non-default 24-entry MotorLevels encoding
  hf8.motors.activity[0][0] = 40;
  hf8.motors.activity[1][3] = 75;
  hf8.motors.activity[2][7] = 0;
  const auto encoded_custom_motors = hf8.Encode();
  Check(encoded_custom_motors.size() > encoded_default_motors.size(),
        "non-default MotorLevels appends 24 per-activity motor values");
  const auto parsed_custom_motors = Profile::Parse(encoded_custom_motors);
  Check(parsed_custom_motors.model == seat::HF8 &&
        parsed_custom_motors.motors.activity[0][0] == 40 &&
        parsed_custom_motors.motors.activity[1][3] == 75 &&
        parsed_custom_motors.motors.activity[2][7] == 0 &&
        parsed_custom_motors.motors.activity[0][1] == 100,
        "24-entry MotorLevels round-trips cleanly");

  // Validation rejections
  Check(Profile::Parse("0 15 40 1 1 0 0 P id").model == seat::Off, "model=0 rejected");
  Check(Profile::Parse("9 15 40 1 1 0 0 P id").model == seat::Off, "out-of-range model rejected");
  Check(Profile::Parse("1 0 40 1 1 0 0 PPBBBBPP id").model == seat::Off, "gain=0 rejected");
  Check(Profile::Parse("1 61 40 1 1 0 0 PPBBBBPP id").model == seat::Off, "gain>60 rejected");
  Check(Profile::Parse("1 20 24 1 1 0 0 PPBBBBPP id").model == seat::Off, "hz<25 rejected");
  Check(Profile::Parse("1 20 81 1 1 0 0 PPBBBBPP id").model == seat::Off, "hz>80 rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 PPBBBBPPZ id").model == seat::Off, "zones>8 rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 PPQ id").model == seat::Off, "invalid zone char rejected");
  Check(Profile::Parse("1 20 40 1 1 0 0 P id 101 75 60 100 100 85 100 100").model == seat::Off,
        "strength>100 rejected");
  Check(Profile::Parse(encoded_custom_motors + " 99").model == seat::Off, "trailing extra token rejected");

  // v1 audio shaker backward compatibility: boost/travel inherit strength[0], shield inherits strength[3]
  Profile v1_audio{};
  v1_audio.model = seat::ButtKicker;
  v1_audio.gain = 25;
  v1_audio.hz = 40;
  v1_audio.zones = "P";
  v1_audio.id = "win-bk";
  v1_audio.strength = {60, 75, 50, 80, 100, 85, 100, 100};
  v1_audio.boost_gain = 60;
  v1_audio.travel_gain = 60;
  v1_audio.shield_gain = 80;
  Check(!v1_audio.NeedsV2(), "v1 audio profile with inherited gains does not require v2");
  const auto v1_encoded = v1_audio.Encode();
  Check(v1_encoded.find(" v2 ") == std::string::npos, "v1 audio profile stays compact without v2 tag");
  const auto v1_parsed = Profile::Parse(v1_encoded);
  Check(v1_parsed.model == seat::ButtKicker && v1_parsed.boost_gain == 60 &&
        v1_parsed.travel_gain == 60 && v1_parsed.shield_gain == 80,
        "v1 audio profile restores inherited boost/travel/shield gains");

  // Full v2 extended audio shaker profile round-trip (shared 7.1 LFE-only, tones, sweep, per-channel events, activity)
  Profile v2{};
  v2.model = seat::Custom;
  v2.gain = 15;
  v2.hz = 40;
  v2.ship = true;
  v2.srv = true;
  v2.landing = true;
  v2.damage = false;
  v2.zones = "XXXAXXXX";
  v2.id = "linux-audio-71646163";
  v2.shared = true;
  v2.muted = false;
  v2.layout = "LRCWBDST";
  v2.locations = "00030000";
  v2.activity = {100, 85, 0};
  v2.tones = {30, 55, 46, 35, 38, 56, 28, 65, 40, 25, 65};
  v2.events[3] = (1 << 0) | (1 << 3) | (1 << 8) | (1 << 9) | (1 << 10);
  v2.boost_gain = 90;
  v2.travel_gain = 70;
  v2.shield_gain = 80;
  v2.sweep = 55;
  Check(v2.NeedsV2(), "extended shared audio profile requires v2");
  const auto v2_encoded = v2.Encode();
  Check(v2_encoded.find(" v2 ") != std::string::npos, "v2 profile includes v2 marker");
  const auto v2_parsed = Profile::Parse(v2_encoded);
  Check(v2_parsed.model == seat::Custom && v2_parsed.shared && !v2_parsed.muted &&
        v2_parsed.layout == "LRCWBDST" && v2_parsed.locations == "00030000" &&
        v2_parsed.activity == v2.activity && v2_parsed.tones == v2.tones &&
        v2_parsed.events == v2.events && v2_parsed.boost_gain == 90 &&
        v2_parsed.travel_gain == 70 && v2_parsed.shield_gain == 80 && v2_parsed.sweep == 55,
        "v2 extended audio profile round-trips all fields cleanly");

  // Mono 'O' and Front Left/Right of Center 'F'/'G' layout codes round-trip
  Profile mono{};
  mono.model = seat::ButtKicker;
  mono.gain = 20;
  mono.zones = "P";
  mono.id = "mono-dac";
  mono.layout = "O";
  Check(Profile::Parse(mono.Encode()).layout == "O", "Mono layout code 'O' round-trips cleanly");

  // v2 validation rejections
  auto bad_layout_char = v2;
  bad_layout_char.layout = "LRCWBD!T";
  Check(Profile::Parse(bad_layout_char.Encode()).model == seat::Off, "invalid layout character rejected");
  auto bad_shared_no_layout = v2;
  bad_shared_no_layout.layout.clear();
  Check(Profile::Parse(bad_shared_no_layout.Encode()).model == seat::Off, "shared audio without layout rejected");
  auto bad_shared_hf8 = hf8;
  bad_shared_hf8.shared = true;
  bad_shared_hf8.layout = "LRCWBDST";
  Check(Profile::Parse(bad_shared_hf8.Encode()).model == seat::Off, "shared flag on non-audio HF8 rejected");
  auto bad_tone = v2;
  bad_tone.tones[0] = 24;
  Check(Profile::Parse(bad_tone.Encode()).model == seat::Off, "sub-25 Hz voice tone rejected");
  auto bad_sweep = v2;
  bad_sweep.sweep = 81;
  Check(Profile::Parse(bad_sweep.Encode()).model == seat::Off, "over-80 Hz sweep frequency rejected");

  // Multi-output ParseOutputs / EncodeOutputs: round-trip, deduplication, and kMaxOutputs cap
  Check(seat::EncodeOutputs({}) == "off", "empty output list encodes to off");
  const auto combined = seat::EncodeOutputs({hf8, v2});
  Check(combined.find('|') != std::string::npos, "multiple outputs join with pipe separator");
  const auto parsed_multi = seat::ParseOutputs(combined + "|" + v2_encoded);
  Check(parsed_multi.size() == 2 && parsed_multi[0].id == hf8.id && parsed_multi[1].id == v2.id,
        "ParseOutputs round-trips multiple outputs and deduplicates identical device IDs");
  std::vector<Profile> too_many;
  for (std::size_t i = 0; i < seat::kMaxOutputs + 4; ++i) {
    Profile item = mono;
    item.id = "dac-" + std::to_string(i);
    too_many.push_back(item);
  }
  const auto capped = seat::ParseOutputs(seat::EncodeOutputs(too_many));
  Check(capped.size() == seat::kMaxOutputs, "ParseOutputs caps simultaneous outputs at kMaxOutputs");

  // Profile::Matches safety checks (default/primary guard, channel count, layout match)
  seat::Device default_71{"linux-audio-71646163", {}, 8, {}, "LRCWBDST", true};
  seat::Device stereo_changed{"linux-audio-71646163", {}, 2, {}, "LR", true};
  seat::Device reordered_71{"linux-audio-71646163", {}, 8, {}, "LRCWSTBD", true};
  Check(v2.Matches(default_71), "shared v2 profile matches primary device with exact channel layout");
  Check(!v2.Matches(stereo_changed), "profile rejects device whose channel count changed");
  Check(!v2.Matches(reordered_71), "profile rejects device whose speaker layout changed");
  v2.shared = false;
  Check(!v2.Matches(default_71), "non-shared profile refuses primary default playback device");
  default_71.primary = false;
  Check(v2.Matches(default_71), "non-shared profile matches non-primary dedicated device");
}

void TestAudioDspAndVrActivity() {
  using namespace edtrace;
  using seat::Profile;
  using seat::Tone;

  // 1. AudioFrame 11-voice packing survives macbridge::Encode/Decode bit-for-bit
  Profile rig{};
  rig.model = seat::Custom;
  rig.gain = 50;
  rig.hz = 40;
  rig.ship = rig.srv = rig.landing = rig.damage = true;
  rig.zones = "PB";
  rig.id = "linux-audio-73746572656f";
  rig.layout = "LR";
  rig.tones = {30, 55, 46, 35, 38, 56, 28, 65, 40, 25, 65};
  rig.sweep = 55;

  {
    auto test=rig;
    test.events[0]=1;
    test.events[1]=2;
    test.strength[1]=50;
    Tone tone{};
    float samples[9600]{};
    tone.Render(samples,4800,48000,test,test.Preview(1));
    float peak=0;
    for (int i=0;i<4800;++i) {
      Check(samples[i*2]==0,"weapon preview never reaches the engine-only channel");
      peak=std::max(peak,std::fabs(samples[i*2+1]));
    }
    Check(peak>.245f && peak<.255f,"weapon preview uses the selected output and effect levels");
  }
  SeatEffects multi_fx{};
  multi_fx.engine_only = 0.40f;
  multi_fx.engine = 0.80f;
  multi_fx.travel = 0.80f;
  multi_fx.boost = 0.90f;
  multi_fx.weapons = 0.70f;
  multi_fx.impacts = 0.60f;
  multi_fx.shields = 0.75f;
  const auto audio_frame = rig.AudioFrame(multi_fx, 0);
  Check(HapticNonzero(audio_frame), "AudioFrame packs active ship effects into nonzero frame");

  macbridge::Message tx{};
  tx.kind = macbridge::Kind::Frame;
  tx.active = true;
  tx.token[0] = 0x5A;
  tx.sequence = 7;
  tx.generation = 1;
  tx.frame = audio_frame;
  const auto wire = macbridge::Encode(tx);
  macbridge::Message rx{};
  Check(macbridge::Decode(wire.data(), wire.size(), rx) &&
        rx.frame.low == audio_frame.low && rx.frame.high == audio_frame.high &&
        rx.frame.left == audio_frame.left && rx.frame.right == audio_frame.right,
        "macbridge Encode/Decode preserves packed 24-bit AudioFrame floats bit-for-bit");

  // 2. Simultaneous multi-tone headroom scaling never clips above peak gain (<= 0.50 at gain=50%)
  Tone tone{};
  std::vector<float> pcm(4800 * 2, 0.0f);
  tone.Render(pcm.data(), 4800, 48000, rig, rx.frame);
  float peak_pan = 0.0f, peak_back = 0.0f;
  for (std::size_t f = 0; f < 4800; ++f) {
    peak_pan = std::max(peak_pan, std::fabs(pcm[f * 2 + 0]));
    peak_back = std::max(peak_back, std::fabs(pcm[f * 2 + 1]));
  }
  Check(peak_pan > 0.15f && peak_pan <= 0.505f && peak_back > 0.25f && peak_back <= 0.505f,
        "simultaneous 11-voice Tone::Render shares headroom cleanly without clipping above gain");

  // 3. Per-channel event filter isolates voices cleanly across channels
  Profile split = rig;
  split.events[0] = (1 << 8);   // Channel 0: Boost only (pan = 45%)
  split.events[1] = (1 << 10);  // Channel 1: Shield hits only (back = 100%)
  SeatEffects shield_only{};
  shield_only.shields = 1.0f;
  Tone split_tone{};
  std::fill(pcm.begin(), pcm.end(), 0.0f);
  split_tone.Render(pcm.data(), 2400, 48000, split, split.AudioFrame(shield_only, 0));
  float ch0 = 0.0f, ch1 = 0.0f;
  for (std::size_t f = 0; f < 2400; ++f) {
    ch0 = std::max(ch0, std::fabs(pcm[f * 2 + 0]));
    ch1 = std::max(ch1, std::fabs(pcm[f * 2 + 1]));
  }
  Check(ch0 == 0.0f && ch1 > 0.45f && ch1 <= 0.505f,
        "per-channel event filter routes shields only to channel 1 while channel 0 stays silent");

  // 4. On-foot hit filtered out of every channel returns exact zero AudioFrame (never bogus channel 4)
  Profile filtered_hit = rig;
  filtered_hit.zones = "PBBBB";
  filtered_hit.layout = "LRCWB";
  for (int& mask : filtered_hit.events) mask &= ~(1 << 7);  // disable incoming hits on every channel
  SeatEffects onfoot_hit{};
  onfoot_hit.hit = 0.90f;
  onfoot_hit.hit_start = 42;
  Check(!HapticNonzero(filtered_hit.AudioFrame(onfoot_hit, 2)),
        "filtered-out on-foot hit produces exact zero AudioFrame without encoding a bogus hit channel");

  // 5. FSD 2-second frequency sweep increases frequency over time, holds pitch during fade-out, then resets
  Profile sweep_prof{};
  sweep_prof.model = seat::Custom;
  sweep_prof.gain = 50;
  sweep_prof.hz = 40;
  sweep_prof.zones = "A";
  sweep_prof.id = "sweep";
  sweep_prof.layout = "O";
  sweep_prof.tones[9] = 25;
  sweep_prof.sweep = 55;
  SeatEffects fsd{};
  fsd.travel = 1.0f;
  fsd.engine = 1.0f;
  Tone sweep_tone{};
  auto count_zero_crossings = [](const std::vector<float>& samples) {
    int crossings = 0;
    for (std::size_t i = 1; i < samples.size(); ++i)
      if ((samples[i - 1] <= 0.0f && samples[i] > 0.0f) || (samples[i - 1] >= 0.0f && samples[i] < 0.0f))
        ++crossings;
    return crossings;
  };
  std::vector<float> early(24000, 0.0f), mid(48000, 0.0f), late(24000, 0.0f), fade(4800, 0.0f), after(480, 0.0f);
  const auto fsd_frame = sweep_prof.AudioFrame(fsd, 0);
  sweep_tone.Render(early.data(), 24000, 48000, sweep_prof, fsd_frame);  // 0.0..0.5 s (~25..32.5 Hz)
  sweep_tone.Render(mid.data(), 48000, 48000, sweep_prof, fsd_frame);    // 0.5..1.5 s
  sweep_tone.Render(late.data(), 24000, 48000, sweep_prof, fsd_frame);   // 1.5..2.0 s (~47.5..55 Hz)
  const int early_zc = count_zero_crossings(early);
  const int late_zc = count_zero_crossings(late);
  Check(late_zc > early_zc + 15, "FSD 2-second sweep rises from ~25 Hz toward ~55 Hz");
  Check(sweep_tone.travel_seconds >= 1.99, "FSD sweep advances travel_seconds");
  // Release to silence: first fade chunk holds travel_seconds > 0 during decay, then resets once silent
  sweep_tone.Render(fade.data(), 4800, 48000, sweep_prof, {});
  Check(sweep_tone.travel_seconds >= 1.99, "FSD sweep holds swept frequency during fade-out tail (no pitch-snap click)");
  sweep_tone.Render(after.data(), 480, 48000, sweep_prof, {});
  float residual = 0.0f;
  for (float sample : after) residual = std::max(residual, std::fabs(sample));
  Check(residual == 0.0f && sweep_tone.travel_seconds == 0.0,
        "Tone::Render converges to exact silence and resets travel_seconds after fade completes");

  // 6. Tone::Render guards invalid zero rate / empty zones safely
  Profile empty{};
  sweep_tone.Render(after.data(), 10, 0, sweep_prof, fsd_frame);
  sweep_tone.Render(after.data(), 10, 48000, empty, fsd_frame);

  routing::PulseWindow window;
  window.Record({.5f,.25f},101);
  window.Record({},108);
  const auto pulse=window.Take({},120);
  Check(pulse.low==.5f && pulse.high==.25f && !HapticNonzero(window.Take({},140)),
        "polling outputs receive a short pulse once");
  window.Record({.3f},145);
  Check(window.Take({.3f},160).low==.3f,"sustained signal is sampled normally");
  window.Record({.8f},162);
  window.Record({.3f},167);
  Check(window.Take({.3f},170).low==.8f,"weapon onset survives a return to engine rumble between polls");
  window.Record({.3f},171);
  Check(!HapticNonzero(window.Take({},180)),"observed signal stops without an extra tick");
  window.Record({.5f},200);
  Check(!HapticNonzero(window.Take({},300)),"expired pulses stay silent after worker stalls");

  // 7. routing::VrActivityGain atomic helpers (Ship/SRV/OnFoot + unknown context minimum)
  routing::SetVrActivity(0, 45, 100);
  Check(!routing::VrActivityDefault() &&
        routing::VrActivityGain(0) == 0 && routing::VrActivityGain(1) == 45 &&
        routing::VrActivityGain(2) == 100 && routing::VrActivityGain(-1) == 0,
        "VR activity helpers return per-activity gain and minimum when context is unknown");
  routing::vr_enabled=false;
  Check(!routing::VrActivityGain(2) && !routing::VrActivityGain(1),"VR mute overrides activity levels");
  routing::vr_enabled=true;
  Check(routing::VrActivityGain(1)==45,"unmuting restores the saved SRV level");
  routing::SetVrActivity(100, 100, 100);
  Check(routing::VrActivityDefault() && routing::VrActivityGain(-1) == 100,
        "VR activity helpers reset to 100% default cleanly");
}

void TestSeatMixAndChannelsAllModels() {
  using namespace edtrace;
  using seat::Profile;

  // Silence MUST return exact zero HapticFrame in Ship (0), SRV (1), AND OnFoot (2)
  // so lock-contended Relay::Publish recognizes stop frames via !HapticNonzero(frame).
  Profile hf8{};
  hf8.model = seat::HF8;
  hf8.gain = 50;
  hf8.ship = hf8.srv = hf8.landing = hf8.damage = true;
  hf8.zones = "PPBBBBPP";
  hf8.id = "linux-hf8";
  for (int mode : {-1, 0, 1, 2}) {
    const auto mix = hf8.Mix({}, mode);
    Check(!HapticNonzero(mix), "silent SeatEffects produces exact zero HapticFrame across all modes");
    const auto levels = hf8.Channels(mix);
    for (float level : levels) Check(level == 0.0f, "zero mix produces zero levels on all channels");
  }

  // Ship boost asymmetry: pan = 0.45 * boost, back = 1.0 * boost
  SeatEffects boost_fx{};
  boost_fx.boost = 0.80f;
  const auto boost_mix = hf8.Mix(boost_fx, 0);
  Check(Near(boost_mix.low, 0.80f * 0.45f) && Near(boost_mix.high, 0.80f) && boost_mix.left == 0.0f,
        "ship boost drives pan at 45% and back at 100%");
  const auto boost_ch = hf8.Channels(boost_mix);
  Check(Near(boost_ch[0], 0.80f * 0.45f * 0.50f) && Near(boost_ch[1], 0.80f * 0.45f * 0.50f) &&
        Near(boost_ch[2], 0.80f * 0.50f) && Near(boost_ch[5], 0.80f * 0.50f) &&
        Near(boost_ch[6], 0.80f * 0.45f * 0.50f) && Near(boost_ch[7], 0.80f * 0.45f * 0.50f),
        "HF8 Channels map pan/back boost asymmetry across PPBBBBPP with gain scaling");

  // Individual motor scaling by activity (Ship vs SRV)
  hf8.motors.activity[0][2] = 50;  // Ship back motor 2 halved
  hf8.motors.activity[1][2] = 25;  // SRV back motor 2 quartered
  const auto boost_scaled = hf8.Channels(boost_mix);
  Check(Near(boost_scaled[2], 0.80f * 0.50f * 0.50f) && Near(boost_scaled[3], 0.80f * 0.50f),
        "Ship individual motor level scales only that motor");
  SeatEffects srv_fx{};
  srv_fx.srv = 0.60f;
  const auto srv_ch = hf8.Channels(hf8.Mix(srv_fx, 1));
  Check(Near(srv_ch[2], 0.60f * 0.50f * 0.25f) && Near(srv_ch[3], 0.60f * 0.50f),
        "SRV mode uses activity[1] individual motor scaling");

  // Multi-zone OnFoot incoming damage picks ONE active back motor and skips muted back motors
  Profile freyja{};
  freyja.model = seat::Freyja;
  freyja.gain = 40;
  freyja.landing = true;
  freyja.damage = true;
  freyja.zones = "PPBBBB";
  freyja.id = "freyja";
  freyja.motors.activity[2][2] = 0;
  freyja.motors.activity[2][3] = 0;
  freyja.motors.activity[2][4] = 0;
  freyja.motors.activity[2][5] = 80;  // only back motor 5 enabled on foot
  SeatEffects hit_fx{};
  hit_fx.hit = 0.90f;
  hit_fx.hit_start = 12345;
  const auto hit_ch = freyja.Channels(freyja.Mix(hit_fx, 2));
  Check(hit_ch[0] == 0.0f && hit_ch[1] == 0.0f && hit_ch[2] == 0.0f &&
        hit_ch[3] == 0.0f && hit_ch[4] == 0.0f && Near(hit_ch[5], 0.90f * 0.40f * 0.80f),
        "multi-zone on-foot hit skips muted back motors and targets the active back motor");

  // Pan-only ButtKicker: damage=false defaults hits muted; damage=true routes hits to pan motor 0
  Profile bk{};
  bk.model = seat::ButtKicker;
  bk.gain = 50;
  bk.landing = true;
  bk.damage = false;
  bk.zones = "P";
  bk.id = "bk-audio";
  Check(!HapticNonzero(bk.Mix(hit_fx, 2)), "pan-only seat with damage=false mutes on-foot incoming hits");
  bk.damage = true;
  bk.strength[7] = 60;
  const auto bk_hit_ch = bk.Channels(bk.Mix(hit_fx, 2));
  Check(Near(bk_hit_ch[0], 0.90f * 0.60f * 0.50f) && bk_hit_ch[1] == 0.0f,
        "pan-only seat with damage=true routes on-foot hits onto pan motor 0");

  // Landing routes strictly to pan zones, never back-only zones
  SeatEffects land_fx{};
  land_fx.landing = 0.70f;
  const auto land_ch = freyja.Channels(freyja.Mix(land_fx, 2));
  Check(Near(land_ch[0], 0.70f * 0.40f) && Near(land_ch[1], 0.70f * 0.40f) &&
        land_ch[2] == 0.0f && land_ch[5] == 0.0f,
        "on-foot landing drives pan motors only on multi-zone seats");

  // Disabled zone 'X' stays zero in Custom / ShakeKit / UShake6
  Profile custom{};
  custom.model = seat::Custom;
  custom.gain = 40;
  custom.ship = true;
  custom.zones = "PXBA";
  custom.id = "custom-4ch";
  const auto custom_ch = custom.Channels(custom.Mix(boost_fx, 0));
  Check(Near(custom_ch[0], 0.80f * 0.45f * 0.40f) && custom_ch[1] == 0.0f &&
        Near(custom_ch[2], 0.80f * 0.40f) && Near(custom_ch[3], 0.80f * 0.40f),
        "zone X stays silent while P, B, and A map pan, back, and max(pan,back)");
}

void TestHf8PadCommandsFadeFloor() {
  using namespace edtrace::seat;
  int previous[8]{};
  Levels silent_noise{};
  silent_noise[0] = 0.001f;  // <0.5% while previously silent -> stays silent
  Check(PadCommands(silent_noise, previous).empty() && previous[0] == 0,
        "previously silent HF8 motor stays silent on sub-0.5% noise");

  Levels start{};
  start[0] = 0.25f;
  Check(PadCommands(start, previous) == "M025\r" && previous[0] == 25,
        "HF8 motor starts at rounded whole percent");

  Levels tiny_fade{};
  tiny_fade[0] = 0.001f;  // running motor fading near end stays at 1% until exact 0
  Check(PadCommands(tiny_fade, previous) == "M01\r" && previous[0] == 1,
        "already-running HF8 motor holds 1% floor through fractional fade tail");
  Check(PadCommands(tiny_fade, previous).empty(),
        "unchanged 1% fade floor emits no redundant serial command");

  Levels stopped{};
  Check(PadCommands(stopped, previous) == "M00\r" && previous[0] == 0,
        "exact zero emits M00 stop command and clears previous");
}

void TestFeedbackRoutesAndParsing() {
  using namespace edtrace;
  FeedbackRoutes win{};
  Check(win.Parse("multi|win:0011223344,100,90,80,70,60,50,40,30|winwing-fighter-r,100,100,0,100,80,90,70,60"),
        "valid Windows multi-device route parses");
  Check(win.count == 2 && win.Find("WIN:0011223344") == 0 && win.Find("winwing-fighter-r") == 1 &&
        win.rows[0].gain[7] == 30 && win.rows[1].gain[2] == 0,
        "parsed Windows routes preserve gains and case-insensitive lookup");
  Check(FeedbackRoutes{}.Parse(win.Encode()), "Windows FeedbackRoutes round-trips Encode/Parse");

  FeedbackRoutes linux_routes{};
  Check(linux_routes.Parse("multi|linux:313233,100,100,100,100,100,100,100,100|linux:343536,50,60,70,80,90,100,100,100"),
        "Linux multi-device route parses");
  Check(linux_routes.count == 2 && linux_routes.rows[1].gain[0] == 50,
        "Linux multi-device route retains both devices");

  // Mixed Windows + Linux routes MUST fail and leave count == 0
  FeedbackRoutes mixed{};
  Check(!mixed.Parse("multi|win:001122,100,100,100,100,100,100,100,100|linux:313233,100,100,100,100,100,100,100,100") &&
        mixed.count == 0,
        "mixed Windows and Linux route rejects cleanly with count == 0");

  // Partial failure on second entry MUST leave count == 0 (never keep first entry!)
  FeedbackRoutes partial{};
  Check(!partial.Parse("multi|win:001122,100,100,100,100,100,100,100,100|win:445566,100,101,100,100,100,100,100,100") &&
        partial.count == 0,
        "out-of-range gain on second entry resets count to 0");
  Check(!partial.Parse("multi|win:001122,100,100,100,100,100,100,100,100|win:445566,100,100,100,100,100,100,100,100,99") &&
        partial.count == 0,
        "extra gain field resets count to 0");
  Check(!partial.Parse("multi|winwing-all,100,100,100,100,100,100,100,100") && partial.count == 0,
        "wildcard winwing-all cannot be added as a multi-device route");
}

void TestSeatPeakAndPadOutput() {
  using namespace edtrace;

  // SeatPeak concurrent voice max merge within 25 ms vs overwrite=true
  routing::SeatPeak peak{};
  peak.Record(1000, 0.80f);
  peak.Record(1010, 0.20f);  // weaker voice in same 25 ms quantum must not clobber louder voice
  Check(Near(peak.Read(1015, 0), 0.80f) && peak.Time() == 1010,
        "SeatPeak max-merges concurrent voices within 25 ms window");
  peak.Record(1040, 0.25f);  // >25 ms later replaces with fresh sample
  Check(Near(peak.Read(1045, 0), 0.25f) && peak.Time() == 1040,
        "SeatPeak starts fresh window after 25 ms");
  Check(peak.Read(1200, 0) == 0.0f, "SeatPeak expires after 150 ms lease");

  routing::SeatPeak grip{};
  grip.Record(2000, 0.90f, true);
  grip.Record(2005, 0.0f, true);  // overwrite=true lets Wwise zero stop clear immediately
  Check(grip.Read(2010, 0) == 0.0f && grip.Time() == 2005,
        "SeatPeak overwrite=true clears immediately on stop");

  // routing::PadOutput: 2-motor MainMotors=0 must NEVER leak 50% trigger fallback onto grips!
  routing::context.store(0);
  MotorLevels levels{};
  const HapticFrame both{0.60f, 0.40f, 0.80f, 0.90f};
  const auto two_motor_muted_main = routing::PadOutput(both, 3, levels, 0.0f, 1.0f);
  Check(!HapticNonzero(two_motor_muted_main),
        "2-motor pad with MainMotors=0 suppresses grips without leaking trigger fallback");
  const HapticFrame trigger_only{0.0f, 0.0f, 0.80f, 0.60f};
  const auto two_motor_trigger_muted_main = routing::PadOutput(trigger_only, 3, levels, 0.0f, 1.0f);
  Check(!HapticNonzero(two_motor_trigger_muted_main),
        "2-motor pad with MainMotors=0 stays silent even on trigger-only cue");
  const auto two_motor_trigger_fallback = routing::PadOutput(trigger_only, 3, levels, 1.0f, 1.0f);
  Check(Near(two_motor_trigger_fallback.low, 0.40f) && Near(two_motor_trigger_fallback.high, 0.30f) &&
        two_motor_trigger_fallback.left == 0.0f && two_motor_trigger_fallback.right == 0.0f,
        "2-motor pad with MainMotors=100 maps trigger-only cue onto grips at 50%");

  // 4-motor pad with MainMotors=0 keeps triggers active
  const auto four_motor_muted_main = routing::PadOutput(both, 15, levels, 0.0f, 1.0f);
  Check(four_motor_muted_main.low == 0.0f && four_motor_muted_main.high == 0.0f &&
        Near(four_motor_muted_main.left, 0.80f) && Near(four_motor_muted_main.right, 0.90f),
        "4-motor pad with MainMotors=0 mutes grips while preserving impulse triggers");

  // Per-motor levels follow active context
  levels.activity[0][0] = 50;
  levels.activity[0][3] = 25;
  levels.activity[2][0] = 10;
  const auto ship_pad = routing::PadOutput(both, 15, levels, 1.0f, 1.0f);
  Check(Near(ship_pad.low, 0.30f) && Near(ship_pad.high, 0.40f) &&
        Near(ship_pad.left, 0.80f) && Near(ship_pad.right, 0.225f),
        "PadOutput applies per-motor Ship levels independently");
  routing::context.store(2);
  const auto foot_pad = routing::PadOutput(both, 15, levels, 1.0f, 1.0f);
  Check(Near(foot_pad.low, 0.06f) && Near(foot_pad.right, 0.90f),
        "PadOutput switches to OnFoot motor levels when context changes");
  routing::context.store(-1);
}

}  // namespace

void TestLimiterAcrossActivities() {
  using namespace edtrace;
  constexpr auto pad="win:00112233";
  FeedbackRoutes plan;
  Check(plan.Add(pad),"limiter test pad is added");
  plan.rows[0].motors[0][0].groups[0]=90;  // Filtered in the ship, plain in the SRV.
  routing::Configure(plan);
  ComfortConfig comfort{};
  comfort.enabled=comfort.sustain_taper=true;
  comfort.peak_ceiling=.8f;
  comfort.sustain_grip_ceiling=.32f;
  const auto mix=[&](int activity,std::uint64_t now) {
    routing::context.store(activity);
    routing::sources={};
    routing::sources.Add(1,fx::Boost,{1,1,0,0},{1,1,0,0});
    routing::Mix({},{1,1,1,1},true,&comfort,now);
    return routing::motor_frames[0][0].low;
  };
  for (const int away : {1,-1}) {
    float level=0;
    for (std::uint64_t now=1000;now<=1200;now+=20) level=mix(0,now);
    Check(level>.79f,"a ship cue starts at the peak limit");
    for (std::uint64_t now=1220;now<=9000;now+=20) mix(away,now);
    Check(mix(0,9020)>.79f,"a ship cue starts at the peak limit after another activity");
    routing::Configure(plan);
    for (auto& limiter : routing::limiters[0]) limiter.Reset();
  }
  routing::context.store(-1);
  routing::sources={};
  routing::Configure({});
}
int main() {
  TestLimiterAcrossActivities();
  TestSeatProfileRoundTripAndValidation();
  TestAudioDspAndVrActivity();
  TestSeatMixAndChannelsAllModels();
  TestHf8PadCommandsFadeFloor();
  TestFeedbackRoutesAndParsing();
  TestSeatPeakAndPadOutput();
  if (g_failures) {
    std::fprintf(stderr, "FAILED %d seat_and_routing check(s)\n", g_failures);
    return 1;
  }
  std::puts("PASS seat profiles, motor maps, PadCommands fade floor, FeedbackRoutes, SeatPeak and PadOutput");
  return 0;
}
