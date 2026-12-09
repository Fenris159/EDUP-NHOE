#include "edtrace/event_bridge.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/onfoot_haptics.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {
using namespace edtrace;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    std::exit(1);
  }
}

void Registered(OnFootHaptics& engine, std::uint64_t object, std::uint64_t ms = 1) {
  engine.Accept({OnFootInputKind::Register, object, ms, 0, 0, 0, 1}, false);
}

void Parameter(OnFootHaptics& engine, std::uint64_t object, std::uint32_t id, float value, std::uint64_t ms) {
  engine.Accept({OnFootInputKind::Parameter, object, ms, id, 0, 0, 1, value}, false);
}

void State(OnFootHaptics& engine, std::uint32_t group, std::uint32_t value, std::uint64_t ms) {
  engine.Accept({OnFootInputKind::State, 0, ms, group, value, 0, 1}, false);
}

OnFootInput MakePost(std::uint64_t object, std::uint32_t event_id, std::uint64_t ms,
                     std::uint32_t playing = 1, float distance = -1.0f, float azimuth = 0.0f) {
  OnFootInput input{};
  input.kind = OnFootInputKind::Post;
  input.object = object;
  input.milliseconds = ms;
  input.id = event_id;
  input.playing = playing;
  input.distance = distance;
  input.azimuth = azimuth;
  return input;
}

void TestRingBufferProtocol() {
  EventBridgeBuffer buffer{};
  EventBridgeRingWriter writer{};
  writer.Initialize(&buffer, 4242u, 0x1122334455667788ull, 1700000000000ull);
  Check(buffer.header.magic == kEventBridgeMagic, "header magic matches EDEV");
  Check(buffer.header.version == kEventBridgeVersion, "header version is 1");
  Check(buffer.header.header_bytes == 64 && buffer.header.slot_bytes == 64, "header & slot sizes are 64 bytes");
  Check(buffer.header.capacity == kEventBridgeCapacity, "ring capacity is 256");
  Check((buffer.header.flags & kEventHeaderFlagActive) != 0, "header active flag set after init");

  // Publish 2 events before tail-reader attaches
  TelemetryEvent e1{100, 9001, odyssey::kEvMiningRigDeployBarStart, PublishedEventKind::Post,
                    SemanticEventId::MiningRigDeployBarStart, kEventFlagPlaying | kEventFlagLocalVerified, -1.0f, 0.0f};
  TelemetryEvent e2{150, 9002, odyssey::kEvMiningRigSpawned, PublishedEventKind::Post,
                    SemanticEventId::MiningRigSpawned,
                    kEventFlagPlaying | kEventFlagHasSpatial | kEventFlagLocalVerified, 4.25f, -0.35f};
  Check(writer.Publish(e1, 1700000000100ull) == 1, "first published seq is 1");
  Check(writer.Publish(e2, 1700000000150ull) == 2, "second published seq is 2");

  // Reader starting from tail skips pre-attach history; reader from start gets both
  EventBridgeRingReader tail_reader(true);
  EventBridgeRingReader full_reader(false);
  std::vector<EventBridgeSlot> tail_events, full_events;
  Check(tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { tail_events.push_back(s); }) == 0,
        "tail reader skips pre-existing events on initial attach");
  Check(full_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { full_events.push_back(s); }) == 2,
        "full reader delivers both buffered events");
  Check(full_events.size() == 2 &&
            full_events[1].event_id == odyssey::kEvMiningRigSpawned &&
            full_events[1].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigSpawned) &&
            full_events[1].game_object == 9002 &&
            std::fabs(full_events[1].distance_m - 4.25f) < 0.001f &&
            std::fabs(full_events[1].azimuth - (-0.35f)) < 0.001f,
        "full reader preserves exact MiningRigSpawned payload");

  // Wrap-around past 256 slots (publish 320 more -> seq 3..322)
  for (std::uint32_t i = 0; i < 320; ++i) {
    TelemetryEvent ev{200 + i, 5000 + i, 0xA0000000u + i, PublishedEventKind::Post,
                      SemanticEventId::None, kEventFlagPlaying, -1.0f, 0.0f};
    writer.Publish(ev, 1700000000200ull + i);
  }
  const std::size_t wrapped = tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { tail_events.push_back(s); });
  Check(wrapped == kEventBridgeCapacity, "wrap-around delivers latest 256 slots cleanly");
  Check(tail_reader.Dropped() == 320 - kEventBridgeCapacity, "wrap-around reports exact overwritten drop count");
  Check(tail_events.front().seq == 67 && tail_events.back().seq == 322,
        "wrap-around preserves exact sequence window 67..322");
  Check(tail_events.back().event_id == 0xA0000000u + 319u && tail_events.back().game_object == 5000u + 319u,
        "latest wrapped slot payload intact");

  // Clean close clears active flag but keeps unread events readable
  TelemetryEvent final_ev{999, 9002, odyssey::kEvMiningRigPackStop, PublishedEventKind::Post,
                          SemanticEventId::MiningRigPacked, kEventFlagPlaying | kEventFlagLocalVerified, 3.0f, 0.1f};
  writer.Publish(final_ev, 1700000000999ull);
  writer.Close(1700000001000ull);
  Check((buffer.header.flags & kEventHeaderFlagActive) == 0, "Close clears active flag");
  tail_events.clear();
  Check(tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { tail_events.push_back(s); }) == 1 &&
            tail_events[0].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigPacked),
        "reader still drains final event posted right before clean shutdown");

  // Simulated Elite restart on same buffer with same pid/timestamp still gets distinct session_id
  // AND monotonically advances slot seq_version (never resetting to 0, preventing seqlock ABA).
  const std::uint64_t old_session = buffer.header.session_id;
  const std::uint64_t slot0_ver_before = buffer.slots[0].seq_version;
  writer.Initialize(&buffer, 4242u, old_session, 1700000001000ull);
  Check(buffer.header.session_id != old_session && buffer.header.session_id != 0,
        "re-initialization guarantees a distinct non-zero session_id");
  Check(buffer.slots[0].seq_version > slot0_ver_before && (buffer.slots[0].seq_version & 1u) == 0,
        "re-initialization advances slot seq_version monotonically to next even number (no ABA reset)");
  TelemetryEvent new_sess_ev{10, 7777, odyssey::kEvMiningRigSpawned, PublishedEventKind::Post,
                             SemanticEventId::MiningRigSpawned, kEventFlagPlaying | kEventFlagLocalVerified, 5.0f, 0.0f};
  writer.Publish(new_sess_ev, 1700000002000ull);
  tail_events.clear();
  Check(tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { tail_events.push_back(s); }) == 1 &&
            tail_events[0].seq == 1 && tail_events[0].game_object == 7777,
        "attached reader automatically resets sequence on new Elite session");

  // Mid-poll session change aborts delivery cleanly before invoking callback on a cross-session slot
  TelemetryEvent s_ev2{20, 8888, 0x11111111u, PublishedEventKind::Post, SemanticEventId::None, kEventFlagPlaying, -1.0f, 0.0f};
  TelemetryEvent s_ev3{30, 8889, 0x22222222u, PublishedEventKind::Post, SemanticEventId::None, kEventFlagPlaying, -1.0f, 0.0f};
  writer.Publish(s_ev2, 1700000002010ull);
  writer.Publish(s_ev3, 1700000002020ull);
  tail_events.clear();
  std::size_t mid_count = tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) {
    tail_events.push_back(s);
    if (s.seq == 2) {
      // Simulate producer restarting into a fresh session mid-poll
      writer.Initialize(&buffer, 4242u, buffer.header.session_id, 1700000003000ull);
      TelemetryEvent restart_ev{40, 9999, 0x33333333u, PublishedEventKind::Post, SemanticEventId::None, kEventFlagPlaying, -1.0f, 0.0f};
      writer.Publish(restart_ev, 1700000003010ull);
    }
  });
  Check(mid_count == 1 && tail_events.size() == 1 && tail_events[0].seq == 2,
        "mid-poll session change aborts before delivering stale/cross-session slot 3");
  tail_events.clear();
  Check(tail_reader.Poll(&buffer, [&](const EventBridgeSlot& s) { tail_events.push_back(s); }) == 1 &&
            tail_events[0].seq == 1 && tail_events[0].game_object == 9999,
        "next poll after mid-poll session change cleanly delivers new session from seq 1");
}

void TestConcurrentWriterReaderStress() {
  EventBridgeBuffer buffer{};
  EventBridgeRingWriter writer{};
  writer.Initialize(&buffer, 9001u, 0xABCDEF0123456789ull, 1700000000000ull);

  constexpr std::uint64_t kTotalEvents = 20000;
  std::atomic<bool> writer_done{false};
  std::thread producer([&]() {
    for (std::uint64_t i = 1; i <= kTotalEvents; ++i) {
      TelemetryEvent ev{};
      ev.tick_ms = i * 10;
      ev.game_object = 100000 + i;
      ev.event_id = static_cast<std::uint32_t>(0xB0000000u + i);
      ev.kind = PublishedEventKind::Post;
      ev.semantic_id = SemanticEventId::None;
      ev.flags = kEventFlagPlaying | kEventFlagHasSpatial;
      ev.distance_m = static_cast<float>(i % 100);
      ev.azimuth = 0.25f;
      writer.Publish(ev, 1700000000000ull + i);
    }
    writer_done.store(true, std::memory_order_release);
  });

  EventBridgeRingReader reader(false);
  std::uint64_t last_seen_seq = 0;
  std::uint64_t received = 0;
  auto drain = [&]() {
    reader.Poll(&buffer, [&](const EventBridgeSlot& s) {
      Check(s.seq > last_seen_seq && s.seq <= kTotalEvents, "concurrent stress seq strictly increasing");
      Check(s.tick_ms == s.seq * 10, "concurrent stress tick_ms not torn");
      Check(s.game_object == 100000 + s.seq, "concurrent stress game_object not torn");
      Check(s.event_id == static_cast<std::uint32_t>(0xB0000000u + s.seq), "concurrent stress event_id not torn");
      Check(std::fabs(s.distance_m - static_cast<float>(s.seq % 100)) < 0.001f, "concurrent stress distance not torn");
      last_seen_seq = s.seq;
      ++received;
    });
  };
  while (!writer_done.load(std::memory_order_acquire)) drain();
  producer.join();
  drain();
  Check(received > 0 && last_seen_seq == kTotalEvents,
        "concurrent seqlock stress delivered final sequence cleanly with zero torn reads");
}

void TestTelemetryClassification() {
  OnFootHaptics engine;
  // Keep haptics INACTIVE (unfocused desktop / haptics muted) — telemetry must STILL classify accurately!
  engine.SetActive(false);
  Registered(engine, 1030, 10);  // Rhino HUD
  Registered(engine, 1031, 10);  // Local MiningRig
  Registered(engine, 1032, 10);  // Distant / multiplayer MiningRig
  Registered(engine, 1033, 10);  // Explicitly non-player emitter
  Parameter(engine, 1033, odyssey::kRtpcAttached, 0.0f, 10);

  // Deploy bar start & stop
  const auto bar_start = engine.ClassifyPostForTelemetry(MakePost(1030, odyssey::kEvMiningRigDeployBarStart, 1000));
  Check(bar_start.semantic_id == SemanticEventId::MiningRigDeployBarStart &&
            (bar_start.flags & kEventFlagLocalVerified) != 0,
        "MiningRigDeployBarStart classified and local-verified even when haptics inactive");
  const auto bar_stop = engine.ClassifyPostForTelemetry(MakePost(1030, odyssey::kEvMiningRigDeployBarStop, 1500));
  Check(bar_stop.semantic_id == SemanticEventId::MiningRigDeployBarStop &&
            (bar_stop.flags & kEventFlagLocalVerified) != 0,
        "MiningRigDeployBarStop classified and local-verified");

  // Unpositioned Spawned within 2.5 s of deploy bar -> LocalVerified; duplicate within 500 ms -> Duplicate!
  const auto spawn1 = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 1600, 1, -1.0f, 0.0f));
  Check(spawn1.semantic_id == SemanticEventId::MiningRigSpawned &&
            (spawn1.flags & kEventFlagLocalVerified) != 0 &&
            (spawn1.flags & kEventFlagDuplicate) == 0,
        "unpositioned MiningRigSpawned within 2.5 s of deploy bar is local-verified");
  const auto spawn1_dup = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 1640, 1, 4.0f, 0.2f));
  Check(spawn1_dup.semantic_id == SemanticEventId::MiningRigSpawned &&
            (spawn1_dup.flags & kEventFlagLocalVerified) == 0 &&
            (spawn1_dup.flags & kEventFlagDuplicate) != 0,
        "dual-entity MiningRigSpawned duplicate within 500 ms marked Duplicate, not LocalVerified");

  // Distant (>30 m), stale unpositioned (>2.5 s), failed (playing=0), and NPC emitters are NOT LocalVerified
  const auto spawn_far = engine.ClassifyPostForTelemetry(MakePost(1032, odyssey::kEvMiningRigSpawned, 2300, 1, 45.0f, 0.0f));
  Check(spawn_far.semantic_id == SemanticEventId::MiningRigSpawned &&
            (spawn_far.flags & kEventFlagLocalVerified) == 0,
        "distant (>30 m) MiningRigSpawned is emitted raw but NOT local-verified");
  const auto spawn_stale = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 5000, 1, -1.0f, 0.0f));
  Check((spawn_stale.flags & kEventFlagLocalVerified) == 0,
        "stale unpositioned MiningRigSpawned (>2.5 s after deploy bar) is NOT local-verified");
  const auto spawn_npc = engine.ClassifyPostForTelemetry(MakePost(1033, odyssey::kEvMiningRigSpawned, 5100, 1, 3.0f, 0.0f));
  Check((spawn_npc.flags & kEventFlagLocalVerified) == 0,
        "explicitly non-player MiningRigSpawned is NOT local-verified");
  const auto spawn_failed = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 5200, 0, 3.0f, 0.0f));
  Check((spawn_failed.flags & kEventFlagPlaying) == 0 && (spawn_failed.flags & kEventFlagLocalVerified) == 0,
        "failed (playing=0) MiningRigSpawned is NOT local-verified");

  // Second rig >500 ms later at 6 m -> LocalVerified, followed by Unpack -> Unpacked -> Pack -> Packed
  const auto spawn2 = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 5300, 1, 6.0f, -0.4f));
  Check((spawn2.flags & kEventFlagLocalVerified) != 0 && (spawn2.flags & kEventFlagHasSpatial) != 0,
        "close MiningRigSpawned after dedup window is local-verified with spatial metadata");
  const auto unpack_b = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStart, 5400, 1, 6.0f, -0.4f));
  const auto unpack_e = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStop, 6200, 1, 6.0f, -0.4f));
  const auto pack_b = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigPackStart, 8000, 1, 4.5f, 0.1f));
  const auto pack_e = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigPackStop, 9000, 1, 4.5f, 0.1f));
  Check(unpack_b.semantic_id == SemanticEventId::MiningRigUnpackStart && (unpack_b.flags & kEventFlagLocalVerified),
        "MiningRigUnpackStart local-verified");
  Check(unpack_e.semantic_id == SemanticEventId::MiningRigUnpacked && (unpack_e.flags & kEventFlagLocalVerified),
        "MiningRigUnpacked local-verified");
  Check(pack_b.semantic_id == SemanticEventId::MiningRigPackStart && (pack_b.flags & kEventFlagLocalVerified),
        "MiningRigPackStart local-verified");
  Check(pack_e.semantic_id == SemanticEventId::MiningRigPacked && (pack_e.flags & kEventFlagLocalVerified),
        "MiningRigPacked local-verified");

  // Unknown raw Wwise event passes through cleanly with SemanticEventId::None
  const auto raw = engine.ClassifyPostForTelemetry(MakePost(1031, 0x12345678u, 9100, 1, 12.0f, 0.5f));
  Check(raw.semantic_id == SemanticEventId::None && raw.event_id == 0x12345678u &&
            (raw.flags & kEventFlagPlaying) != 0 && (raw.flags & kEventFlagLocalVerified) == 0,
        "unmapped raw Wwise PostEvent passes through with SemanticEventId::None");

  // Docked in orbital bay suppresses local verification of MiningRig & Scorpion boarding
  State(engine, odyssey::kStOnFootLocation, odyssey::kStNotOnFoot, 9500);
  State(engine, odyssey::kStPlayerLocation, odyssey::kStInsideDockingBay, 9500);
  const auto docked_rig = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 9600, 1, 3.0f, 0.0f));
  Check((docked_rig.flags & kEventFlagDockedInShip) != 0 && (docked_rig.flags & kEventFlagLocalVerified) == 0,
        "orbital docking bay clears LocalVerified for MiningRigSpawned");
  const auto docked_scorp = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStart, 9650, 0));
  Check((docked_scorp.flags & kEventFlagLocalVerified) == 0,
        "orbital docking bay clears LocalVerified for Scorpion auto-rotate");

  // Planetary pad allows Scorpion boarding (even with playing=0 on AutoRotate)
  State(engine, odyssey::kStPlayerLocation, odyssey::kStInsideDockingBayPlanet, 9700);
  const auto pad_rot_b = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStart, 9750, 0));
  const auto pad_rot_e = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStop, 9900, 0));
  Check(pad_rot_b.semantic_id == SemanticEventId::ScorpionAutoRotateStart && (pad_rot_b.flags & kEventFlagLocalVerified),
        "planetary pad allows ScorpionAutoRotateStart with playing=0");
  Check(pad_rot_e.semantic_id == SemanticEventId::ScorpionAutoRotateStop && (pad_rot_e.flags & kEventFlagLocalVerified),
        "planetary pad allows ScorpionAutoRotateStop after Start");

  // L5: ScorpionAutoRotateStop expires after 3500 ms watchdog
  const auto rot_b2 = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStart, 11000, 0));
  Check((rot_b2.flags & kEventFlagLocalVerified) != 0, "ScorpionAutoRotateStart armed for expiry check");
  const auto rot_e_expired = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStop, 14600, 0));
  Check((rot_e_expired.flags & kEventFlagLocalVerified) == 0,
        "ScorpionAutoRotateStop expires after 3500 ms");

  // L5: Owned active rig stop verifies even if player drove >30 m away within 4000 ms,
  // while an unrelated distant rig or expired stop (>4000 ms) does not.
  State(engine, odyssey::kStPlayerLocation, odyssey::kStOutsideStation, 15000);
  const auto own_unpack_b = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStart, 15100, 1, 5.0f, 0.0f));
  Check((own_unpack_b.flags & kEventFlagLocalVerified) != 0, "owned rig UnpackStart verified");
  const auto other_far_e = engine.ClassifyPostForTelemetry(MakePost(1032, odyssey::kEvMiningRigUnpackStop, 15500, 1, 45.0f, 0.0f));
  Check((other_far_e.flags & kEventFlagLocalVerified) == 0, "unrelated distant rig UnpackStop not verified");
  const auto own_far_e = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStop, 16000, 1, 45.0f, 0.0f));
  Check((own_far_e.flags & kEventFlagLocalVerified) != 0,
        "owned rig UnpackStop verifies even after driving past 30 m within 4000 ms");
  const auto own_pack_b = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigPackStart, 17000, 1, 5.0f, 0.0f));
  Check((own_pack_b.flags & kEventFlagLocalVerified) != 0, "owned rig PackStart verified");
  const auto own_pack_expired = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigPackStop, 21500, 1, 45.0f, 0.0f));
  Check((own_pack_expired.flags & kEventFlagLocalVerified) == 0,
        "owned rig PackStop does not verify past 4000 ms watchdog when >30 m");

  // L5: On-foot death clears telemetry transient flags (deploy bar, active rig, scorpion autorotate)
  engine.ClassifyPostForTelemetry(MakePost(1030, odyssey::kEvMiningRigDeployBarStart, 22000, 1));
  engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStart, 22050, 1, 4.0f, 0.0f));
  engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStart, 22100, 0));
  State(engine, odyssey::kStOnFootDeath, odyssey::kStDeath, 22200);
  const auto post_death_spawn = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigSpawned, 22300, 1, -1.0f, 0.0f));
  const auto post_death_unpack = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvMiningRigUnpackStop, 22350, 1, 45.0f, 0.0f));
  const auto post_death_rot = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvScorpionAutoRotateStop, 22400, 0));
  Check((post_death_spawn.flags & kEventFlagLocalVerified) == 0 &&
            (post_death_unpack.flags & kEventFlagLocalVerified) == 0 &&
            (post_death_rot.flags & kEventFlagLocalVerified) == 0,
        "OnFootDeath resets telemetry deploy bar, active rig, and scorpion autorotate flags");
  // Law & Disorder 4.5.0.0 incoming manifest scan & neutraliser jam semantic IDs
  const auto mf_start = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvManifestScanLoop, 22500, 1));
  const auto mf_complete = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvManifestScanComplete, 22600, 1));
  const auto mf_evaded = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvManifestScanEvaded, 22700, 1));
  const auto mf_jam = engine.ClassifyPostForTelemetry(MakePost(1031, odyssey::kEvManifestJamSuccess, 22800, 1));
  Check(mf_start.semantic_id == SemanticEventId::ManifestScanStart && (mf_start.flags & kEventFlagLocalVerified) &&
        mf_complete.semantic_id == SemanticEventId::ManifestScanComplete && (mf_complete.flags & kEventFlagLocalVerified) &&
        mf_evaded.semantic_id == SemanticEventId::ManifestScanEvaded && (mf_evaded.flags & kEventFlagLocalVerified) &&
        mf_jam.semantic_id == SemanticEventId::ManifestJamSuccess && (mf_jam.flags & kEventFlagLocalVerified),
        "ManifestScanStart/Complete/Evaded/JamSuccess classify and local-verify cleanly");
}

void TestTelemetryOnlyMetadataAndDockedCounter() {
  OnFootHaptics engine;
  // Register >2048 actors via AcceptTelemetryMetadata: must NEVER increment actor_overflows or rejected,
  // while preserving attached/docked actor tracking in O(1).
  engine.AcceptTelemetryMetadata({OnFootInputKind::Register, 1, 1, 0, 0, 0, 1});
  engine.AcceptTelemetryMetadata({OnFootInputKind::Parameter, 1, 2, odyssey::kRtpcAttached, 0, 0, 1, 1.0f});
  engine.AcceptTelemetryMetadata({OnFootInputKind::Switch, 1, 3, odyssey::kSwDockStatus, odyssey::kSwDocked, 0, 1});
  for (std::uint64_t id = 2; id <= 2200; ++id) {
    engine.AcceptTelemetryMetadata({OnFootInputKind::Register, id, 10 + id, 0, 0, 0, 1});
  }
  const auto st = engine.Stats();
  Check(st.actor_overflows == 0 && st.rejected == 0 && st.accepted == 0,
        "AcceptTelemetryMetadata never faults on actor overflow or mutates haptic stats");
  const auto docked_ev = engine.ClassifyPostForTelemetry(MakePost(2200, odyssey::kEvMiningRigSpawned, 3000, 1, 4.0f, 0.0f));
  Check((docked_ev.flags & kEventFlagDockedInShip) != 0 && (docked_ev.flags & kEventFlagLocalVerified) == 0,
        "eviction preserves player attached+docked emitter and O(1) PlayerDockedInShip reports docked");

  // Undocking clears O(1) docked_actor_count_ cleanly
  engine.AcceptTelemetryMetadata({OnFootInputKind::Switch, 1, 3100, odyssey::kSwDockStatus, odyssey::kSwUndocked, 0, 1});
  const auto undocked_ev = engine.ClassifyPostForTelemetry(MakePost(2200, odyssey::kEvMiningRigSpawned, 3200, 1, 4.0f, 0.0f));
  Check((undocked_ev.flags & kEventFlagDockedInShip) == 0 && (undocked_ev.flags & kEventFlagLocalVerified) != 0,
        "undock switch decrements docked_actor_count_ back to 0");

  // Re-dock then unregister also clears docked_actor_count_ cleanly
  engine.AcceptTelemetryMetadata({OnFootInputKind::Switch, 1, 3300, odyssey::kSwDockStatus, odyssey::kSwDocked, 0, 1});
  engine.AcceptTelemetryMetadata({OnFootInputKind::Unregister, 1, 3400, 0, 0, 0, 1});
  const auto unreg_ev = engine.ClassifyPostForTelemetry(MakePost(2200, odyssey::kEvMiningRigSpawned, 4000, 1, 4.0f, 0.0f));
  Check((unreg_ev.flags & kEventFlagDockedInShip) == 0 && (unreg_ev.flags & kEventFlagLocalVerified) != 0,
        "unregistering docked emitter decrements docked_actor_count_ cleanly");
}
}  // namespace

int main() {
  TestRingBufferProtocol();
  TestConcurrentWriterReaderStress();
  TestTelemetryClassification();
  TestTelemetryOnlyMetadataAndDockedCounter();
  std::puts("PASS event bridge seqlock ring, concurrent stress, session restart, telemetry metadata, and classification");
  return 0;
}
