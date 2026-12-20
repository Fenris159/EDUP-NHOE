#pragma once

#include "edtrace/controller_choice.hpp"
#include "edtrace/haptic_frame.hpp"
#include <charconv>

namespace edtrace {
struct FeedbackRoute {
  char id[kControllerIdCapacity]{};
  // Ship, SRV, foot, native mix, movement, weapons, impacts, other.
  int gain[8]{100,100,100,100,100,100,100,100};
};

struct FeedbackRoutes {
  static constexpr unsigned capacity = 16;
  FeedbackRoute rows[capacity]{};
  unsigned count = 0;

  int Find(std::string_view id) const {
    for (unsigned i = 0; i < count; ++i) if (ControllerEqualsIgnoreCase(id, rows[i].id)) return static_cast<int>(i);
    return -1;
  }
  bool Add(std::string_view id) {
    if (count == capacity || id.size() >= kControllerIdCapacity || Find(id) >= 0) return false;
    const auto* stick = FlightStickForId(id);
    const bool linux_pad = IsLinuxControllerId(id);
    if ((!stick && !linux_pad && !IsGameInputRumbleId(id) && !IsFfbControllerId(id)) || stick == &kWinwingAll) return false;
    if (count && IsLinuxControllerId(rows[0].id) != linux_pad) return false;
    for (unsigned i = 0; i < count; ++i) {
      std::string_view other(rows[i].id);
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
      if (!item.empty()) { count = 0; return false; }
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
    }
    return text;
  }
};
}
