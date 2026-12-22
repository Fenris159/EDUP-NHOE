#include "edtrace/seat.hpp"
#include <algorithm>
#include <sstream>

namespace edtrace::seat {
namespace {
int PickHitChannel(const Profile& p, const SeatEffects& e) noexcept {
  const bool pan_only = p.zones.find_first_of("BA") == p.zones.npos;
  unsigned targets[8]{}, count = 0;
  const auto limit = std::min<std::size_t>(p.zones.size(), 8);
  for (std::size_t i = 0; i < limit; ++i) {
    if ((p.events[i] & (1 << 7)) &&
        (pan_only ? p.zones[i] == 'P' : p.zones[i] == 'B' || p.zones[i] == 'A') &&
        p.motors.activity[2][i] && (!p.detailed() || (p.mix[2][i].group(fx::Damage)>0 &&
          (p.mix[2][i].effects.level[fx::Damage]<0 ? p.damage && p.effects.level[fx::Damage]!=0 : p.mix[2][i].effects.level[fx::Damage]>0)))) {
      targets[count++] = static_cast<unsigned>(i);
    }
  }
  if (!count) return -1;
  const auto seed = static_cast<std::uint32_t>(e.hit_start) * 2654435769u;
  return static_cast<int>(targets[(seed >> 16) % count]);
}
}  // namespace

bool Profile::NeedsV2() const {
  const Profile defaults;
  return detailed() || effects.active() || shared || muted || !layout.empty() || !locations.empty() || activity != defaults.activity ||
         tones != defaults.tones || events != defaults.events || sweep ||
         (IsAudio(model) && (boost_gain != strength[0] || travel_gain != strength[0] || shield_gain != strength[3]));
}

std::string Profile::Encode() const {
  if (!model) return "off";
  std::ostringstream out;
  out << model << ' ' << gain << ' ' << hz << ' ' << ship << ' ' << srv << ' '
      << landing << ' ' << damage << ' ' << zones << ' ' << id;
  for (int value : strength) out << ' ' << value;
  const bool extended = NeedsV2();
  if (extended || motors.activity != MotorLevels{}.activity)
    for (const auto& row : motors.activity) for (int level : row) out << ' ' << level;
  if (extended) {
    out << " v2 " << shared << ' ' << muted << ' ' << (layout.empty() ? "-" : layout);
    for (int v : activity) out << ' ' << v;
    for (int v : tones) out << ' ' << v;
    for (int v : events) out << ' ' << v;
    out << ' ' << boost_gain << ' ' << travel_gain << ' ' << shield_gain << ' ' << sweep << ' ' << (locations.empty() ? "-" : locations);
  }
  if (effects.active()) out << ' ' << effects.Encode();
  if (detailed()) out << ' ' << EncodeMix(mix);
  return out.str();
}
Profile Profile::Parse(const std::string& text) {
  Profile p;
  std::istringstream in(text);
  std::string extra;
  if (!(in >> p.model >> p.gain >> p.hz >> p.ship >> p.srv >> p.landing >> p.damage >> p.zones >> p.id)
      || p.model < HF8 || p.model > JetPad || (p.model == JetPad && p.zones.size()!=6) || p.gain < 1 || p.gain > 60 ||
      p.hz < 25 || p.hz > 80 || p.zones.empty() || p.zones.size() > 8 ||
      p.zones.find_first_not_of("XPBA") != p.zones.npos)
    return {};
  if (in >> std::ws && !in.eof()) {
    for (int& value : p.strength) if (!(in >> value) || value < 0 || value > 100) return {};
    if (IsAudio(p.model)) { p.boost_gain=p.travel_gain=p.strength[0]; p.shield_gain=p.strength[3]; }
    if (in >> std::ws && !in.eof()) {
      for (auto& row : p.motors.activity)
        for (auto& level : row) if (!(in >> level) || level < 0 || level > 100) return {};
      if (in >> extra) {
        if (extra != "v2" || !(in >> p.shared >> p.muted >> p.layout)) return {};
        if (p.layout == "-") p.layout.clear();
        if ((!IsAudio(p.model) && p.shared) ||
            (!p.layout.empty() && (p.layout.size()!=p.zones.size() ||
                                   p.layout.find_first_not_of("LRCWBDFGMSTZO") != p.layout.npos)) ||
            (p.shared && p.layout.empty())) return {};
        for (int& v : p.activity) if (!(in >> v) || v<0 || v>100) return {};
        const auto frequency = [&](int& v) { return (in >> v) && (!v || (v>=25 && v<=80)); };
        for (int& v : p.tones) if (!frequency(v)) return {};
        for (int& v : p.events) if (!(in >> v) || v<0 || v>all_events) return {};
        if (!(in >> p.boost_gain >> p.travel_gain >> p.shield_gain) || p.boost_gain<0 || p.boost_gain>100 ||
            p.travel_gain<0 || p.travel_gain>100 || p.shield_gain<0 || p.shield_gain>100 || !frequency(p.sweep) || !(in >> p.locations)) return {};
        if (in >> extra) {
          if (extra.front()=='m') {
            if (!ParseMix(extra,p.mix) || (in >> extra)) return {};
          } else if (!p.effects.Parse(extra) || ((in >> extra) && (!ParseMix(extra,p.mix) || (in >> extra)))) return {};
        }
        if (p.locations == "-") p.locations.clear();
        if (!p.locations.empty() && (p.locations.size()!=p.zones.size() || p.locations.find_first_not_of("0123456789")!=p.locations.npos)) return {};
      }
    }
  }
  return p;
}

std::string SrsLocations(int model, std::string_view layout) {
  std::string result(layout.size(),'0');
  auto assign = [&](char channel, char role) {
    const auto pos = layout.find(channel);
    if (pos != layout.npos) result[pos] = role;
  };
  assign('L','4'); assign('R','5');
  const bool rear = layout.find('B') != layout.npos && layout.find('D') != layout.npos;
  assign(rear ? 'B' : 'S','6'); assign(rear ? 'D' : 'T','7');
  if (model == UShake6) {
    assign('C','2'); // Center top
    assign('W','1'); // Center bottom
  }
  return result;
}

void AudioScan::Record(const Device& d, unsigned rate, const std::string& format, const std::string& reason) {
  entries.push_back({d.name, " channels=" + std::to_string(d.channels) + " layout=" + d.layout +
      " rate=" + std::to_string(rate) + " format=" + format + " default=" + (d.primary ? "yes" : "no") +
      (reason.empty() ? " available" : " rejected=" + reason)});
}

bool Profile::Matches(const Device& d) const {
  return !id.empty() && id == d.id && d.channels == static_cast<int>(zones.size()) &&
         (!d.primary || shared) && (layout.empty() || layout == d.layout);
}

std::vector<Profile> ParseOutputs(const std::string& text) {
  std::vector<Profile> result;
  std::istringstream in(text);
  std::string item;
  while (result.size() < kMaxOutputs && std::getline(in,item,'|')) {
    auto profile = Profile::Parse(item);
    if (profile.model && std::none_of(result.begin(),result.end(),[&](const Profile& p){return p.id == profile.id;}))
      result.push_back(std::move(profile));
  }
  return result;
}

std::string EncodeOutputs(const std::vector<Profile>& profiles) {
  std::string text;
  for (const auto& profile : profiles) {
    if (!text.empty()) text += '|';
    text += profile.Encode();
  }
  return text.empty() ? "off" : text;
}

SeatEffects PreviewEffects(int voice) {
  SeatEffects effects{};
  float* levels[]{&effects.engine,&effects.weapons,&effects.equipment,&effects.impacts,
                  &effects.srv,&effects.turret,&effects.landing,&effects.hit,
                  &effects.boost,&effects.travel,&effects.shields};
  if (voice>=0 && voice<voices) *levels[voice]=1.f;
  return effects;
}

// Preserve individual signals through the four-float relay until the destination
// motor is known. The first 24-bit word identifies the active signals. The
// remaining 72 bits are shared by their nonzero inherited and override levels.
struct Detail {
  struct Cue { fx::Kind kind; int voice; float value; };
  static constexpr int count=11;
  static std::array<Cue,count> Cues(const SeatEffects& e,int mode) {
    if (mode==2) return {{{fx::Landing,6,e.landing},{fx::Damage,7,e.hit}}};
    if (mode==1) return {{{fx::Movement,4,e.separated ? e.srv_motion : e.srv},
        {fx::Landing,4,e.touchdown},{fx::Hull,4,e.srv_collision},{fx::Shields,4,e.srv_shields},
        {fx::Equipment,4,e.rig},{fx::Weapons,5,e.turret}}};
    return {{{fx::Engines,0,e.separated ? e.propulsion : e.travel ? e.engine_only : e.engine},
        {fx::Acceleration,0,e.acceleration},{fx::Other,0,e.environment},{fx::Landing,0,e.touchdown},
        {fx::Travel,0,e.sco},{fx::Weapons,1,e.weapons},{fx::Equipment,2,e.equipment},
        {fx::Hull,3,e.impacts},{fx::Boost,8,e.boost},{fx::Travel,9,e.travel},{fx::Shields,10,e.shields}}};
  }
  static int Gain(const Profile& p,int v) {
    return v<8 ? p.strength[v] : !IsAudio(p.model) ? p.strength[v==10 ? 3 : 0] :
           v==8 ? p.boost_gain : v==9 ? p.travel_gain : p.shield_gain;
  }
  static float Signal(const Cue& cue,const SeatEffects& e,bool raw) {
    const auto [kind,voice,value]=cue;
    if (!raw || (kind==fx::Travel && voice==0)) return HapticUnit(value);
    return HapticUnit(kind==fx::Acceleration && e.separated ? e.raw[kind] : std::max(value,e.raw[kind]));
  }
  int mode=0, hit=-1;
  std::array<float,count*2> values{};
  Signals LevelsFor(const Profile& p,int channel) const {
    Signals result{};
    const auto cues=Cues({},mode);
    const auto& motor=p.mix[mode][channel];
    for (int i=0;i<count;++i) {
      const auto [kind,v,unused]=cues[i];
      if (v==7 && channel!=hit) continue;
      const int local=motor.effects.level[kind];
      if (local<0 && ((v==6 && !p.landing) || (v==7 && !p.damage))) continue;
      const int override=local<0 ? p.effects.level[kind] : local;
      const float value=override<0 ? values[i]*Gain(p,v) : values[i+count]*override;
      result[v]=std::max(result[v],value*.0001f*motor.level*motor.group(kind));
    }
    return result;
  }
  static unsigned Bits(unsigned mask) {
    unsigned n=0;
    for (;mask;mask&=mask-1) ++n;
    return n ? std::min(16u,72/n) : 0;
  }
  static HapticFrame Pack(const Profile& p,const SeatEffects& e,int mode) {
    Detail d;
    const auto cues=Cues(e,mode);
    unsigned mask=0;
    const int hit=mode==2 && e.hit>0 ? PickHitChannel(p,e) : -1;
    for (int i=0;i<count;++i) {
      const auto kind=cues[i].kind;
      const auto v=cues[i].voice;
      if ((mode==2 && i>=2) || (mode==1 && i>=6) || (v==7 && hit<0)) continue;
      for (unsigned c=0;c<p.zones.size();++c) {
        const auto& motor=p.mix[mode][c];
        if (p.zones[c]=='X' || !p.motors.activity[mode][c] || !(p.events[c]&(1<<v)) ||
            (v==6 && p.zones[c]=='B') || (v==7 && static_cast<int>(c)!=hit) || !motor.group(kind)) continue;
        const int local=motor.effects.level[kind];
        if (local<0 && ((v==6 && !p.landing) || (v==7 && !p.damage))) continue;
        const int override=local<0 ? p.effects.level[kind] : local;
        if (!override || (override<0 && !Gain(p,v))) continue;
        const int k=i+(override<0 ? 0 : count);
        const float level=Signal(cues[i],e,override>=0);
        if (level>0) { d.values[k]=level; mask|=1u<<k; }
      }
    }
    if (!mask) return {};
    const unsigned bits=Bits(mask), max=(1u<<bits)-1;
    unsigned words[3]{},pos=0;
    for (float v:d.values) if (v>0) {
      const unsigned q=std::max(1L,std::lround(v*max));
      for (unsigned b=0;b<bits;++b,++pos) words[pos/24]|=((q>>b)&1u)<<(pos%24);
    }
    const unsigned header=(mask<<2)|mode|(hit<0 ? 0u : static_cast<unsigned>(hit+1)<<20);
    return {header/16777216.f,words[0]/16777216.f,words[1]/16777216.f,words[2]/16777216.f};
  }
  static Detail Read(HapticFrame frame) {
    Detail d;
    const auto word=[](float v){return static_cast<unsigned>(std::lround(HapticUnit(v)*16777216.f))&0xffffffu;};
    const unsigned header=word(frame.low);
    d.mode=header&3;
    if (d.mode==3) return {};
    if (d.mode==2) d.hit=static_cast<int>(header>>20)-1;
    const unsigned mask=(d.mode==2 ? header&0xfffffu : header)>>2;
    const unsigned bits=Bits(mask),words[]{word(frame.high),word(frame.left),word(frame.right)};
    unsigned pos=0;
    for (int i=0;i<2*count;++i) if (mask&(1u<<i)) {
      unsigned q=0;
      for (unsigned b=0;b<bits;++b,++pos) q|=((words[pos/24]>>(pos%24))&1u)<<b;
      d.values[i]=q/static_cast<float>((1u<<bits)-1);
    }
    return d;
  }
};

static Signals VoiceLevels(const Profile& p,const SeatEffects& e,int mode) {
  Signals out{};
  for (const auto& cue:Detail::Cues(e,mode)) {
    const int v=cue.voice;
    if ((v==6 && !p.landing) || (v==7 && !p.damage) || (mode && !v)) continue;
    const int override=p.effects.level[cue.kind];
    const float value=Detail::Signal(cue,e,override>=0);
    out[v]=std::max(out[v],value*(override<0 ? Detail::Gain(p,v) : override)*.01f);
  }
  return out;
}

// Eleven event amplitudes and a combined activity/hit byte fit in the four
// normalized relay floats. Each component carries three exactly representable bytes.
HapticFrame Profile::AudioFrame(const SeatEffects& e,int mode) const {
  if (muted || mode<0 || mode>2 || !activity[mode] || (!mode && !ship) || (mode==1 && !srv)) return {};
  if (detailed()) return Detail::Pack(*this,e,mode);
  auto levels=VoiceLevels(*this,e,mode);
  const int hit_channel=levels[7] ? PickHitChannel(*this,e) : -1;
  if (hit_channel<0) levels[7]=0;
  unsigned data[12]{};
  bool active = false;
  for (int i=0;i<voices;++i) {
    data[i]=static_cast<unsigned>(std::lround(HapticUnit(levels[i])*255.f));
    if (!data[i] && levels[i]>0) data[i]=1;
    active |= data[i]!=0;
  }
  if (!active) return {};
  data[11]=static_cast<unsigned>(mode);
  if (data[7] && hit_channel >= 0) data[11] |= static_cast<unsigned>(hit_channel) << 2;
  const auto pack = [&](int i){return (data[i] | data[i+1]<<8 | data[i+2]<<16)/16777216.f;};
  return {pack(0),pack(3),pack(6),pack(9)};
}

static float AudioTargets(const Profile& p,HapticFrame audio,std::array<Levels,voices>& targets) {
  const auto channels=p.zones.size();
  if (!channels || channels > 8) return 0.f;
  unsigned data[12]{};
  int n=0;
  for (float v : {audio.low,audio.high,audio.left,audio.right}) {
    const auto rounded = std::lround(HapticUnit(v)*16777216.f);
    unsigned word = static_cast<unsigned>(std::clamp(rounded, 0L, 16777215L));
    for (int i=0;i<3;++i) { data[n++]=word&255; word>>=8; }
  }
  const bool custom=p.detailed();
  const auto detail=custom ? Detail::Read(audio) : Detail{};
  const unsigned mode=custom ? static_cast<unsigned>(detail.mode) : data[11]&3;
  float maximum=0;
  if (mode<3 && !p.muted) for (unsigned c=0;c<channels;++c) {
    const char zone=p.zones[c];
    if (zone=='X') continue;
    const float gain=p.gain*.01f*p.activity[mode]*.01f*p.motors.gain(mode,c);
    const auto signals=custom ? detail.LevelsFor(p,c) : Signals{};
    float sum=0, peak=0;
    for (int i=0;i<voices;++i) {
      const float signal=custom ? signals[i] : data[i]/255.f;
      if (!signal || !(p.events[c] & (1<<i))) continue;
      if (i==6 && zone=='B') continue;
      if (!custom && i==7 && (c!=(data[11]>>2) || (zone=='P' && p.zones.find_first_of("BA")!=p.zones.npos))) continue;
      const float level=signal*gain*(i==8 && zone=='P' && p.zones.find_first_of("BA")!=p.zones.npos ? .45f : 1.f);
      targets[i][c]=level;
      sum+=level;
      peak=std::max(peak,level);
    }
    maximum=std::max(maximum,peak);
    // Simultaneous tones share the strongest event's headroom.
    if (sum>peak) for (auto& target : targets) target[c]*=peak/sum;
  }
  return maximum;
}

float Profile::Peak(const SeatEffects& e,int mode,std::uint32_t* voices_active) const {
  if (IsAudio(model)) {
    std::array<Levels,voices> targets{};
    const float peak=AudioTargets(*this,AudioFrame(e,mode),targets);
    if (voices_active) for (int i=0;i<voices;++i)
      if (std::any_of(targets[i].begin(),targets[i].end(),[](float v){return v>0;})) *voices_active|=1u<<i;
    return peak;
  }
  const auto levels=Channels(Mix(e,mode));
  return *std::max_element(levels.begin(),levels.end());
}

void Tone::Render(float* out,unsigned frames,unsigned rate,const Profile& p,HapticFrame audio) {
  const auto channels=p.zones.size();
  if (!out || !frames || !rate || !channels || channels > 8) return;
  std::array<Levels,voices> targets{};
  AudioTargets(p,audio,targets);
  const bool travel_target = *std::max_element(targets[9].begin(),targets[9].end()) > 0;
  const bool travel_fading = *std::max_element(previous[9].begin(),previous[9].end()) >= .00001f;
  const bool sweeping = p.sweep && (travel_target || travel_fading);
  if (!sweeping) travel_seconds = 0;
  std::fill_n(out,frames*channels,0.f);
  constexpr double tau=6.283185307179586;
  const float alpha = std::min(1.f, 1000.f / (3.f * rate));
  for (int i=0;i<voices;++i) {
    const int base=p.tones[i] ? p.tones[i] : p.hz;
    auto& last_voice=previous[i];
    if (*std::max_element(targets[i].begin(),targets[i].end())==0 &&
        *std::max_element(last_voice.begin(),last_voice.end())<.00001f) {
      last_voice={};
      if (i == 9) travel_seconds = 0;
      phases[i]=std::fmod(phases[i]+tau*base*frames/rate,tau);
      continue;
    }
    for (unsigned f=0;f<frames;++f) {
      double frequency=base;
      if (i==9 && sweeping) {
        frequency+=(p.sweep-base)*std::min(1.,travel_seconds/2.);
        if (travel_target) travel_seconds+=1./rate;
      }
      const auto sample=static_cast<float>(std::sin(phases[i]));
      phases[i]+=tau*frequency/rate;
      if (phases[i]>=tau) phases[i]-=tau;
      for (unsigned c=0;c<channels;++c) {
        last_voice[c]+=(targets[i][c]-last_voice[c])*alpha;
        out[f*channels+c]+=sample*last_voice[c];
      }
    }
  }
}

HapticFrame Profile::Mix(const SeatEffects& e, int mode) const {
  if (muted || mode < 0 || mode > 2 || !activity[mode]) return {};
  if (detailed()) return AudioFrame(e,mode);
  const auto v=VoiceLevels(*this,e,mode);
  float pan = 0, back = 0, hit = 0, index = 0;
  if (mode == 0 && ship) {
    pan = back = std::max({v[0],v[1],v[2],v[3],v[9],v[10]});
    pan = std::max(pan, v[8]*(zones.find_first_of("BA")==zones.npos ? 1.f : .45f));
    back = std::max(back, v[8]);
  } else if (mode == 1 && srv) {
    pan = back = std::max(v[4],v[5]);
  } else if (mode == 2) {
    if (landing) pan = v[6];
    if (damage && e.hit > 0) {
      const int target = PickHitChannel(*this, e);
      if (target >= 0) {
        index = target / 8.0f;
        hit = v[7];
      }
    }
  }
  if (pan == 0 && back == 0 && hit == 0) return {};
  // Only on-foot hits need the fourth relay channel for a motor index.
  const float scale = activity[mode]*.01f;
  return {pan*scale,back*scale,hit*scale,hit > 0 ? index : mode == 1 ? .25f : mode == 2 ? .5f : 0.f};
}

Levels Profile::Channels(HapticFrame mix) const {
  Levels levels{};
  const bool custom=detailed();
  const auto detail=custom ? Detail::Read(mix) : Detail{};
  const int mode = custom ? detail.mode : mix.left > 0 || mix.right == .5f ? 2 : mix.right == .25f ? 1 : 0;
  for (unsigned i=0; i<zones.size(); ++i) {
    const char z = zones[i];
    if (z == 'X') continue;
    float value = z == 'P' ? mix.low : z == 'B' ? mix.high : std::max(mix.low,mix.high);
    if (custom) {
      auto signals=detail.LevelsFor(*this,i);
      if (z=='B') signals[6]=0;
      if (z=='P' && zones.find_first_of("BA")!=zones.npos) signals[8]*=.45f;
      value=*std::max_element(signals.begin(),signals.end())*activity[mode]*.01f;
    } else if (mix.left > 0 && i == static_cast<unsigned>(std::lround(mix.right*8))) value = std::max(value, mix.left);
    levels[i] = HapticUnit(value)*gain*.01f*motors.gain(mode,i);
    // A routed HF8 event needs at least one whole percent on the serial link.
    if (model==HF8 && levels[i]>0) levels[i]=std::max(.01f,levels[i]);
  }
  return levels;
}

std::array<unsigned char,9> JetPadReport(const Levels& levels) {
  // Gametrix USB output format, https://github.com/STG-44/jetseat-massage/blob/main/PROTOCOL.md
  // Left/right pairs from pan to upper back. Leave both service bytes zero.
  std::uint32_t words[2]{};
  for (unsigned i=0;i<6;++i)
    words[i/4] |= static_cast<std::uint32_t>(std::max(levels[i]>0 ? 1L : 0L,std::lround(HapticUnit(levels[i])*255))) << (8*(i%4));
  constexpr std::uint32_t constants[]{0x9f3be6c9,0x4502ab6f,0x80944295,0xe0f578ec,
                                      0x1907fa1f,0x439e493a,0x6401749d,0x99447f2b};
  for (unsigned i=0;i<64;++i) {
    const auto x=words[i%2];
    words[1-i%2] += x + ((x>>8) ^ (x<<6)) + constants[i%8] + i;
  }
  std::array<unsigned char,9> report{};
  for (unsigned i=0;i<8;++i) report[i+1]=static_cast<unsigned char>(words[i/4] >> (8*(i%4)));
  return report;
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
  if (!out || !frames || !rate || !channels || channels > 8) return;
  constexpr double tau = 6.283185307179586;
  const float alpha = std::min(1.0f, 1000.0f / (3.0f * rate));
  for (unsigned i=0; i<frames; ++i) {
    const auto tone = static_cast<float>(std::sin(phase));
    phase += tau*hz/rate;
    if (phase >= tau) phase -= tau;
    for (unsigned c=0; c<channels; ++c) {
      last[c] += (levels[c]-last[c]) * alpha;
      *out++ = tone * last[c];
    }
  }
}
}
