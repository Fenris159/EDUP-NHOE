#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace edtrace {

// Wwise v135 AkTransform layout statically verified in EliteDangerous64.exe:
// 0x14080eba0 (listener transform packing) and 0x144a28940 (SetPositionInternal
// finite checks on [rdx+0x18], [rdx+0x1c], [rdx+0x20]).
struct AkTransform {
  float orientation_front[3];  // +0x00 .. +0x08
  float orientation_top[3];    // +0x0C .. +0x14
  float position[3];           // +0x18 .. +0x20
};
static_assert(sizeof(AkTransform) == 36, "Wwise v135 AkTransform must be 36 bytes");

struct SpatialSample {
  bool valid = false;
  float distance = -1.0f;
  float azimuth = 0.0f;  // [-1.0 = hard left, +1.0 = hard right]
};

// Lock-free, zero-allocation O(1) spatial cache for high-frequency Wwise
// SetPosition / SetMultiplePositions updates. Keeps transform updates completely
// out of the bounded discrete event queue so high emitter rates never cause
// queue drops or runtime faults.
// Payload words use std::atomic<std::uint64_t> relaxed accesses inside a
// seqlock with acquire/release fences so concurrent reads and writes are free
// of C++ data races.
class SpatialCache {
 public:
  // Verified at 0x14080a480: Elite registers IDs 1..8 and calls
  // AK::SoundEngine::SetDefaultListeners({1}, 1).
  static constexpr std::uint64_t kPlayerListenerId = 1;
  static constexpr std::size_t kBuckets = 4096;
  static constexpr std::size_t kMaxMultiScan = 64;

  void Reset() noexcept {
    ListenerState empty{};
    WriteSlot(listener_seq_, listener_data_, empty);
    for (auto& slot : emitters_) {
      EmitterState cleared{};
      WriteSlot(slot.seq, slot.data, cleared);
    }
  }

  void UpdateSingle(std::uint64_t object, const AkTransform& transform) noexcept {
    if (!FiniteVec3(transform.position)) return;
    if (object == kPlayerListenerId) {
      ListenerState next{};
      next.valid = 1;
      next.pos[0] = transform.position[0];
      next.pos[1] = transform.position[1];
      next.pos[2] = transform.position[2];
      // Wwise uses a left-handed coordinate frame (+X right, +Y top, +Z front),
      // so Right = normalize(Top x Front).
      float rx = 1.0f, ry = 0.0f, rz = 0.0f;
      if (FiniteVec3(transform.orientation_front) && FiniteVec3(transform.orientation_top)) {
        const float fx = transform.orientation_front[0];
        const float fy = transform.orientation_front[1];
        const float fz = transform.orientation_front[2];
        const float tx = transform.orientation_top[0];
        const float ty = transform.orientation_top[1];
        const float tz = transform.orientation_top[2];
        const float cx = ty * fz - tz * fy;
        const float cy = tz * fx - tx * fz;
        const float cz = tx * fy - ty * fx;
        const float len2 = cx * cx + cy * cy + cz * cz;
        if (std::isfinite(len2) && len2 > 1e-8f) {
          const float inv = 1.0f / std::sqrt(len2);
          rx = cx * inv;
          ry = cy * inv;
          rz = cz * inv;
        }
      }
      next.right[0] = rx;
      next.right[1] = ry;
      next.right[2] = rz;
      WriteSlot(listener_seq_, listener_data_, next);
      return;
    }
    if (!object || object == ~std::uint64_t{0}) return;
    auto& slot = emitters_[Bucket(object)];
    EmitterState next{};
    next.object = object;
    next.pos[0] = transform.position[0];
    next.pos[1] = transform.position[1];
    next.pos[2] = transform.position[2];
    next.valid = 1;
    WriteSlot(slot.seq, slot.data, next);
  }

  void UpdateMultiple(std::uint64_t object, const AkTransform* transforms, std::uint16_t count) noexcept {
    if (!transforms || !count || !object || object == ~std::uint64_t{0}) return;
    const std::size_t limit = count < kMaxMultiScan ? static_cast<std::size_t>(count) : kMaxMultiScan;
    ListenerState listener{};
    const bool has_listener = ReadSlot(listener_seq_, listener_data_, listener) && listener.valid != 0;
    bool found = false;
    float best_d2 = 0.0f;
    AkTransform best{};
    for (std::size_t i = 0; i < limit; ++i) {
      if (!FiniteVec3(transforms[i].position)) continue;
      if (!has_listener) {
        best = transforms[i];
        found = true;
        break;
      }
      const float dx = transforms[i].position[0] - listener.pos[0];
      const float dy = transforms[i].position[1] - listener.pos[1];
      const float dz = transforms[i].position[2] - listener.pos[2];
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (!std::isfinite(d2)) continue;
      if (!found || d2 < best_d2) {
        best_d2 = d2;
        best = transforms[i];
        found = true;
      }
    }
    if (found) UpdateSingle(object, best);
  }

  void Remove(std::uint64_t object) noexcept {
    if (object == kPlayerListenerId) {
      ListenerState empty{};
      WriteSlot(listener_seq_, listener_data_, empty);
      return;
    }
    if (!object || object == ~std::uint64_t{0}) return;
    auto& slot = emitters_[Bucket(object)];
    EmitterState current{};
    if (ReadSlot(slot.seq, slot.data, current) && current.valid && current.object == object) {
      EmitterState cleared{};
      WriteSlot(slot.seq, slot.data, cleared);
    }
  }

  SpatialSample Query(std::uint64_t object) const noexcept {
    if (!object || object == ~std::uint64_t{0}) return {};
    ListenerState listener{};
    if (!ReadSlot(listener_seq_, listener_data_, listener) || !listener.valid) return {};
    if (object == kPlayerListenerId) return {true, 0.0f, 0.0f};
    const auto& slot = emitters_[Bucket(object)];
    EmitterState emitter{};
    if (!ReadSlot(slot.seq, slot.data, emitter) || !emitter.valid || emitter.object != object) return {};
    const float dx = emitter.pos[0] - listener.pos[0];
    const float dy = emitter.pos[1] - listener.pos[1];
    const float dz = emitter.pos[2] - listener.pos[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (!std::isfinite(d2) || d2 < 0.0f) return {};
    const float distance = std::sqrt(d2);
    float azimuth = 0.0f;
    if (distance > 1e-4f) {
      const float dot = (dx * listener.right[0] + dy * listener.right[1] + dz * listener.right[2]) / distance;
      if (std::isfinite(dot)) azimuth = dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot);
    }
    return {true, distance, azimuth};
  }

 private:
  struct ListenerState {
    float pos[3];
    float right[3];
    std::uint32_t valid;
    std::uint32_t pad;
  };
  struct EmitterState {
    std::uint64_t object;
    float pos[3];
    std::uint32_t valid;
  };
  static_assert(std::is_trivial_v<ListenerState> && sizeof(ListenerState) == 32);
  static_assert(std::is_trivial_v<EmitterState> && sizeof(EmitterState) == 24);
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

  template <std::size_t Words>
  struct AtomicWords {
    std::array<std::atomic<std::uint64_t>, Words> words{};
  };
  struct EmitterSlot {
    std::atomic<std::uint64_t> seq{0};
    AtomicWords<sizeof(EmitterState) / sizeof(std::uint64_t)> data{};
  };

  static bool FiniteVec3(const float v[3]) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
  }
  static std::size_t Bucket(std::uint64_t object) noexcept {
    return static_cast<std::size_t>((object * 11400714819323198485ULL) >> 52) & (kBuckets - 1);
  }
  template <typename T, std::size_t Words>
  static void WriteSlot(std::atomic<std::uint64_t>& seq, AtomicWords<Words>& storage, const T& value) noexcept {
    static_assert(sizeof(T) == Words * sizeof(std::uint64_t));
    std::array<std::uint64_t, Words> raw{};
    std::memcpy(raw.data(), &value, sizeof(T));
    std::uint64_t current = seq.load(std::memory_order_relaxed);
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
      if (current & 1u) {
        current = seq.load(std::memory_order_relaxed);
        continue;
      }
      if (seq.compare_exchange_weak(current, current + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
        for (std::size_t i = 0; i < Words; ++i) storage.words[i].store(raw[i], std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        seq.store(current + 2, std::memory_order_release);
        return;
      }
    }
  }
  template <typename T, std::size_t Words>
  static bool ReadSlot(const std::atomic<std::uint64_t>& seq, const AtomicWords<Words>& storage, T& out) noexcept {
    static_assert(sizeof(T) == Words * sizeof(std::uint64_t));
    std::array<std::uint64_t, Words> raw{};
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
      const std::uint64_t before = seq.load(std::memory_order_acquire);
      if (before & 1u) continue;
      for (std::size_t i = 0; i < Words; ++i) raw[i] = storage.words[i].load(std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_acquire);
      if (seq.load(std::memory_order_relaxed) == before) {
        std::memcpy(&out, raw.data(), sizeof(T));
        return true;
      }
    }
    return false;
  }

  std::atomic<std::uint64_t> listener_seq_{0};
  AtomicWords<sizeof(ListenerState) / sizeof(std::uint64_t)> listener_data_{};
  std::array<EmitterSlot, kBuckets> emitters_{};
};

}  // namespace edtrace
