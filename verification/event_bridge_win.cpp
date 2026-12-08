#include "edtrace/event_bridge_win.hpp"
#include "edtrace/odyssey_haptics_catalog.hpp"
#include "edtrace/onfoot_runtime.hpp"
#include "result_file.hpp"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
edtrace::HapticFrame last_output{};
bool last_output_active = false;
}  // namespace

namespace edtrace {
void XInputOutputSetOnFootFrame(HapticFrame frame, bool active) noexcept {
  last_output = active ? frame : HapticFrame{};
  last_output_active = active;
}
}  // namespace edtrace

namespace {
void Check(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}

edtrace::OnFootInput MakePost(std::uint64_t object, std::uint32_t event_id, std::uint64_t ms,
                              std::uint32_t playing = 1, float distance = -1.0f, float azimuth = 0.0f) {
  edtrace::OnFootInput input{};
  input.kind = edtrace::OnFootInputKind::Post;
  input.object = object;
  input.milliseconds = ms;
  input.id = event_id;
  input.playing = playing;
  input.distance = distance;
  input.azimuth = azimuth;
  return input;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  using namespace edtrace;
  try {
    Check(argc >= 3, "expected <bridge-file-path> <result-file-path> [keep-open-check]");
    const std::wstring bridge_path = argv[1];
    verification_result_path = argv[2];

    // 0. Default disabled stats report error == ERROR_SUCCESS (0), and EventBridgeSetError / Stop work cleanly
    const auto initial_stats = EventBridgeGetStats();
    Check(!initial_stats.enabled && !initial_stats.active && initial_stats.error == ERROR_SUCCESS,
          "default disabled EventBridgeGetStats reports ERROR_SUCCESS");
    EventBridgeSetError(ERROR_REVISION_MISMATCH);
    Check(EventBridgeGetStats().error == ERROR_REVISION_MISMATCH, "EventBridgeSetError surfaces diagnostic error");
    EventBridgeStop();
    Check(EventBridgeGetStats().error == ERROR_SUCCESS, "EventBridgeStop clears diagnostic error");

    // 1. Reject opening a directory, foreign non-empty file, and hard link; accept short & oversized valid EDEV files
    const auto slash = bridge_path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
      const std::wstring dir = bridge_path.substr(0, slash);
      Check(EventBridgeStartAtPath(dir.c_str()) != ERROR_SUCCESS,
            "EventBridgeStartAtPath rejects a directory path");
      EventBridgeStop();

      // Foreign non-empty file must be refused without overwriting its contents
      const std::wstring foreign_path = dir + L"\\foreign-test.bin";
      {
        HANDLE f = CreateFileW(foreign_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(f != INVALID_HANDLE_VALUE, "create foreign test file");
        const char payload[] = "FOREIGN_DATA_DO_NOT_OVERWRITE";
        DWORD written = 0;
        Check(WriteFile(f, payload, sizeof(payload) - 1, &written, nullptr) && written == sizeof(payload) - 1,
              "write foreign payload");
        CloseHandle(f);
      }
      Check(EventBridgeStartAtPath(foreign_path.c_str()) == ERROR_INVALID_DATA,
            "EventBridgeStartAtPath rejects foreign non-empty file with ERROR_INVALID_DATA");
      EventBridgeStop();
      {
        HANDLE f = CreateFileW(foreign_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(f != INVALID_HANDLE_VALUE, "reopen foreign test file");
        char verify[64]{};
        DWORD read_n = 0;
        Check(ReadFile(f, verify, sizeof(verify), &read_n, nullptr) &&
                  std::strncmp(verify, "FOREIGN_DATA_DO_NOT_OVERWRITE", 29) == 0,
              "foreign file contents left untouched");
        CloseHandle(f);
      }
      DeleteFileW(foreign_path.c_str());

      // Hard-linked file (nNumberOfLinks > 1) must be refused with ERROR_ACCESS_DENIED
      const std::wstring link_target = dir + L"\\link-target.bin";
      const std::wstring link_alias = dir + L"\\link-alias.bin";
      {
        HANDLE f = CreateFileW(link_target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(f != INVALID_HANDLE_VALUE, "create hard-link target");
        CloseHandle(f);
      }
      if (CreateHardLinkW(link_alias.c_str(), link_target.c_str(), nullptr)) {
        Check(EventBridgeStartAtPath(link_alias.c_str()) == ERROR_ACCESS_DENIED,
              "EventBridgeStartAtPath rejects hard-linked file (nNumberOfLinks > 1)");
        EventBridgeStop();
        DeleteFileW(link_alias.c_str());
      }
      DeleteFileW(link_target.c_str());

      // Short (100-byte) valid-magic file grows cleanly to sizeof(EventBridgeBuffer);
      // oversized (40000-byte) valid-magic file is mapped without truncation.
      const std::wstring sized_path = dir + L"\\sized-valid.bin";
      {
        HANDLE f = CreateFileW(sized_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(f != INVALID_HANDLE_VALUE, "create short valid EDEV file");
        std::vector<std::uint8_t> short_buf(100, 0);
        std::memcpy(short_buf.data(), &kEventBridgeMagic, sizeof(kEventBridgeMagic));
        DWORD written = 0;
        Check(WriteFile(f, short_buf.data(), static_cast<DWORD>(short_buf.size()), &written, nullptr) && written == 100,
              "write short valid EDEV file");
        CloseHandle(f);
      }
      Check(EventBridgeStartAtPath(sized_path.c_str()) == ERROR_SUCCESS,
            "EventBridgeStartAtPath grows 100-byte valid EDEV file cleanly");
      EventBridgeStop();
      {
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        Check(GetFileAttributesExW(sized_path.c_str(), GetFileExInfoStandard, &attr) &&
                  attr.nFileSizeHigh == 0 && attr.nFileSizeLow == sizeof(EventBridgeBuffer),
              "100-byte valid EDEV file grew to exact EventBridgeBuffer size");
      }
      {
        HANDLE f = CreateFileW(sized_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(f != INVALID_HANDLE_VALUE, "create oversized valid EDEV file");
        std::vector<std::uint8_t> big_buf(40000, 0);
        std::memcpy(big_buf.data(), &kEventBridgeMagic, sizeof(kEventBridgeMagic));
        DWORD written = 0;
        Check(WriteFile(f, big_buf.data(), static_cast<DWORD>(big_buf.size()), &written, nullptr) && written == 40000,
              "write oversized valid EDEV file");
        CloseHandle(f);
      }
      Check(EventBridgeStartAtPath(sized_path.c_str()) == ERROR_SUCCESS,
            "EventBridgeStartAtPath maps oversized valid EDEV file without truncating");
      EventBridgeStop();
      {
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        Check(GetFileAttributesExW(sized_path.c_str(), GetFileExInfoStandard, &attr) &&
                  attr.nFileSizeHigh == 0 && attr.nFileSizeLow == 40000,
              "oversized valid EDEV file size preserved (no truncation)");
      }
      DeleteFileW(sized_path.c_str());
    }

    // 1b. Verify M1: failed start -> ResetOnFootFeedback() allows a subsequent StartOnFootFeedback() to accept events!
    StartOnFootFeedback(0.0f, false, 0.0f, false, nullptr, nullptr, false, 0.0f);
    StopOnFootFeedback();
    ResetOnFootFeedback();

    // 2. Start file-backed event bridge and wire through OnFootRuntime with on-foot haptics OFF
    Check(EventBridgeStartAtPath(bridge_path.c_str()) == ERROR_SUCCESS,
          "EventBridgeStartAtPath creates and maps edup-nhoe-events.bin");
    const auto st0 = EventBridgeGetStats();
    Check(st0.enabled && st0.active && st0.error == ERROR_SUCCESS && st0.published == 0,
          "EventBridgeGetStats reports active bridge");

    // Open an independent read-only MemoryMappedFile view (simulating SrvSurvey-XP)
    HANDLE reader_file = CreateFileW(
        bridge_path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    Check(reader_file != INVALID_HANDLE_VALUE, "external reader opens edup-nhoe-events.bin concurrently");
    HANDLE reader_map = CreateFileMappingW(reader_file, nullptr, PAGE_READONLY, 0, sizeof(EventBridgeBuffer), nullptr);
    Check(reader_map != nullptr, "external reader maps edup-nhoe-events.bin read-only");
    const auto* reader_view =
        static_cast<const EventBridgeBuffer*>(MapViewOfFile(reader_map, FILE_MAP_READ, 0, 0, sizeof(EventBridgeBuffer)));
    Check(reader_view != nullptr, "external reader maps read-only view");

    EventBridgeRingReader reader(false);
    std::vector<EventBridgeSlot> received;

    // Start OnFootRuntime with onfoot_enabled=false so ZERO haptics output, while telemetry sink IS active
    StartOnFootFeedback(0.0f, false, 0.0f, false, nullptr, nullptr, false, 0.0f);
    SetOnFootTelemetrySink(&EventBridgePublish);

    QueueOnFootInput({OnFootInputKind::Register, 1030, 100, 0, 0, 0, 1});
    QueueOnFootInput({OnFootInputKind::Register, 1031, 100, 0, 0, 0, 1});
    QueueOnFootInput(MakePost(1030, odyssey::kEvMiningRigDeployBarStart, 1000, 1));
    QueueOnFootInput(MakePost(1031, odyssey::kEvMiningRigSpawned, 1400, 1, 4.2f, -0.25f));
    QueueOnFootInput(MakePost(1031, odyssey::kEvMiningRigSpawned, 1430, 1, 4.2f, -0.25f));  // duplicate
    QueueOnFootInput(MakePost(1031, odyssey::kEvMiningRigUnpackStop, 2100, 1, 4.2f, -0.25f));
    QueueOnFootInput(MakePost(1031, odyssey::kEvMiningRigPackStop, 3500, 1, 3.8f, 0.15f));
    QueueOnFootInput(MakePost(1031, 0xCAFEBABEu, 3600, 1, 7.5f, 0.0f));  // raw unmapped event

    // Tick with ready=false (unfocused desktop!) — haptics must stay silent while telemetry publishes all 6 posts
    // and M3 ensures zero haptic stats_.rejected / actor_overflows inflation!
    TickOnFootFeedback(false, 3610);
    Check(!HapticNonzero(last_output) && !last_output_active,
          "telemetry-only mode produces zero controller rumble");
    const auto rt_stats = GetOnFootRuntimeStats();
    Check(!rt_stats.faulted && rt_stats.rejected == 0 && rt_stats.actor_overflows == 0,
          "telemetry-only mode produces zero haptic rejections and zero actor overflows");

    const std::size_t n = reader.Poll(reader_view, [&](const EventBridgeSlot& s) { received.push_back(s); });
    Check(n == 6 && received.size() == 6, "reader observes all 6 published events via shared file mmap");
    Check(received[0].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigDeployBarStart) &&
              (received[0].flags & kEventFlagLocalVerified) != 0,
          "slot 1 is local-verified MiningRigDeployBarStart");
    Check(received[1].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigSpawned) &&
              (received[1].flags & kEventFlagLocalVerified) != 0 &&
              received[1].game_object == 1031 &&
              std::fabs(received[1].distance_m - 4.2f) < 0.001f &&
              std::fabs(received[1].azimuth - (-0.25f)) < 0.001f &&
              received[1].unix_ms > 1700000000000ull,
          "slot 2 is local-verified MiningRigSpawned with spatial metadata and UTC unix_ms");
    Check(received[2].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigSpawned) &&
              (received[2].flags & kEventFlagDuplicate) != 0 &&
              (received[2].flags & kEventFlagLocalVerified) == 0,
          "slot 3 flags dual-entity duplicate MiningRigSpawned");
    Check(received[3].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigUnpacked) &&
              (received[3].flags & kEventFlagLocalVerified) != 0,
          "slot 4 is local-verified MiningRigUnpacked");
    Check(received[4].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigPacked) &&
              (received[4].flags & kEventFlagLocalVerified) != 0,
          "slot 5 is local-verified MiningRigPacked");
    Check(received[5].semantic_id == static_cast<std::uint16_t>(SemanticEventId::None) &&
              received[5].event_id == 0xCAFEBABEu,
          "slot 6 passes raw unmapped Wwise event ID");

    // 3. Verify Elite restart while external reader STILL holds the file mapped!
    const std::uint64_t session1 = reader.SessionId();
    SetOnFootTelemetrySink(nullptr);
    EventBridgeStop();
    Check((reader_view->header.flags & kEventHeaderFlagActive) == 0,
          "EventBridgeStop clears header active bit visible to live reader");

    Check(EventBridgeStartAtPath(bridge_path.c_str()) == ERROR_SUCCESS,
          "restarting EventBridge while external reader keeps file mapped succeeds (no ERROR_USER_MAPPED_FILE)");
    EventBridgeHeartbeat();
    EventBridgePublish({4000, 2048, odyssey::kEvMiningRigSpawned, PublishedEventKind::Post,
                        SemanticEventId::MiningRigSpawned,
                        kEventFlagPlaying | kEventFlagHasSpatial | kEventFlagLocalVerified, 5.5f, 0.3f});
    EventBridgePublish({4500, 2048, odyssey::kEvMiningRigPackStop, PublishedEventKind::Post,
                        SemanticEventId::MiningRigPacked,
                        kEventFlagPlaying | kEventFlagHasSpatial | kEventFlagLocalVerified, 5.1f, -0.1f});

    received.clear();
    const std::size_t n2 = reader.Poll(reader_view, [&](const EventBridgeSlot& s) { received.push_back(s); });
    Check(reader.SessionId() != session1, "live reader detects new session_id without reopening file");
    Check(n2 == 2 && received[0].seq == 1 && received[0].game_object == 2048 &&
              received[1].seq == 2 &&
              received[1].semantic_id == static_cast<std::uint16_t>(SemanticEventId::MiningRigPacked),
          "live reader receives new session events seamlessly from seq 1");

    UnmapViewOfFile(reader_view);
    CloseHandle(reader_map);
    CloseHandle(reader_file);
    EventBridgeStop();
    StopOnFootFeedback();

    Check(VerificationResult("PASS"), "result file write failed");
    std::puts("PASS Windows/Wine file-backed event bridge mmap, concurrent reader, and session restart");
    return 0;
  } catch (const std::exception& error) {
    edtrace::SetOnFootTelemetrySink(nullptr);
    edtrace::EventBridgeStop();
    edtrace::StopOnFootFeedback();
    VerificationResult(std::string("FAIL ") + error.what());
    std::fprintf(stderr, "FAIL %s\n", error.what());
    return 1;
  }
}
