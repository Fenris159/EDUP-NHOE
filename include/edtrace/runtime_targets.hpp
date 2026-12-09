#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace edtrace {

// Memory reader callback taking a full process/image address (not an RVA).
using TargetMemoryReader = bool (*)(void* context, std::uintptr_t address, void* out,
                                    std::size_t size) noexcept;
// Optional callback returning the live runtime address of an imported symbol
// (used as fallback when a loaded PE image omits OriginalFirstThunk).
using ImportAddressLookup = std::uintptr_t (*)(void* context, const char* dll_name,
                                               const char* func_name) noexcept;

struct MotorReturnRvas {
  static constexpr std::size_t kMaxEngineCallers = 4;
  std::array<std::uintptr_t, kMaxEngineCallers> engine_returns{{0x5cac35, 0, 0, 0}};
  std::size_t engine_return_count = 1;
  std::uintptr_t wwise_return = 0x4db2a32;
  std::uintptr_t wwise_retry_return = 0x4db2ab5;
  std::uintptr_t termination_initial = 0x4db2a83;
  std::uintptr_t render_or_idle = 0x4db33e8;

  constexpr bool IsEngineReturn(std::uintptr_t rva) const noexcept {
    for (std::size_t i = 0; i < engine_return_count && i < kMaxEngineCallers; ++i) {
      if (engine_returns[i] && engine_returns[i] == rva) return true;
    }
    return false;
  }

  constexpr std::uintptr_t MaxReturnRva() const noexcept {
    std::uintptr_t best = wwise_return > wwise_retry_return ? wwise_return : wwise_retry_return;
    for (std::size_t i = 0; i < engine_return_count && i < kMaxEngineCallers; ++i) {
      if (engine_returns[i] > best) best = engine_returns[i];
    }
    return best;
  }
};

struct SourceIdentityVtables {
  std::uintptr_t primary = 0x58a6668;
  std::uintptr_t context = 0x58a6770;
  std::uintptr_t companion = 0x58a6810;
  std::uintptr_t source = 0x5b41310;
  std::uintptr_t pbi_context = 0x58a28b8;
  std::uintptr_t sound = 0x58a2cc0;

  constexpr bool Complete() const noexcept {
    return primary && context && companion && source && pbi_context && sound;
  }

  constexpr std::uintptr_t MaxRva() const noexcept {
    std::uintptr_t m = primary;
    if (context > m) m = context;
    if (companion > m) m = companion;
    if (source > m) m = source;
    if (pbi_context > m) m = pbi_context;
    if (sound > m) m = sound;
    return m;
  }
};

struct MotionSinkTargets {
  std::uintptr_t vtable_rva = 0x5b413f0;
  std::array<std::uintptr_t, 7> vtable_method_rvas{{
      0x4db27f0, 0x4db2830, 0x4db2a60, 0x3ff0, 0x4db31f0, 0x4db33d0, 0x4db2b80}};
  std::uintptr_t common_init_rva = 0x4db3370;
  // Points directly at the 16-byte format write + call CommonInit sequence
  // (c6 40 04 02 81 60 04 ff 00 00 00 e8 <rel32>).
  std::uintptr_t init_format_call_rva = 0x4db2961;
  std::uintptr_t init_return_rva = 0x4db2971;
  std::uintptr_t term_rva = 0x4db2a60;
  std::uintptr_t consume_rva = 0x4db31f0;
  std::uintptr_t frame_end_rva = 0x4db33d0;
  std::uintptr_t frame_update_rva = 0x4db2b80;
  std::uintptr_t motor_sender_rva = 0x4db2990;
  std::uintptr_t motor_wwise_slot_rva = 0x611d9d0;
};

struct WwiseEventTargets {
  std::uintptr_t post_event = 0x4ad0f40;
  std::uintptr_t queue_post_event = 0x4ad1010;
  std::uintptr_t wwise_index_global = 0x6115698;
  std::uintptr_t execute_action_on_event = 0x4ace8b0;
  std::uintptr_t set_rtpc = 0x4ad6360;
  std::uintptr_t set_switch = 0x4ad69d0;
  std::uintptr_t register_obj = 0x4ad3800;
  std::uintptr_t unregister_obj = 0x4ad7c70;
  std::uintptr_t set_position_internal = 0x4ad61c0;
  std::uintptr_t set_multiple_positions = 0x4ad5d50;
  std::uintptr_t set_state = 0x4ad6850;
  std::uintptr_t get_id_from_string = 0x4acf520;

  constexpr bool CoreFiveReady() const noexcept {
    return queue_post_event && set_rtpc && set_switch && register_obj && unregister_obj;
  }

  constexpr bool ExtendedReady() const noexcept {
    return set_position_internal && set_multiple_positions && set_state;
  }
};

enum TargetGroupBit : std::uint32_t {
  kTargetGroupCore = 1u << 0,
  kTargetGroupWwiseEvents = 1u << 1,
  kTargetGroupMotionSource = 1u << 2,
  kTargetGroupStateMgr = 1u << 3,
};

struct GameTargets {
  std::size_t image_size = 0;
  std::array<char, 32> xinput_dll_name{};
  std::uintptr_t motor_import_slot_rva = 0;
  MotorReturnRvas motor_returns{};
  MotionSinkTargets sink{};
  std::uintptr_t wwise_index_global_rva = 0;
  std::uintptr_t wwise_bus_vtable_rva = 0;
  WwiseEventTargets wwise_events{};
  std::uintptr_t motion_source_init_rva = 0;
  std::uintptr_t motion_source_execute_rva = 0;
  SourceIdentityVtables source_identity{};
  std::uintptr_t state_mgr_apply_rva = 0;

  bool core_ready = false;
  bool wwise_events_ready = false;
  bool motion_source_ready = false;
  bool state_mgr_ready = false;
  std::uint32_t target_mask = 0;
  const char* failure_stage = "uninitialized";
};

// Shared masked opcode + RIP-relative semantic verifiers. All displacement
// operands are decoded dynamically rather than pinned to one build's offsets.
bool VerifyMotorSender(std::uintptr_t sender_addr, std::uintptr_t expected_wwise_slot_addr,
                       TargetMemoryReader reader, void* reader_context,
                       std::uintptr_t* decoded_wwise_slot_addr = nullptr) noexcept;
bool VerifyMotionSinkCommonInit(std::uintptr_t addr, TargetMemoryReader reader,
                                void* reader_context) noexcept;
bool VerifyMotionSinkFrameUpdate(std::uintptr_t addr, TargetMemoryReader reader,
                                 void* reader_context,
                                 std::uintptr_t* decoded_sender_addr = nullptr) noexcept;
bool VerifyMotionSinkTerm(std::uintptr_t addr, std::uintptr_t expected_sender_addr,
                          std::uintptr_t expected_wwise_slot_addr,
                          TargetMemoryReader reader, void* reader_context) noexcept;
bool VerifyMotionSinkConsume(std::uintptr_t addr, TargetMemoryReader reader,
                             void* reader_context) noexcept;
bool VerifyMotionSinkFrameEnd(std::uintptr_t addr, TargetMemoryReader reader,
                              void* reader_context) noexcept;
bool VerifyMotionSinkInitFormatCall(std::uintptr_t addr, std::uintptr_t expected_common_init_addr,
                                    TargetMemoryReader reader, void* reader_context) noexcept;
bool VerifyMotionSourceInit(std::uintptr_t addr, TargetMemoryReader reader,
                            void* reader_context) noexcept;
bool VerifyMotionSourceExecute(std::uintptr_t addr, TargetMemoryReader reader,
                               void* reader_context) noexcept;
bool VerifyStateMgrApply(std::uintptr_t addr, TargetMemoryReader reader,
                         void* reader_context) noexcept;
bool VerifyQueuePostEvent(std::uintptr_t addr, std::uintptr_t expected_index_addr,
                          TargetMemoryReader reader, void* reader_context,
                          std::size_t max_scan_bytes = 0x180) noexcept;

// Resolves all game targets dynamically from a mapped PE64 image using PE
// tables (exports, imports, .pdata) and masked signature/anchor scanning.
// Returns true iff core_ready is satisfied; optional groups degrade gracefully.
bool ResolveGameTargets(std::uintptr_t image_base, TargetMemoryReader reader, void* reader_context,
                        GameTargets& out, ImportAddressLookup import_lookup = nullptr,
                        void* import_lookup_context = nullptr) noexcept;

#ifdef _WIN32
// Safe in-process Windows wrapper backed by ReadProcessMemory + VirtualQuery.
bool ResolveLiveGameTargets(std::uintptr_t image_base, GameTargets& out) noexcept;
#endif

}  // namespace edtrace
