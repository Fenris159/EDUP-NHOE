#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace edtrace {
using XboxRumbleReport = std::array<unsigned char, 9>;
inline constexpr XboxRumbleReport kXboxRumbleStop{{3, 15, 0, 0, 0, 0, 0, 0, 0}};

class XboxRumbleQueue {
 public:
  void Clear() noexcept {
    head_ = size_ = 0;
    last_write_ = 0;
    last_ = kXboxRumbleStop;
  }

  void Push(const XboxRumbleReport& report) noexcept {
    if (size_) {
      auto& tail = reports_[(head_ + size_ - 1) % reports_.size()];
      if (tail == report) return;
      if (tail != kXboxRumbleStop && size_ > 1) {
        auto& peak=reports_[(head_+size_-2)%reports_.size()];
        if (peak!=kXboxRumbleStop) {
          for (unsigned i=2;i<=5;++i) if (tail[i]>peak[i]) peak[i]=tail[i];
          tail=report;
          return;
        }
      }
    }
    // A blocked writer must not replay an unbounded history of old pulses.
    if (size_ == reports_.size()) head_ = size_ = 0;
    reports_[(head_ + size_++) % reports_.size()] = report;
  }

  bool Take(std::uint64_t now, XboxRumbleReport& report, std::uint32_t& wait_ms) noexcept {
    while (size_) {
      const bool vibrating = last_ != kXboxRumbleStop;
      const auto elapsed = now - last_write_;
      // The controller holds a level for 200 ms. Repeating it on every game frame floods Bluetooth.
      if (vibrating && reports_[head_] == last_ && elapsed < 50) {
        Pop();
        continue;
      }
      const unsigned minimum = vibrating ? 8 : 0;
      if (elapsed < minimum) {
        wait_ms = minimum - static_cast<std::uint32_t>(elapsed);
        return false;
      }
      report = reports_[head_];
      Pop();
      last_ = report;
      last_write_ = now;
      // Drain queued transitions promptly. A stop briefly following a pulse
      // will be held by the minimum on-time on the next iteration.
      if (size_) wait_ms = 0;
      return true;
    }
    return false;
  }

 private:
  void Pop() noexcept {
    head_ = (head_ + 1) % reports_.size();
    --size_;
  }
  std::array<XboxRumbleReport, 16> reports_{};
  std::size_t head_ = 0, size_ = 0;
  std::uint64_t last_write_ = 0;
  XboxRumbleReport last_ = kXboxRumbleStop;
};
}
