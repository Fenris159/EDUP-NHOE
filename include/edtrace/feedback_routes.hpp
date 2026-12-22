#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <charconv>

namespace edtrace {
struct FeedbackRoute {
  char id[kControllerIdCapacity]{};
  // Ship, SRV, foot, native mix, movement, weapons, impacts, other.
  int gain[8]{100,100,100,100,100,100,100,100};
  fx::Overrides effects{};
  MotorBanks<4> motors{};
  int master=100;
  bool owns_levels=false;

  bool ParseLevels(std::string_view text) {
    if (text.front()=='v' || text.front()=='t') {
      owns_levels=text.front()=='t';
      const auto end=text.find(',');
      const auto r=std::from_chars(text.data()+1,text.data()+text.size(),master);
      if (r.ec!=std::errc{} || r.ptr!=text.data()+text.substr(0,end).size() || master<0 || master>100) return false;
      if (end==text.npos) return true;
      text.remove_prefix(end+1);
    }
    if (text.substr(0,2)=="fx") {
      const auto split=text.find(",m");
      if (!effects.Parse(text.substr(0,split))) return false;
      if (split==text.npos) return true;
      text.remove_prefix(split+1);
    }
    return ParseMix(text,motors);
  }
};

struct FeedbackRoutes {
  constexpr FeedbackRoutes() noexcept {}
  static constexpr unsigned capacity = 16;
  FeedbackRoute rows[capacity]{};
  unsigned count = 0;

  static bool NeedsNativeHid(std::string_view id) {
    return SteamMotorMask(id) || (IsLinuxControllerId(id) && FlightStickForId(id));
  }
  bool NeedsNativeHid() const {
    for (unsigned i = 0; i < count; ++i) if (NeedsNativeHid(rows[i].id)) return true;
    return false;
  }
  static bool NeedsExpandedProfiles(std::string_view id) {
    const auto* model = FlightStickForId(id);
    if (!model) return false;
    if (IsLinuxControllerId(id)) return !model->ursaMinorStick();
    return model->combatThrottle() || model->mtp() || model->navos() || model->product == 0x3331 ||
           model->product == 0xbeaa || model->part == 0xbe0f || model->part == 0xbf03 || model->part == 0xb955;
  }
  bool NeedsExpandedProfiles() const {
    for (unsigned i = 0; i < count; ++i) {
      const auto& row = rows[i];
      if (NeedsExpandedProfiles(row.id) || row.owns_levels || row.master != 100 || row.effects.active() || !EncodeMix(row.motors).empty()) return true;
    }
    return false;
  }
  int Find(std::string_view id) const {
    for (unsigned i = 0; i < count; ++i) if (ControllerEqualsIgnoreCase(id, rows[i].id)) return static_cast<int>(i);
    return -1;
  }
  bool Add(std::string_view id) {
    if (count == capacity || id.size() >= kControllerIdCapacity || Find(id) >= 0) return false;
    const auto* stick = FlightStickForId(id);
    const bool linux_pad = IsLinuxControllerId(id);
    if ((!stick && !linux_pad && !SteamMotorMask(id) && !IsGameInputRumbleId(id) && !IsFfbControllerId(id)) || stick == &kWinwingAll) return false;
    if (count && IsLinuxControllerId(rows[0].id) != linux_pad) return false;
    for (unsigned i = 0; i < count; ++i) {
      std::string_view other(rows[i].id);
      if (SteamMotorMask(id) || SteamMotorMask(other)) {
        const auto peer = SteamMotorMask(id) ? other : id;
        if (SteamMotorMask(peer) && ControllerEqualsIgnoreCase(SteamEndpoint(id), SteamEndpoint(other))) return false;
        if (IsLinuxControllerId(peer) && !SteamMotorMask(peer)) {
          for (auto pid : {0x11ff,0x1302,0x1303,0x1304,0x1305}) {
            const auto prefix = EncodeControllerId(kLinuxControllerPrefix, std::to_string(0x28de)+"/"+std::to_string(pid)+"/");
            if (ControllerHasPrefix(peer,prefix)) return false;
          }
        }
        std::uint16_t vendor{}, product{};
        if (ExtractControllerVidPid(peer, vendor, product) && vendor == 0x28de &&
            (product == 0x11ff || (product >= 0x1302 && product <= 0x1305))) return false;
      }
      if ((IsDirectInputFfbId(id) && IsDirectInputFfbId(other)) ||
          (IsGameInputFfbId(id) && IsGameInputFfbId(other))) return false;
      if (!stick && !FlightStickForId(other) && ControllerEqualsIgnoreCase(id.substr(id.find(':')+1), other.substr(other.find(':')+1))) return false;
      const auto* hid = stick ? stick : FlightStickForId(other);
      std::uint16_t vid{}, pid{};
      if (hid && ExtractControllerVidPid(stick ? other : id, vid, pid) && hid->matches(vid,pid)) return false;
    }
    auto& row = rows[count++];
    row = {};
    std::transform(id.begin(), id.end(), row.id, ControllerLower);
    return true;
  }
  bool Parse(std::string_view text) {
    count = 0;
    if (text.substr(0,6) != "multi|") return false;
    text.remove_prefix(6);
    for (;;) {
      const auto pos = text.find('|');
      auto item = text.substr(0,pos);
      const auto comma = item.find(',');
      if (comma == item.npos || item.back() == ',' || !Add(item.substr(0,comma))) { count = 0; return false; }
      item.remove_prefix(comma+1);
      for (auto& v : rows[count-1].gain) {
        auto stop = item.find(',');
        if (stop == item.npos) stop = item.size();
        auto value = std::from_chars(item.data(),item.data()+stop,v);
        if (value.ec != std::errc{} || value.ptr != item.data()+stop || v < 0 || v > 100) { count = 0; return false; }
        item.remove_prefix(stop + (stop < item.size()));
      }
      if (!item.empty() && !rows[count-1].ParseLevels(item)) { count = 0; return false; }
      if (pos == text.npos) return true;
      text.remove_prefix(pos+1);
    }
  }
  std::string Encode() const {
    std::string text = "multi";
    for (unsigned i=0; i<count; ++i) {
      text += '|';
      text += rows[i].id;
      for (int v : rows[i].gain) text += ',' + std::to_string(v);
      if (rows[i].owns_levels || rows[i].master!=100) text+=(rows[i].owns_levels ? ",t" : ",v")+std::to_string(rows[i].master);
      if (rows[i].effects.active()) text += ',' + rows[i].effects.Encode();
      const auto mix=EncodeMix(rows[i].motors);
      if (!mix.empty()) text+=','+mix;
    }
    return text;
  }
};
}
