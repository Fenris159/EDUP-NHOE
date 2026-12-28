#pragma once

#include "edtrace/haptic_frame.hpp"
#include <algorithm>
#include <array>
#include <cstdint>

namespace edtrace {
using XboxRumbleReport = std::array<unsigned char, 9>;
inline constexpr XboxRumbleReport kXboxRumbleStop{{3, 15, 0, 0, 0, 0, 0, 0, 0}};
inline XboxRumbleReport XboxRumble(HapticFrame frame, unsigned milliseconds) noexcept {
  const auto amplitude = [](float value) { return static_cast<unsigned char>(HapticUnit(value) * 100.f + 0.5f); };
  const XboxRumbleReport report{{3, 15, amplitude(frame.left), amplitude(frame.right),
                                 amplitude(frame.low), amplitude(frame.high),
                                 static_cast<unsigned char>(std::min(255u, (milliseconds + 9u) / 10u)), 0, 0}};
  return report[6] && (report[2] || report[3] || report[4] || report[5]) ? report : kXboxRumbleStop;
}

// The controller acknowledges each report over Bluetooth, about 27 ms apart on
// an Elite Series 2. The host queues anything faster without reporting it, so
// the motors fall behind the game and keep playing after it stops. Send the
// newest levels at a rate the link sustains instead of every level in order.
// Other Bluetooth gamepads share the problem and use this queue for pacing.
class XboxRumbleQueue {
 public:
  static constexpr std::uint64_t kLinkMs = 32;
  explicit XboxRumbleQueue(std::uint64_t link_ms = kLinkMs) noexcept : link_ms_(link_ms) {}
  // Forget the controller's state after a reconnect or failed write.
  void Clear() noexcept { *this = XboxRumbleQueue(link_ms_); }
  // Drop unsent pulses, but keep pacing against reports already sent.
  void Flush() noexcept { held_ = {}; }

  void Push(const XboxRumbleReport& report) noexcept {
    latest_ = report;
    pending_ = true;
    if (report[6]) duration_ = report[6];
    for (unsigned i = 2; i <= 5; ++i)
      if (report[i] > held_[i] && (!last_[i] || report[i] >= last_[i] + kHit)) held_[i] = report[i];
  }

  bool Take(std::uint64_t now, XboxRumbleReport& report, std::uint32_t& wait_ms) noexcept {
    if (!pending_) return false;
    auto next = latest_;
    bool urgent = !known_;
    for (unsigned i = 2; i <= 5; ++i) {
      // Keep a start or hit that ended before it could be sent.
      next[i] = std::max(next[i], held_[i]);
      urgent |= held_[i] || (!next[i] && last_[i]);
    }
    if (next != kXboxRumbleStop) next[6] = duration_;
    if (known_ && next == last_ && (next == kXboxRumbleStop || now - last_write_ < kRefreshMs)) {
      pending_ = false;
      return false;
    }
    // Starts, stops and hits may follow one report still in flight. Other changes wait for a clear link.
    auto due = urgent ? link_free_ - std::min(link_free_, link_ms_) : link_free_;
    if (last_ != kXboxRumbleStop) due = std::max(due, last_write_ + kPulseMs);
    if (now < due) {
      wait_ms = static_cast<std::uint32_t>(due - now);
      return false;
    }
    report = last_ = next;
    last_write_ = now;
    link_free_ = std::max(now, link_free_) + link_ms_;
    known_ = true;
    held_ = {};
    pending_ = next != latest_;
    if (pending_) wait_ms = 0;
    return true;
  }

 private:
  static constexpr std::uint64_t kRefreshMs = 50, kPulseMs = 8;
  static constexpr unsigned kHit = 15;
  XboxRumbleReport latest_ = kXboxRumbleStop, last_ = kXboxRumbleStop, held_{};
  std::uint64_t link_ms_, last_write_ = 0, link_free_ = 0;
  unsigned char duration_ = 0;
  bool pending_ = false, known_ = false;
};
}
