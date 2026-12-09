#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace edtrace {

// File-backed memory-mapped event ring shared with external companion apps
// (e.g. SrvSurvey-XP on Windows or native Linux Avalonia reading the Proton
// Saved Games folder via MemoryMappedFile.CreateFromFile).
inline constexpr std::uint32_t kEventBridgeMagic = 0x56454445u;   // "EDEV" little-endian
inline constexpr std::uint32_t kEventBridgeVersion = 1u;
inline constexpr std::uint32_t kEventBridgeCapacity = 256u;       // power of two
inline constexpr const wchar_t* kEventBridgeFileName = L"edup-nhoe-events.bin";

// EventBridgeHeader::flags
inline constexpr std::uint32_t kEventHeaderFlagActive = 1u << 0;  // 1 while Elite + EDUP-NHOE is publishing

// EventBridgeSlot::kind
enum class PublishedEventKind : std::uint16_t {
  Post = 1,
};

// Stable semantic event IDs populated alongside the raw Wwise event_id.
// 0 = raw Wwise PostEvent without a dedicated semantic classification.
enum class SemanticEventId : std::uint16_t {
  None = 0,

  // MEV Rhino Mining Rig lifecycle (0x0100..0x01FF)
  MiningRigDeployBarStart   = 0x0101,  // surfaceMiningDrill_GUIDeployBar_b (4210552952)
  MiningRigDeployBarStop    = 0x0102,  // surfaceMiningDrill_GUIDeployBar_e (4210552959)
  MiningRigSpawned          = 0x0103,  // surfaceMiningDrill_Spawned (1588410310)
  MiningRigUnpackStart      = 0x0104,  // surfaceMiningDrill_Unpack_b (677351325)
  MiningRigUnpacked         = 0x0105,  // surfaceMiningDrill_Unpack_e (677351322)
  MiningRigPackStart        = 0x0106,  // surfaceMiningDrill_Pack_b (138697364)
  MiningRigPacked           = 0x0107,  // surfaceMiningDrill_Pack_e (138697363)

  // SRV Cargo Scoop & Scorpion Boarding (0x0200..0x02FF)
  SrvCargoScoopDeployed     = 0x0201,  // CargoScoop_Deployed_SRV (1194026000)
  SrvCargoScoopRetracted    = 0x0202,  // CargoScoop_Retracted_SRV (3352292318)
  ScorpionWheelsStowStart   = 0x0203,  // SRV_WheelsLeft_Stow_b_scorpion_internal (3833773591)
  ScorpionWheelsDeployStart = 0x0204,  // SRV_WheelsLeft_Deploy_b_scorpion_internal (2320605589)
  ScorpionBayStowStart      = 0x0205,  // SRV_Origin_Stow_b_scorpion_internal (2791859520)
  ScorpionBayDeployStart    = 0x0206,  // SRV_Origin_Deploy_b_scorpion_internal (3729631638)
  ScorpionAutoRotateStart   = 0x0207,  // SRV_Stow_AutoRotate_b_scorpion_internal (1326234496)
  ScorpionAutoRotateStop    = 0x0208,  // SRV_Stow_AutoRotate_e_scorpion_internal (1843017547)

  // Space / Exploration / Limpets (0x0300..0x03FF)
  FuelScoopStart            = 0x0301,  // kEvFuelReplenishStart (80736983)
  FuelScoopStop             = 0x0302,  // kEvFuelReplenishStop (80736976)
  FuelTankFull              = 0x0303,  // kEvFuelTankFull (3961532664)
  FsdSuperchargeStart       = 0x0304,  // kEvFsdSuperchargeStart (906422701)
  FsdSuperchargeStop        = 0x0305,  // kEvFsdSuperchargeStop (906422698)
  DssProbeLaunched          = 0x0306,  // kEvSaaFireProbe (2401123797)
  DssPlanetMapped           = 0x0307,  // kEvDssComplete (465457460)
  CodexScanComplete         = 0x0308,  // kEvCodexScanSuccess (3875588490)
  LimpetProspectorLatch     = 0x0309,  // kEvLimpetProspectorDataStart (3071960949)
  LimpetHatchBreakerStart   = 0x030A,  // kEvLimpetAttachHatchStart (4594795)
  LimpetHatchBreakerStop    = 0x030B,  // kEvLimpetAttachHatchStop (4594796)
  EscapePodLaunch           = 0x030C,  // kEvEscapePodStart (2464460068)
  ManifestScanStart         = 0x030D,  // kEvManifestScanLoop (4156483204)
  ManifestScanComplete      = 0x030E,  // kEvManifestScanComplete (2716069343)
  ManifestScanEvaded        = 0x030F,  // kEvManifestScanEvaded (1895401467)
  ManifestJamSuccess        = 0x0310,  // kEvManifestJamSuccess (512839936)
};

// EventBridgeSlot::flags bitmask
inline constexpr std::uint32_t kEventFlagPlaying          = 1u << 0;  // Wwise returned non-zero playing ID
inline constexpr std::uint32_t kEventFlagAttachedToPlayer = 1u << 1;  // emitter has AttachedToPlayer == 1
inline constexpr std::uint32_t kEventFlagInsidePlayer     = 1u << 2;  // emitter has PlayerInsideAndEmitterAttached == 1
inline constexpr std::uint32_t kEventFlagDockedInShip     = 1u << 3;  // player is docked in ship
inline constexpr std::uint32_t kEventFlagHasSpatial       = 1u << 4;  // distance_m >= 0 and finite
inline constexpr std::uint32_t kEventFlagLocalVerified    = 1u << 5;  // passed EDUP-NHOE local ownership/proximity/dedup
inline constexpr std::uint32_t kEventFlagDuplicate        = 1u << 6;  // duplicate within EDUP-NHOE dedup window

// Fixed 64-byte header (exact cache line, zero implicit padding).
struct alignas(64) EventBridgeHeader {
  std::uint32_t magic;        // offset  0: kEventBridgeMagic ('EDEV')
  std::uint32_t version;      // offset  4: kEventBridgeVersion (1)
  std::uint32_t header_bytes; // offset  8: 64
  std::uint32_t slot_bytes;   // offset 12: 64
  std::uint32_t capacity;     // offset 16: 256
  std::uint32_t game_pid;     // offset 20: EliteDangerous64.exe PID (Wine PID under Proton)
  std::uint64_t session_id;   // offset 24: unique per launch (detects game restart & PID reuse)
  std::uint64_t write_seq;    // offset 32: latest committed 1-based sequence number
  std::uint64_t heartbeat_ms; // offset 40: UTC unix ms heartbeat updated periodically while running
  std::uint32_t flags;        // offset 48: kEventHeaderFlag*
  std::uint32_t reserved[3];  // offset 52..63: 0
};
static_assert(sizeof(EventBridgeHeader) == 64);
static_assert(offsetof(EventBridgeHeader, magic) == 0);
static_assert(offsetof(EventBridgeHeader, version) == 4);
static_assert(offsetof(EventBridgeHeader, header_bytes) == 8);
static_assert(offsetof(EventBridgeHeader, slot_bytes) == 12);
static_assert(offsetof(EventBridgeHeader, capacity) == 16);
static_assert(offsetof(EventBridgeHeader, game_pid) == 20);
static_assert(offsetof(EventBridgeHeader, session_id) == 24);
static_assert(offsetof(EventBridgeHeader, write_seq) == 32);
static_assert(offsetof(EventBridgeHeader, heartbeat_ms) == 40);
static_assert(offsetof(EventBridgeHeader, flags) == 48);

// Fixed 64-byte event slot (exact cache line, zero implicit padding).
struct alignas(64) EventBridgeSlot {
  std::uint64_t seq_version;  // offset  0: monotonic seqlock counter (odd = writing, even = committed)
  std::uint64_t seq;          // offset  8: 1-based monotonic event sequence number
  std::uint64_t tick_ms;      // offset 16: monotonic milliseconds (GetTickCount64)
  std::uint64_t unix_ms;      // offset 24: UTC Unix epoch milliseconds (correlates with Status.json)
  std::uint64_t game_object;  // offset 32: Wwise GameObjectID (correlates same entity across events)
  std::uint32_t event_id;     // offset 40: raw Wwise Event ID
  std::uint16_t kind;         // offset 44: PublishedEventKind
  std::uint16_t semantic_id;  // offset 46: SemanticEventId (0 = raw/unclassified)
  std::uint32_t flags;        // offset 48: kEventFlag*
  float         distance_m;   // offset 52: -1.0f if non-spatial, else meters from listener
  float         azimuth;      // offset 56: -1.0f (left) .. +1.0f (right), 0.0f if non-spatial
  std::uint32_t reserved;     // offset 60: 0
};
static_assert(sizeof(EventBridgeSlot) == 64);
static_assert(offsetof(EventBridgeSlot, seq_version) == 0);
static_assert(offsetof(EventBridgeSlot, seq) == 8);
static_assert(offsetof(EventBridgeSlot, tick_ms) == 16);
static_assert(offsetof(EventBridgeSlot, unix_ms) == 24);
static_assert(offsetof(EventBridgeSlot, game_object) == 32);
static_assert(offsetof(EventBridgeSlot, event_id) == 40);
static_assert(offsetof(EventBridgeSlot, kind) == 44);
static_assert(offsetof(EventBridgeSlot, semantic_id) == 46);
static_assert(offsetof(EventBridgeSlot, flags) == 48);
static_assert(offsetof(EventBridgeSlot, distance_m) == 52);
static_assert(offsetof(EventBridgeSlot, azimuth) == 56);
static_assert(offsetof(EventBridgeSlot, reserved) == 60);

struct EventBridgeBuffer {
  EventBridgeHeader header;
  EventBridgeSlot slots[kEventBridgeCapacity];
};
static_assert(sizeof(EventBridgeBuffer) == 64 + 64 * kEventBridgeCapacity);
static_assert((kEventBridgeCapacity & (kEventBridgeCapacity - 1)) == 0);

// Pure in-memory payload emitted by OnFootHaptics / OnFootRuntime into the sink.
struct TelemetryEvent {
  std::uint64_t tick_ms = 0;
  std::uint64_t game_object = 0;
  std::uint32_t event_id = 0;
  PublishedEventKind kind = PublishedEventKind::Post;
  SemanticEventId semantic_id = SemanticEventId::None;
  std::uint32_t flags = 0;
  float distance_m = -1.0f;
  float azimuth = 0.0f;
};

using OnFootTelemetrySink = void (*)(const TelemetryEvent& event) noexcept;

// Pure lock-free single-writer seqlock helper for EventBridgeBuffer.
class EventBridgeRingWriter {
 public:
  void Initialize(EventBridgeBuffer* buffer, std::uint32_t game_pid,
                  std::uint64_t session_id, std::uint64_t unix_ms) noexcept {
    buffer_ = buffer;
    seq_ = 0;
    if (!buffer_) return;
    // Ensure distinct session_id even on rapid restarts against an existing file.
    const std::uint64_t prev_session = __atomic_load_n(&buffer_->header.session_id, __ATOMIC_ACQUIRE);
    if (session_id == 0 || session_id == prev_session) session_id = prev_session + 1u;
    if (session_id == 0) session_id = 1u;
    __atomic_store_n(&buffer_->header.flags, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.write_seq, std::uint64_t{0}, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    // Advance each slot's seq_version monotonically across restarts (never reset to 0)
    // to eliminate ABA hazards for readers already mapped across a game restart.
    for (std::uint32_t i = 0; i < kEventBridgeCapacity; ++i) {
      EventBridgeSlot& slot = buffer_->slots[i];
      const std::uint64_t prev_ver = __atomic_load_n(&slot.seq_version, __ATOMIC_RELAXED);
      const std::uint64_t writing_ver = (prev_ver & ~std::uint64_t{1}) + 1u;
      __atomic_store_n(&slot.seq_version, writing_ver, __ATOMIC_RELAXED);
      __atomic_thread_fence(__ATOMIC_SEQ_CST);
      slot.seq = 0;
      slot.tick_ms = 0;
      slot.unix_ms = 0;
      slot.game_object = 0;
      slot.event_id = 0;
      slot.kind = 0;
      slot.semantic_id = 0;
      slot.flags = 0;
      slot.distance_m = -1.0f;
      slot.azimuth = 0.0f;
      slot.reserved = 0;
      __atomic_store_n(&slot.seq_version, writing_ver + 1u, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&buffer_->header.version, kEventBridgeVersion, __ATOMIC_RELAXED);
    __atomic_store_n(&buffer_->header.header_bytes, static_cast<std::uint32_t>(sizeof(EventBridgeHeader)), __ATOMIC_RELAXED);
    __atomic_store_n(&buffer_->header.slot_bytes, static_cast<std::uint32_t>(sizeof(EventBridgeSlot)), __ATOMIC_RELAXED);
    __atomic_store_n(&buffer_->header.capacity, kEventBridgeCapacity, __ATOMIC_RELAXED);
    __atomic_store_n(&buffer_->header.game_pid, game_pid, __ATOMIC_RELAXED);
    buffer_->header.reserved[0] = 0;
    buffer_->header.reserved[1] = 0;
    buffer_->header.reserved[2] = 0;
    __atomic_store_n(&buffer_->header.magic, kEventBridgeMagic, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.session_id, session_id, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.heartbeat_ms, unix_ms, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.flags, kEventHeaderFlagActive, __ATOMIC_RELEASE);
  }

  std::uint64_t Publish(const TelemetryEvent& event, std::uint64_t unix_ms) noexcept {
    if (!buffer_) return 0;
    const std::uint64_t next_seq = ++seq_;
    EventBridgeSlot& slot = buffer_->slots[(next_seq - 1u) & (kEventBridgeCapacity - 1u)];
    const std::uint64_t prev_ver = __atomic_load_n(&slot.seq_version, __ATOMIC_RELAXED);
    const std::uint64_t writing_ver = (prev_ver & ~std::uint64_t{1}) + 1u;
    __atomic_store_n(&slot.seq_version, writing_ver, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    slot.seq = next_seq;
    slot.tick_ms = event.tick_ms;
    slot.unix_ms = unix_ms;
    slot.game_object = event.game_object;
    slot.event_id = event.event_id;
    slot.kind = static_cast<std::uint16_t>(event.kind);
    slot.semantic_id = static_cast<std::uint16_t>(event.semantic_id);
    slot.flags = event.flags;
    slot.distance_m = event.distance_m;
    slot.azimuth = event.azimuth;
    slot.reserved = 0;
    __atomic_store_n(&slot.seq_version, writing_ver + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.write_seq, next_seq, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.heartbeat_ms, unix_ms, __ATOMIC_RELEASE);
    return next_seq;
  }

  void Heartbeat(std::uint64_t unix_ms) noexcept {
    if (!buffer_) return;
    __atomic_store_n(&buffer_->header.heartbeat_ms, unix_ms, __ATOMIC_RELEASE);
  }

  void Close(std::uint64_t unix_ms) noexcept {
    if (!buffer_) return;
    __atomic_store_n(&buffer_->header.heartbeat_ms, unix_ms, __ATOMIC_RELEASE);
    __atomic_store_n(&buffer_->header.flags, 0u, __ATOMIC_RELEASE);
    buffer_ = nullptr;
  }

  std::uint64_t PublishedCount() const noexcept { return seq_; }

 private:
  EventBridgeBuffer* buffer_ = nullptr;
  std::uint64_t seq_ = 0;
};

// Pure lock-free multi-reader seqlock consumer helper (used by native/Windows tests
// and mirrors the exact C# MemoryMappedFile reader algorithm).
class EventBridgeRingReader {
 public:
  explicit EventBridgeRingReader(bool start_from_tail = true) noexcept
      : start_from_tail_(start_from_tail) {}

  template <typename Callback>
  std::size_t Poll(const EventBridgeBuffer* buffer, Callback&& on_event) {
    if (!buffer) return 0;
    if (__atomic_load_n(&buffer->header.magic, __ATOMIC_ACQUIRE) != kEventBridgeMagic ||
        __atomic_load_n(&buffer->header.version, __ATOMIC_ACQUIRE) != kEventBridgeVersion ||
        __atomic_load_n(&buffer->header.header_bytes, __ATOMIC_ACQUIRE) != sizeof(EventBridgeHeader) ||
        __atomic_load_n(&buffer->header.slot_bytes, __ATOMIC_ACQUIRE) != sizeof(EventBridgeSlot) ||
        __atomic_load_n(&buffer->header.capacity, __ATOMIC_ACQUIRE) != kEventBridgeCapacity) {
      return 0;
    }
    const std::uint64_t session = __atomic_load_n(&buffer->header.session_id, __ATOMIC_ACQUIRE);
    if (!session) return 0;
    const std::uint64_t write_seq = __atomic_load_n(&buffer->header.write_seq, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&buffer->header.session_id, __ATOMIC_ACQUIRE) != session) return 0;
    if (!attached_) {
      attached_ = true;
      session_id_ = session;
      last_seq_ = start_from_tail_ ? write_seq : 0;
      if (start_from_tail_) return 0;
    } else if (session != session_id_) {
      session_id_ = session;
      last_seq_ = 0;
    }
    if (write_seq <= last_seq_) return 0;
    if (write_seq - last_seq_ > kEventBridgeCapacity) {
      dropped_ += (write_seq - last_seq_) - kEventBridgeCapacity;
      last_seq_ = write_seq - kEventBridgeCapacity;
    }
    std::size_t delivered = 0;
    for (std::uint64_t target = last_seq_ + 1u; target <= write_seq; ++target) {
      const EventBridgeSlot& slot = buffer->slots[(target - 1u) & (kEventBridgeCapacity - 1u)];
      bool read_ok = false;
      bool session_changed = false;
      EventBridgeSlot copy{};
      for (unsigned attempt = 0; attempt < 4; ++attempt) {
        const std::uint64_t v1 = __atomic_load_n(&slot.seq_version, __ATOMIC_ACQUIRE);
        if ((v1 & 1u) != 0) continue;
        std::memcpy(&copy, &slot, sizeof(copy));
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const std::uint64_t v2 = __atomic_load_n(&slot.seq_version, __ATOMIC_ACQUIRE);
        const std::uint64_t session_after = __atomic_load_n(&buffer->header.session_id, __ATOMIC_ACQUIRE);
        if (session_after != session) {
          session_changed = true;
          break;
        }
        if (v1 == v2 && copy.seq == target) {
          read_ok = true;
          break;
        }
        if (copy.seq > target) break;
      }
      if (session_changed) break;
      if (read_ok) {
        last_seq_ = target;
        on_event(copy);
        ++delivered;
      } else {
        ++dropped_;
        last_seq_ = target;
      }
    }
    return delivered;
  }

  std::uint64_t LastSequence() const noexcept { return last_seq_; }
  std::uint64_t SessionId() const noexcept { return session_id_; }
  std::uint64_t Dropped() const noexcept { return dropped_; }

 private:
  bool start_from_tail_ = true;
  bool attached_ = false;
  std::uint64_t session_id_ = 0;
  std::uint64_t last_seq_ = 0;
  std::uint64_t dropped_ = 0;
};

struct EventBridgeStats {
  bool enabled = false;
  bool active = false;
  std::uint32_t error = 0;
  std::uint64_t published = 0;
};

}  // namespace edtrace
