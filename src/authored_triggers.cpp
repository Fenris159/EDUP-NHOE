#include "edtrace/authored_triggers.hpp"
#include "edtrace/authored_trigger_profile.hpp"
#include "edtrace/feedback_mix.hpp"
#include "edtrace/ship_weapon_haptics.hpp"
#include "edtrace/source_identity.hpp"
#include "MinHook.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

namespace edtrace { namespace {
using Init = std::uint32_t (WINAPI*)(void*, void*, void*, void*, void*);
using Frame = void (WINAPI*)(void*);
using Term = std::uint32_t (WINAPI*)(void*, void*);
using Consume = void (WINAPI*)(void*, void*, std::uint64_t);
using Execute = void (WINAPI*)(void*, void*);
static_assert(sizeof(void*) == 8 && std::atomic<Init>::is_always_lock_free);
static_assert(std::atomic<Frame>::is_always_lock_free && std::atomic<Term>::is_always_lock_free &&
              std::atomic<Execute>::is_always_lock_free &&
              std::atomic<MotionExecuteObserver>::is_always_lock_free);
static_assert(std::atomic<std::uintptr_t>::is_always_lock_free &&
              std::atomic<std::uint64_t>::is_always_lock_free);
constexpr std::size_t capacity = 32;
std::array<std::atomic<std::uintptr_t>, capacity> contexts{};
std::atomic<Init> original_init{nullptr};
std::atomic<Frame> original_frame{nullptr};
std::atomic<Term> original_term{nullptr};
std::atomic<Consume> original_consume{nullptr};
std::atomic<Execute> original_execute{nullptr};
std::atomic<MotionExecuteObserver> execute_observer{nullptr};
std::atomic<bool> accepting{false}, ready{false}, fixture{false}, owns_execute{false};
std::atomic<DWORD> started{0}, error{ERROR_NOT_READY}, installed_mask{0};
std::atomic<std::uint64_t> init_calls{0}, negotiated{0}, initialization_failures{0};
std::atomic<std::uint64_t> context_overflows{0}, frame_calls{0}, valid_frames{0}, unknown_frames{0};
std::atomic<std::uint64_t> two_channel_frames{0}, nonfinite_frames{0}, clamped_channels{0}, term_calls{0};
std::atomic<std::uint64_t> consume_two{0}, consume_four{0};
constexpr std::uintptr_t default_execute_rva = 0x4db0d10;
std::uintptr_t expected_vtable = 0, expected_init_return = 0, verified_image_base = 0;
SourceIdentityVtables active_identity_vtables{};
thread_local AuthoredTriggerFrame current{};

struct Sink {
  std::uintptr_t vtable;
  std::uint32_t no_data_frames, channels;
  std::uintptr_t values;
  std::uint32_t index, unused;
};
static_assert(offsetof(Sink, channels) == 0xc && offsetof(Sink, values) == 0x10 &&
              offsetof(Sink, index) == 0x18 && sizeof(Sink) == 0x20);

bool Read(std::uintptr_t address, void* destination, std::size_t size) noexcept {
  if (!address || address > std::numeric_limits<std::uintptr_t>::max() - size) return false;
  SIZE_T count = 0;
  return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), destination,
                           size, &count) && count == size;
}
bool ReadTarget(void*, std::uintptr_t address, void* destination, std::size_t size) noexcept {
  return Read(address, destination, size);
}
bool SinkHeader(void* self, Sink& sink) noexcept {
  return Read(reinterpret_cast<std::uintptr_t>(self), &sink, sizeof(sink)) &&
         sink.vtable == expected_vtable && sink.index == 1;
}
bool Known(std::uintptr_t self) noexcept {
  for (auto& slot : contexts) if (slot.load(std::memory_order_acquire) == self) return true;
  return false;
}
bool Remember(std::uintptr_t self) noexcept {
  if (Known(self)) return true;
  for (auto& slot : contexts) {
    std::uintptr_t empty = 0;
    if (slot.compare_exchange_strong(empty, self, std::memory_order_release,
                                    std::memory_order_relaxed)) return true;
    if (empty == self) return true;
  }
  context_overflows.fetch_add(1, std::memory_order_relaxed);
  return false;
}
void Forget(std::uintptr_t self) noexcept {
  for (auto& slot : contexts) {
    auto value = self;
    slot.compare_exchange_strong(value, 0, std::memory_order_acq_rel,
                                std::memory_order_relaxed);
  }
}
float Bound(float value) noexcept {
  if (value < 0.0f) { clamped_channels.fetch_add(1, std::memory_order_relaxed); return 0.0f; }
  if (value > 1.0f) { clamped_channels.fetch_add(1, std::memory_order_relaxed); return 1.0f; }
  return value;
}

std::uint32_t WINAPI Initialize(void* self, void* allocator, void* context,
                                void* parameters, void* format) noexcept {
  const DWORD incoming = GetLastError();
  const auto caller = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  const auto original = original_init.load(std::memory_order_acquire);
  bool changed = false;
  if (accepting.load(std::memory_order_acquire)) {
    init_calls.fetch_add(1, std::memory_order_relaxed);
    Sink sink{};
    std::uint32_t config = 0;
    const auto address = reinterpret_cast<std::uintptr_t>(format);
    if (caller == expected_init_return && SinkHeader(self, sink) && allocator &&
        sink.values == 0 && address && address <= std::numeric_limits<std::uintptr_t>::max() - 8 &&
        Read(address + 4, &config, sizeof(config)) && config == 2) {
      // The native caller owns this writable AkAudioFormat. Its common Init
      // below now allocates four floats and returns the negotiated format to
      // the output graph. Never grow an already allocated two-float array.
      *reinterpret_cast<std::uint32_t*>(address + 4) = 4;
      changed = true;
    }
  }
  SetLastError(incoming);
  const auto result = original(self, allocator, context, parameters, format);
  const DWORD outgoing = GetLastError();
  if (changed && accepting.load(std::memory_order_acquire)) {
    Sink sink{};
    if (result == 1 && SinkHeader(self, sink) && sink.channels == 4 && sink.values &&
        Remember(reinterpret_cast<std::uintptr_t>(self))) {
      negotiated.fetch_add(1, std::memory_order_relaxed);
    } else {
      initialization_failures.fetch_add(1, std::memory_order_relaxed);
    }
  }
  SetLastError(outgoing);
  return result;
}

void WINAPI Update(void* self) noexcept {
  const DWORD incoming = GetLastError();
  const auto saved = current;
  current = {};
  if (accepting.load(std::memory_order_acquire)) {
    frame_calls.fetch_add(1, std::memory_order_relaxed);
    Sink sink{};
    if (SinkHeader(self, sink)) {
      if (sink.channels == 2) two_channel_frames.fetch_add(1, std::memory_order_relaxed);
      if (ready.load(std::memory_order_acquire) && sink.channels == 4 && sink.values &&
          Known(reinterpret_cast<std::uintptr_t>(self)) &&
          sink.values <= std::numeric_limits<std::uintptr_t>::max() - 16) {
        std::array<float, 2> values{};
        if (Read(sink.values + 8, values.data(), sizeof(values))) {
          if (std::isfinite(values[0]) && std::isfinite(values[1])) {
            const float left = Bound(values[0]);
            const float right = Bound(values[1]);
            current = {true, left <= 0.05f ? 0.0f : left, right <= 0.05f ? 0.0f : right};
            valid_frames.fetch_add(1, std::memory_order_relaxed);
          } else nonfinite_frames.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }
    if (!current.valid) unknown_frames.fetch_add(1, std::memory_order_relaxed);
  }
  const auto original = original_frame.load(std::memory_order_acquire);
  SetLastError(incoming);
  original(self);
  const DWORD outgoing = GetLastError();
  current = saved;
  SetLastError(outgoing);
}

void WINAPI ObserveConsume(void* self, void* buffer, std::uint64_t gain) noexcept {
  const DWORD incoming = GetLastError();
  if (accepting.load(std::memory_order_acquire)) {
    Sink sink{}; std::uint32_t config = 0;
    const auto address = reinterpret_cast<std::uintptr_t>(buffer);
    if (SinkHeader(self, sink) && address && address <= std::numeric_limits<std::uintptr_t>::max() - 12 &&
        Read(address + 8, &config, sizeof(config))) {
      if ((config & 255) == 2) consume_two.fetch_add(1, std::memory_order_relaxed);
      if ((config & 255) == 4) consume_four.fetch_add(1, std::memory_order_relaxed);
    }
  }
  SetLastError(incoming);
  original_consume.load(std::memory_order_acquire)(self, buffer, gain);
}

bool WritableRange(std::uintptr_t address, std::size_t bytes) noexcept {
  if (address < 65536 || !bytes || address > std::numeric_limits<std::uintptr_t>::max() - bytes) return false;
  std::uintptr_t cursor = address;
  const std::uintptr_t end = address + bytes;
  while (cursor < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD protect = mbi.Protect & 0xffu;
    const bool writable = protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READWRITE ||
                          protect == PAGE_WRITECOPY || protect == PAGE_EXECUTE_WRITECOPY;
    if (!writable || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    const auto region_end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (region_end <= cursor) return false;
    cursor = region_end;
  }
  return true;
}

void WINAPI ScaleMotionExecute(void* self, void* buffer) noexcept {
  const DWORD incoming = GetLastError();
  SetLastError(incoming);
  original_execute.load(std::memory_order_acquire)(self, buffer);
  const DWORD outgoing = GetLastError();
  const bool controller = ready.load(std::memory_order_acquire);
  const bool seat = routing::seat_enabled.load(std::memory_order_relaxed);
  if (accepting.load(std::memory_order_acquire) && (controller || seat) &&
      verified_image_base && buffer) {
    const auto identity = ObserveSourceIdentity(
        reinterpret_cast<std::uintptr_t>(self), verified_image_base, Read, active_identity_vtables);
    if (identity.status == SourceIdentityStatus::Known) {
      const auto gain = NativeMotionEffectiveGain(identity.sound_id, identity.game_object_id);
      const bool scale = controller && (gain.low != 1.0f || gain.high != 1.0f);
      routing::NativePeak* peak = nullptr;
      if (identity.mute_fade_ratio > 0) {
        switch (ClassifyNativeMotionSound(identity.sound_id)) {
          case NativeMotionCategory::ShipEnginesAndModules:
            peak = identity.sound_id==196214670u ? &routing::seat_environment : &routing::seat_engine;
            break;
          case NativeMotionCategory::DockingAndStations:
            peak = identity.sound_id==551598453u ? &routing::touchdown : &routing::docking;
            break;
          case NativeMotionCategory::ShipWeapons: peak = &routing::seat_weapon; break;
          case NativeMotionCategory::FsdAndSupercruise: peak = &routing::seat_travel; break;
          case NativeMotionCategory::ShipImpacts:
          case NativeMotionCategory::Explosions: peak = &routing::seat_impact; break;
          case NativeMotionCategory::Srv:
            switch (identity.sound_id) {
              case 1029655199u: peak=&routing::seat_jets; break;
              case 614190459u: peak=&routing::srv_shield; break;
              case 278422917u: case 472938264u: case 734432170u: case 792741682u:
              case 929785024u: case 930164147u: peak=&routing::srv_equipment; break;
              case 42053122u: case 137621748u: case 306734221u: case 384611961u: case 401245079u:
              case 411506506u: case 860735002u: case 914498694u: case 1054161041u: peak=&routing::seat_impact; break;
              default: peak=&routing::seat_srv; break;
            }
            break;
          case NativeMotionCategory::ThargoidAndEnvironment:
            peak = &routing::seat_environment;
            break;
          default: break;
        }
      }
      if (scale || peak) {
        struct MotionBufferHeader {
          std::uintptr_t data;
          std::uint32_t config, state;
          std::uint16_t max_frames, valid_frames;
        } header{};
        static_assert(offsetof(MotionBufferHeader, max_frames) == 0x10 &&
                      offsetof(MotionBufferHeader, valid_frames) == 0x12);
        const auto buf_addr = reinterpret_cast<std::uintptr_t>(buffer);
        if (Read(buf_addr, &header, 0x14)) {
          const std::uint32_t channels = header.config & 0xffu;
          const std::size_t total_bytes =
              static_cast<std::size_t>(channels) * header.max_frames * sizeof(float);
          if (channels >= 1 && channels <= 4 && header.max_frames >= 1 && header.max_frames <= 4096 &&
              header.valid_frames >= 1 && header.valid_frames <= header.max_frames &&
              header.data >= 65536 && header.data % alignof(float) == 0 &&
              header.data <= std::numeric_limits<std::uintptr_t>::max() - total_bytes &&
              WritableRange(header.data, total_bytes)) {
            auto* samples = reinterpret_cast<float*>(header.data);
            if (peak) {
              const float db = std::clamp(identity.volume_db, -96.0f, 12.0f);
              const float voice_gain = std::pow(10.0f, db / 20.0f) * HapticUnit(identity.mute_fade_ratio);
              float levels[2]{};
              for (unsigned ch = 0; ch < channels && ch < 2; ++ch) {
                const auto* plane = samples + ch * header.max_frames;
                for (unsigned i = 0; i < header.valid_frames; ++i)
                  levels[ch] = std::max(levels[ch], HapticUnit(std::fabs(plane[i])));
                levels[ch]=HapticUnit(levels[ch]*voice_gain);
              }
              const auto level=std::max(levels[0],levels[1]);
              if (level > 0.02f) {
                const auto now=GetTickCount64();
                if (scale && !gain.low && !gain.high) {
                  peak->muted_low.Record(now,levels[0]);
                  peak->muted_high.Record(now,levels[1]);
                } else {
                  peak->low.Record(now,levels[0]);
                  peak->high.Record(now,levels[1]);
                  peak->scaled_low.Record(now,levels[0]*gain.low);
                  peak->scaled_high.Record(now,levels[1]*gain.high);
                  peak->Record(now,level);
                }
              }
            }
            if (scale) ScaleNativeMotionBuffer(samples, channels, header.max_frames, header.valid_frames,
                                               identity.sound_id, identity.game_object_id);
          }
        }
      }
    }
  }
  if (const auto observer = execute_observer.load(std::memory_order_acquire)) observer(self, buffer);
  SetLastError(outgoing);
}

std::uint32_t WINAPI Terminate(void* self, void* allocator) noexcept {
  const DWORD incoming = GetLastError();
  const auto saved = current;
  current = {};
  if (accepting.load(std::memory_order_acquire)) {
    term_calls.fetch_add(1, std::memory_order_relaxed);
    Forget(reinterpret_cast<std::uintptr_t>(self));
  }
  const auto original = original_term.load(std::memory_order_acquire);
  SetLastError(incoming);
  const auto result = original(self, allocator);
  const DWORD outgoing = GetLastError();
  current = saved;
  SetLastError(outgoing);
  return result;
}

template <typename T> void* Bits(T function) noexcept {
  void* result = nullptr;
  static_assert(sizeof(result) == sizeof(function));
  std::memcpy(&result, &function, sizeof(result));
  return result;
}
template <typename T> T Function(void* address) noexcept {
  T result = nullptr;
  static_assert(sizeof(result) == sizeof(address));
  std::memcpy(&result, &address, sizeof(result));
  return result;
}
template <std::size_t N> bool Match(std::uintptr_t address, const std::array<unsigned char, N>& bytes) noexcept {
  std::array<unsigned char, N> actual{};
  return Read(address, actual.data(), actual.size()) && actual == bytes;
}
DWORD Fail(DWORD value) noexcept {
  accepting.store(false, std::memory_order_release);
  ready.store(false, std::memory_order_release);
  error.store(value, std::memory_order_release);
  return value;
}
DWORD Start(const AuthoredTriggerFixtureTargets& targets, bool controlled) noexcept {
  if (!targets.common_init || !targets.frame_update || !targets.term ||
      !targets.init_return || !targets.vtable) return Fail(ERROR_INVALID_PARAMETER);
  expected_vtable = targets.vtable;
  expected_init_return = targets.init_return;
  fixture.store(controlled, std::memory_order_release);
  const auto initialization = MH_Initialize();
  if (initialization != MH_OK && initialization != MH_ERROR_ALREADY_INITIALIZED)
    return Fail(ERROR_NOT_SUPPORTED);
  std::array<void*, 5> created{};
  std::size_t created_count = 0;
  auto cleanup_created = [&]() noexcept {
    for (std::size_t i = 0; i < created_count; ++i) MH_RemoveHook(created[i]);
    created_count = 0;
    installed_mask.store(0, std::memory_order_release);
  };
  void* trampoline = nullptr;
  if (MH_CreateHook(reinterpret_cast<void*>(targets.common_init), Bits(&Initialize), &trampoline) != MH_OK)
    return Fail(ERROR_NOT_SUPPORTED);
  created[created_count++] = reinterpret_cast<void*>(targets.common_init);
  original_init.store(Function<Init>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(1, std::memory_order_relaxed);
  if (MH_CreateHook(reinterpret_cast<void*>(targets.frame_update), Bits(&Update), &trampoline) != MH_OK) {
    cleanup_created();
    return Fail(ERROR_NOT_SUPPORTED);
  }
  created[created_count++] = reinterpret_cast<void*>(targets.frame_update);
  original_frame.store(Function<Frame>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(2, std::memory_order_relaxed);
  if (MH_CreateHook(reinterpret_cast<void*>(targets.term), Bits(&Terminate), &trampoline) != MH_OK) {
    cleanup_created();
    return Fail(ERROR_NOT_SUPPORTED);
  }
  created[created_count++] = reinterpret_cast<void*>(targets.term);
  original_term.store(Function<Term>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(4, std::memory_order_relaxed);
  if (targets.consume) {
    if (MH_CreateHook(reinterpret_cast<void*>(targets.consume), Bits(&ObserveConsume), &trampoline) != MH_OK) {
      cleanup_created();
      return Fail(ERROR_NOT_SUPPORTED);
    }
    created[created_count++] = reinterpret_cast<void*>(targets.consume);
    original_consume.store(Function<Consume>(trampoline), std::memory_order_release);
    installed_mask.fetch_or(8, std::memory_order_relaxed);
    if (MH_QueueEnableHook(reinterpret_cast<void*>(targets.consume)) != MH_OK) {
      cleanup_created();
      return Fail(ERROR_NOT_SUPPORTED);
    }
  }
  bool execute_hooked = false;
  if (targets.motion_execute) {
    if (MH_CreateHook(reinterpret_cast<void*>(targets.motion_execute), Bits(&ScaleMotionExecute), &trampoline) == MH_OK) {
      original_execute.store(Function<Execute>(trampoline), std::memory_order_release);
      if (MH_QueueEnableHook(reinterpret_cast<void*>(targets.motion_execute)) == MH_OK) {
        created[created_count++] = reinterpret_cast<void*>(targets.motion_execute);
        installed_mask.fetch_or(16, std::memory_order_relaxed);
        execute_hooked = true;
      } else {
        MH_RemoveHook(reinterpret_cast<void*>(targets.motion_execute));
      }
    }
  }
  auto clear_queued = [&]() noexcept {
    if (targets.consume) MH_QueueDisableHook(reinterpret_cast<void*>(targets.consume));
    if (execute_hooked && targets.motion_execute)
      MH_QueueDisableHook(reinterpret_cast<void*>(targets.motion_execute));
    for (const auto address : {targets.common_init, targets.frame_update, targets.term})
      MH_QueueDisableHook(reinterpret_cast<void*>(address));
    MH_ApplyQueued();
    cleanup_created();
  };
  for (const auto address : {targets.common_init, targets.frame_update, targets.term}) {
    if (MH_QueueEnableHook(reinterpret_cast<void*>(address)) != MH_OK) {
      clear_queued();
      return Fail(ERROR_NOT_SUPPORTED);
    }
  }
  if (MH_ApplyQueued() != MH_OK) {
    clear_queued();
    return Fail(ERROR_NOT_SUPPORTED);
  }
  owns_execute.store(execute_hooked, std::memory_order_release);
  accepting.store(true, std::memory_order_release);
  error.store(ERROR_SUCCESS, std::memory_order_release);
  return ERROR_SUCCESS;
}
bool Begin() noexcept {
  DWORD empty = 0;
  return started.compare_exchange_strong(empty, 1, std::memory_order_acq_rel);
}
}  // namespace

DWORD AuthoredTriggersStart(std::uintptr_t image, std::size_t size, bool verified,
                            const MotionSinkTargets* sink_targets,
                            std::uintptr_t motion_execute_rva,
                            const SourceIdentityVtables* identity_vtables) noexcept {
  if (!Begin()) return ERROR_ALREADY_INITIALIZED;
  const bool explicit_targets = sink_targets != nullptr;
  const MotionSinkTargets sink = explicit_targets ? *sink_targets : MotionSinkTargets{};
  const auto last = sink.vtable_rva + 7 * sizeof(std::uintptr_t);
  if (!verified || !image || !sink.vtable_rva || !sink.common_init_rva || !sink.frame_update_rva ||
      !sink.term_rva || !sink.consume_rva || !sink.init_format_call_rva || !sink.init_return_rva ||
      sink.vtable_rva > std::numeric_limits<std::size_t>::max() - 7 * sizeof(std::uintptr_t) ||
      size < last || image > std::numeric_limits<std::uintptr_t>::max() - size)
    return Fail(ERROR_REVISION_MISMATCH);
  const std::uintptr_t expected_sender =
      sink.motor_sender_rva && sink.motor_sender_rva < size ? image + sink.motor_sender_rva : 0;
  const std::uintptr_t expected_slot =
      sink.motor_wwise_slot_rva && sink.motor_wwise_slot_rva < size ? image + sink.motor_wwise_slot_rva : 0;
  if (!VerifyMotionSinkCommonInit(image + sink.common_init_rva, &ReadTarget, nullptr) ||
      !VerifyMotionSinkFrameUpdate(image + sink.frame_update_rva, &ReadTarget, nullptr) ||
      !VerifyMotionSinkTerm(image + sink.term_rva, expected_sender, expected_slot, &ReadTarget, nullptr) ||
      !VerifyMotionSinkInitFormatCall(image + sink.init_format_call_rva, image + sink.common_init_rva,
                                      &ReadTarget, nullptr) ||
      !VerifyMotionSinkConsume(image + sink.consume_rva, &ReadTarget, nullptr))
    return Fail(ERROR_REVISION_MISMATCH);
  std::array<std::uintptr_t, 7> vtable{};
  if (!Read(image + sink.vtable_rva, vtable.data(), sizeof(vtable)))
    return Fail(ERROR_REVISION_MISMATCH);
  for (std::size_t i = 0; i < vtable.size(); ++i)
    if (vtable[i] != image + sink.vtable_method_rvas[i])
      return Fail(ERROR_REVISION_MISMATCH);
  AuthoredTriggerFixtureTargets targets{};
  targets.common_init = image + sink.common_init_rva;
  targets.frame_update = image + sink.frame_update_rva;
  targets.term = image + sink.term_rva;
  targets.init_return = image + sink.init_return_rva;
  targets.vtable = image + sink.vtable_rva;
  targets.consume = image + sink.consume_rva;
  const std::uintptr_t exec_rva = explicit_targets ? motion_execute_rva : default_execute_rva;
  const SourceIdentityVtables vtables =
      identity_vtables ? *identity_vtables
                       : (explicit_targets ? SourceIdentityVtables{0, 0, 0, 0, 0, 0} : SourceIdentityVtables{});
  if (exec_rva && exec_rva < size && vtables.Complete() &&
      VerifyMotionSourceExecute(image + exec_rva, &ReadTarget, nullptr)) {
    targets.motion_execute = image + exec_rva;
    verified_image_base = image;
    active_identity_vtables = vtables;
  }
  return Start(targets, false);
}
DWORD AuthoredTriggersStartControlledFixture(const AuthoredTriggerFixtureTargets& targets) noexcept {
  if (!Begin()) return ERROR_ALREADY_INITIALIZED;
  const std::array<std::uintptr_t, 3> addresses{{targets.common_init, targets.frame_update, targets.term}};
  for (std::size_t i = 0; i < addresses.size(); ++i)
    if (!Match(addresses[i], targets.signatures[i])) return Fail(ERROR_REVISION_MISMATCH);
  if (targets.consume && !Match(targets.consume, targets.consume_signature)) return Fail(ERROR_REVISION_MISMATCH);
  if (targets.motion_execute && !Match(targets.motion_execute, targets.motion_execute_signature))
    return Fail(ERROR_REVISION_MISMATCH);
  return Start(targets, true);
}
bool AuthoredTriggersOwnsMotionExecute() noexcept {
  return owns_execute.load(std::memory_order_acquire);
}
void AuthoredTriggersSetMotionExecuteObserver(MotionExecuteObserver observer) noexcept {
  execute_observer.store(observer, std::memory_order_release);
}
void AuthoredTriggersSetReady(bool value) noexcept {
  ready.store(value && accepting.load(std::memory_order_acquire), std::memory_order_release);
}
void AuthoredTriggersStop() noexcept {
  ready.store(false, std::memory_order_release);
  accepting.store(false, std::memory_order_release);
  for (auto& slot : contexts) slot.store(0, std::memory_order_release);
}
AuthoredTriggerFrame AuthoredTriggersCurrentFrame() noexcept {
  if (!ready.load(std::memory_order_acquire) || !accepting.load(std::memory_order_acquire)) return {};
  return current;
}
AuthoredTriggerStats AuthoredTriggersGetStats() noexcept {
  AuthoredTriggerStats result{};
  result.error = error.load(); result.installed = accepting.load(); result.ready = ready.load();
  result.controlled_fixture = fixture.load(); result.installed_hook_mask = installed_mask.load();
  result.init_calls = init_calls.load(); result.negotiated = negotiated.load();
  result.initialization_failures = initialization_failures.load();
  for (auto& slot : contexts) if (slot.load(std::memory_order_acquire)) ++result.registered_contexts;
  result.context_overflows = context_overflows.load(); result.frame_calls = frame_calls.load();
  result.valid_frames = valid_frames.load(); result.unknown_frames = unknown_frames.load();
  result.existing_two_channel_frames = two_channel_frames.load(); result.nonfinite_frames = nonfinite_frames.load();
  result.clamped_channels = clamped_channels.load(); result.term_calls = term_calls.load();
  result.consume_two_channel_buffers = consume_two.load(); result.consume_four_channel_buffers = consume_four.load();
  return result;
}
}  // namespace edtrace
