#include "edtrace/authored_triggers.hpp"
#include "edtrace/authored_trigger_profile.hpp"
#include "edtrace/ship_weapon_haptics.hpp"
#include "edtrace/source_identity.hpp"
#include "MinHook.h"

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
constexpr std::uintptr_t execute_rva = 0x4d035f0;
constexpr std::array<unsigned char, 32> consume_signature{{
  0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x20,0x56,0x57,0x8b,0x79,0x0c,0x33,
  0xed,0x89,0x69,0x08,0x48,0x8b,0xf2,0x8b,0x42,0x08,0x4c,0x8b,0xd9,0x0f,0xb6,0xc0
}};
constexpr std::array<unsigned char, 32> execute_signature{{
  0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x78,0xc7,0x42,0x0c,0x2d,0x00,0x00,0x00,0x4c,
  0x8b,0xf1,0x48,0x8b,0x49,0x68,0x0f,0x57,0xc9,0x4c,0x89,0x64,0x24,0x68,0x4c,0x8b
}};
std::uintptr_t expected_vtable = 0, expected_init_return = 0, verified_image_base = 0;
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
            current = {true, Bound(values[0]), Bound(values[1])};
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
  if (accepting.load(std::memory_order_acquire) && ready.load(std::memory_order_acquire) &&
      verified_image_base && buffer) {
    const auto identity = ObserveSourceIdentity(
        reinterpret_cast<std::uintptr_t>(self), verified_image_base, Read);
    if (identity.status == SourceIdentityStatus::Known) {
      const auto gain = NativeMotionEffectiveGain(identity.sound_id, identity.game_object_id);
      if (gain.low != 1.0f || gain.high != 1.0f) {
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
            ScaleNativeMotionBuffer(reinterpret_cast<float*>(header.data), channels,
                                    header.max_frames, header.valid_frames,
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
  void* trampoline = nullptr;
  if (MH_CreateHook(reinterpret_cast<void*>(targets.common_init), Bits(&Initialize), &trampoline) != MH_OK)
    return Fail(ERROR_NOT_SUPPORTED);
  original_init.store(Function<Init>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(1, std::memory_order_relaxed);
  if (MH_CreateHook(reinterpret_cast<void*>(targets.frame_update), Bits(&Update), &trampoline) != MH_OK)
    return Fail(ERROR_NOT_SUPPORTED);
  original_frame.store(Function<Frame>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(2, std::memory_order_relaxed);
  if (MH_CreateHook(reinterpret_cast<void*>(targets.term), Bits(&Terminate), &trampoline) != MH_OK)
    return Fail(ERROR_NOT_SUPPORTED);
  original_term.store(Function<Term>(trampoline), std::memory_order_release);
  installed_mask.fetch_or(4, std::memory_order_relaxed);
  if (targets.consume) {
    if (MH_CreateHook(reinterpret_cast<void*>(targets.consume), Bits(&ObserveConsume), &trampoline) != MH_OK)
      return Fail(ERROR_NOT_SUPPORTED);
    original_consume.store(Function<Consume>(trampoline), std::memory_order_release);
    installed_mask.fetch_or(8, std::memory_order_relaxed);
    if (MH_QueueEnableHook(reinterpret_cast<void*>(targets.consume)) != MH_OK) return Fail(ERROR_NOT_SUPPORTED);
  }
  bool execute_hooked = false;
  if (targets.motion_execute) {
    if (MH_CreateHook(reinterpret_cast<void*>(targets.motion_execute), Bits(&ScaleMotionExecute), &trampoline) == MH_OK) {
      original_execute.store(Function<Execute>(trampoline), std::memory_order_release);
      if (MH_QueueEnableHook(reinterpret_cast<void*>(targets.motion_execute)) == MH_OK) {
        installed_mask.fetch_or(16, std::memory_order_relaxed);
        execute_hooked = true;
      } else {
        MH_RemoveHook(reinterpret_cast<void*>(targets.motion_execute));
      }
    }
  }
  for (const auto address : {targets.common_init, targets.frame_update, targets.term})
    if (MH_QueueEnableHook(reinterpret_cast<void*>(address)) != MH_OK) return Fail(ERROR_NOT_SUPPORTED);
  if (MH_ApplyQueued() != MH_OK) return Fail(ERROR_NOT_SUPPORTED);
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

DWORD AuthoredTriggersStart(std::uintptr_t image, std::size_t size, bool verified) noexcept {
  if (!Begin()) return ERROR_ALREADY_INITIALIZED;
  constexpr auto last = authored_trigger_profile::vtable_rva + 7 * sizeof(std::uintptr_t);
  if (!verified || !image || size < last || image > std::numeric_limits<std::uintptr_t>::max() - size)
    return Fail(ERROR_REVISION_MISMATCH);
  if (!Match(image + authored_trigger_profile::common_init_rva, authored_trigger_profile::common_init) ||
      !Match(image + authored_trigger_profile::frame_update_rva, authored_trigger_profile::frame_update) ||
      !Match(image + authored_trigger_profile::term_rva, authored_trigger_profile::term) ||
      !Match(image + authored_trigger_profile::init_format_call_rva, authored_trigger_profile::init_format_call) ||
      !Match(image + 0x4d05ad0, consume_signature))
    return Fail(ERROR_REVISION_MISMATCH);
  std::array<std::uintptr_t, 7> vtable{};
  if (!Read(image + authored_trigger_profile::vtable_rva, vtable.data(), sizeof(vtable)))
    return Fail(ERROR_REVISION_MISMATCH);
  for (std::size_t i = 0; i < vtable.size(); ++i)
    if (vtable[i] != image + authored_trigger_profile::vtable_method_rvas[i])
      return Fail(ERROR_REVISION_MISMATCH);
  AuthoredTriggerFixtureTargets targets{};
  targets.common_init = image + authored_trigger_profile::common_init_rva;
  targets.frame_update = image + authored_trigger_profile::frame_update_rva;
  targets.term = image + authored_trigger_profile::term_rva;
  targets.init_return = image + authored_trigger_profile::init_return_rva;
  targets.vtable = image + authored_trigger_profile::vtable_rva;
  targets.consume = image + 0x4d05ad0;
  if (execute_rva <= size && execute_signature.size() <= size - execute_rva &&
      Match(image + execute_rva, execute_signature)) {
    targets.motion_execute = image + execute_rva;
    verified_image_base = image;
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
