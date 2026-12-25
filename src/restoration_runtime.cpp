#include "edtrace/feedback_mix.hpp"
#ifndef ED_CROSSOVER_COMPAT
#include "edtrace/seat.hpp"
#include <deque>
#include <system_error>
#include "edtrace/linux_controller_output.hpp"
#include "edtrace/steam_controller.hpp"
#endif
#include "edtrace/restoration_runtime.hpp"
#include "edtrace/control.hpp"
#include "edtrace/capture_request.hpp"
#include "edtrace/session_retention.hpp"
#include "edtrace/device_log.hpp"
#include "edtrace/profile.hpp"
#include "edtrace/runtime_targets.hpp"
#include "edup_build_identity.hpp"
#include "edtrace/xinput_output.hpp"
#include "edtrace/output_slot_router.hpp"
#ifdef ED_CROSSOVER_COMPAT
#include "edtrace/mac_output.hpp"
// Read the loader-resolved import directly instead of taking the address
// of MinGW's local XInput import stub.
extern "C" edtrace::MotorBackend __imp_XInputSetState;
#endif
#include "edtrace/motor_headroom.hpp"
#include "MinHook.h"
#include "edtrace/motor_ownership.hpp"
#include "edtrace/natural_probe.hpp"
#include "edtrace/gameinput_output.hpp"
#ifndef ED_CROSSOVER_COMPAT
#include "edtrace/dinput_ffb.hpp"
#include "edtrace/flight_stick.hpp"
#endif
#include "edtrace/gameinput_release.hpp"
#include "edtrace/gameinput_compat.hpp"
#include "edtrace/gameinput_compat_hid.hpp"
#include "edtrace/authored_triggers.hpp"
#include "edtrace/authored_trigger_trace.hpp"
#include "edtrace/haptics_config.hpp"
#include "edtrace/bindings_triggers_win.hpp"
#include "edtrace/event_bridge_win.hpp"
#include "edtrace/onfoot_event_trace.hpp"
#include "edtrace/onfoot_runtime.hpp"
#include "edtrace/ship_weapon_haptics.hpp"
#ifdef ED_VR_HAPTICS_MIRROR
#include "edtrace/vr_output.hpp"
#include "edtrace/vr_auto_launch.hpp"
#include "edtrace/meta_output.hpp"
#endif
#include <bcrypt.h>
#ifndef ED_CROSSOVER_COMPAT
#include <softpub.h>
#endif
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <cwchar>
#include <utility>

namespace edtrace { namespace {
INIT_ONCE once = INIT_ONCE_STATIC_INIT;
HANDLE stop_event = nullptr, done_event = nullptr, error_event = nullptr;
std::atomic<bool> events_ready{false};
std::atomic<DWORD> shutdown_error{0};
std::atomic<DWORD> start_error{ERROR_NOT_READY};
std::atomic<bool> profile_match{false}, stopped{false};
std::atomic<bool> exact_hash_match{false};
std::atomic<std::uint32_t> resolved_target_mask{0};
const char* resolution_mode = "pending";
const char* resolution_stage = "uninitialized";
std::wstring log_directory;
std::atomic<DWORD> gameinput_error{ERROR_NOT_READY};
const char* controller_output_mode = "auto";
const char* startup_stage = "profile";
bool gameinput_attempted = false;
std::atomic<DWORD> trigger_hook_error{ERROR_NOT_READY}, trigger_trace_error{ERROR_NOT_READY};
std::atomic<DWORD> onfoot_trace_error{0};
std::atomic<std::uint8_t> trigger_handedness_mode{static_cast<std::uint8_t>(TriggerHandedness::Auto)};
std::atomic<std::uint8_t> trigger_swap_mask{0};
std::atomic<bool> trigger_bindings_loaded{false};
std::atomic<DWORD> output_restore_error{ERROR_SUCCESS};
#ifndef ED_CROSSOVER_COMPAT
std::atomic<const char*> output_routing{"xinput-detour"};
std::atomic<unsigned> steam_motors{0};
#endif
#ifdef ED_VR_HAPTICS_MIRROR
bool VrSessionFocused() noexcept {
  return VrOutputGetStats().focused;
}
#endif
using GetCapabilitiesFn = DWORD (WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);

template <typename T> T Symbol(HMODULE module, const char* name) noexcept {
  const auto address = GetProcAddress(module, name); T result{};
  static_assert(sizeof(result) == sizeof(address)); std::memcpy(&result, &address, sizeof(result)); return result;
}
#ifdef ED_CROSSOVER_COMPAT
bool IsArmCrossOver() noexcept {
  if (GetFileAttributesW(L"\\\\?\\unix/System/Library/CoreServices/SystemVersion.plist") == INVALID_FILE_ATTRIBUTES)
    return false;
  using MachineQuery = BOOL (WINAPI*)(HANDLE, USHORT*, USHORT*);
  const auto query = Symbol<MachineQuery>(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2");
  USHORT process = 0, native = 0;
  return query && query(GetCurrentProcess(), &process, &native) && native == IMAGE_FILE_MACHINE_ARM64;
}
#endif
std::wstring Path(HMODULE module) {
  std::array<wchar_t, 32768> value{};
  const DWORD size = GetModuleFileNameW(module, value.data(), static_cast<DWORD>(value.size()));
  return size && size < value.size() ? std::wstring(value.data(), size) : std::wstring{};
}
std::string Hash(const std::wstring& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {};
  BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
  std::string result;
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) {
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
      std::array<BYTE, 65536> buffer{}; DWORD size = 0; bool valid = true;
      for (;;) {
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &size, nullptr)) { valid = false; break; }
        if (!size) break;
        if (BCryptHashData(hash, buffer.data(), size, 0) < 0) { valid = false; break; }
      }
      std::array<BYTE, 32> digest{};
      if (valid && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0) {
        constexpr char hex[] = "0123456789abcdef";
        for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
      }
      BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
  }
  CloseHandle(file); return result;
}
#ifndef ED_CROSSOVER_COMPAT
const char* ProxyRouting(const std::wstring& path, HMODULE named, HMODULE system, MotorBackend imported,
                         std::string& diagnostic) {
  const auto local = GetModuleHandleW(path.c_str());
  const auto reject = [&](const char* reason) -> const char* {
    diagnostic += " xinput_provider=unrecognized proxy_error=";
    diagnostic += reason;
    return nullptr;
  };
  if (!local || local == system || (named != local && named != system)) return reject("module");
  if (!imported || imported != Symbol<MotorBackend>(local, "XInputSetState")) return reject("motor-export");
  MEMORY_BASIC_INFORMATION memory{};
  if (!VirtualQuery(reinterpret_cast<const void*>(imported), &memory, sizeof(memory)) ||
      memory.AllocationBase != local || memory.Type != MEM_IMAGE || memory.State != MEM_COMMIT ||
      (memory.Protect & PAGE_GUARD) ||
      !(memory.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
    return reject("motor-address");

  // Publisher and product identify the proxy for diagnostics only.
  WINTRUST_FILE_INFO file{};
  file.cbStruct = sizeof(file);
  const auto local_path = Path(local);
  file.pcwszFilePath = (local_path.empty() ? path : local_path).c_str();
  WINTRUST_DATA trust{};
  trust.cbStruct = sizeof(trust);
  trust.dwUIChoice = WTD_UI_NONE;
  trust.fdwRevocationChecks = WTD_REVOKE_NONE;
  trust.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
  trust.dwUnionChoice = WTD_CHOICE_FILE;
  trust.pFile = &file;
  trust.dwStateAction = WTD_STATEACTION_VERIFY;
  GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  bool recognized = false;
  const auto status = WinVerifyTrust(nullptr, &policy, &trust);
  if (status == ERROR_SUCCESS) {
    auto* data = WTHelperProvDataFromStateData(trust.hWVTStateData);
    auto* signer = data ? WTHelperGetProvSignerFromChain(data, 0, FALSE, 0) : nullptr;
    auto* leaf = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
    char organization[] = szOID_ORGANIZATION_NAME;
    wchar_t publisher[128]{};
    recognized = leaf && leaf->pCert &&
        CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, organization, publisher, std::size(publisher)) ==
            std::size(L"CharacterEcho LLC") && _wcsicmp(publisher, L"CharacterEcho LLC") == 0;
  }
#ifdef EDUP_NEXT_DEV_SHA256
  if (status == TRUST_E_NOSIGNATURE && GetProcAddress(local, "edo_XInputReady"))
    recognized = Hash(local_path) == EDUP_NEXT_DEV_SHA256;
#endif
  trust.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &policy, &trust);
  const bool marker = GetProcAddress(local, "edo_HostState") != nullptr;
  const bool next = marker && recognized;
  diagnostic += next ? " xinput_provider=edup-next" : " xinput_provider=local-proxy";
  diagnostic += " xinput_trust_status=" + std::to_string(status) + " edup_marker=" + std::to_string(marker);
  return next ? "edup-next-game-slots" : "proxy-game-slots";
}
#endif
template <typename T> bool Read(std::uintptr_t address, T& value) noexcept {
  SIZE_T bytes = 0;
  return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), &value, sizeof(value), &bytes) && bytes == sizeof(value);
}
#ifndef ED_CROSSOVER_COMPAT
// The installer posts a single short-lived request, independently of saved settings.
void PollMotorPulse(const std::wstring& path, std::uint64_t now, bool check) {
  static std::uint64_t until = 0;
  if (now >= until) routing::pulse_id.clear();
  if (!check || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
  const auto file = CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  FILETIME stamp{}, clock{};
  GetSystemTimeAsFileTime(&clock);
  const auto ticks = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime)<<32) | t.dwLowDateTime; };
  MotorPulse pulse{};
  char id[kControllerIdCapacity+6];
  DWORD n = 0;
  if (GetFileTime(file,nullptr,nullptr,&stamp) &&
      (ticks(clock) >= ticks(stamp) ? ticks(clock)-ticks(stamp) < 10000000 : ticks(stamp)-ticks(clock) < 20000000) &&
      ReadFile(file,&pulse,sizeof(pulse),&n,nullptr) && n==sizeof(pulse) && pulse.Valid() &&
      ReadFile(file,id,sizeof(id),&n,nullptr) && n && n<sizeof(id)) {
    FILE_DISPOSITION_INFO consumed{TRUE};
    if (SetFileInformationByHandle(file,FileDispositionInfo,&consumed,sizeof(consumed))) {
      routing::pulse_id.assign(id,n);
      routing::pulse=pulse;
      until=now+(routing::pulse_id.rfind("voice:",0)==0 ? seat::PreviewDuration(pulse.level-1) : kMotorPulseMs);
      if (!pulse.level) routing::pulse_id.clear();
    }
  }
  CloseHandle(file);
}
#endif

struct ConfigFileStamp {
  bool exists = false;
  DWORD size_low = 0, size_high = 0;
  FILETIME write_time{};
  std::uint32_t tag=0;
};
enum class ConfigLoadStatus { Unchanged, Loaded, Missing, TransientFailure };
ConfigLoadStatus LoadHapticsConfigFile(const std::wstring& path, ConfigFileStamp& stamp,
                                       HapticsConfig& config, bool force) noexcept {
  try {
    constexpr std::size_t kMaxConfigBytes = 262144;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) != 0 &&
                        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    if (!exists) {
      const bool changed = force || stamp.exists;
      stamp = {};
      if (changed) config = HapticsConfig{};
      return changed ? ConfigLoadStatus::Missing : ConfigLoadStatus::Unchanged;
    }
    // Reject oversized files explicitly rather than parsing a truncated prefix.
    if (info.nFileSizeHigh != 0 || info.nFileSizeLow > kMaxConfigBytes) {
      return ConfigLoadStatus::TransientFailure;
    }
    const bool same = !force && stamp.exists &&
                      stamp.size_low == info.nFileSizeLow && stamp.size_high == info.nFileSizeHigh &&
                      stamp.write_time.dwLowDateTime == info.ftLastWriteTime.dwLowDateTime &&
                      stamp.write_time.dwHighDateTime == info.ftLastWriteTime.dwHighDateTime;
    if (same) return ConfigLoadStatus::Unchanged;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      return ConfigLoadStatus::TransientFailure;
    }
    BY_HANDLE_FILE_INFORMATION handle_info{};
    if (!GetFileInformationByHandle(file, &handle_info) ||
        handle_info.nFileSizeHigh != 0 || handle_info.nFileSizeLow > kMaxConfigBytes ||
        handle_info.nFileSizeLow != info.nFileSizeLow ||
        handle_info.ftLastWriteTime.dwLowDateTime != info.ftLastWriteTime.dwLowDateTime ||
        handle_info.ftLastWriteTime.dwHighDateTime != info.ftLastWriteTime.dwHighDateTime) {
      CloseHandle(file);
      return ConfigLoadStatus::TransientFailure;
    }
    const std::size_t expected_bytes = static_cast<std::size_t>(info.nFileSizeLow);
    std::string contents;
    contents.reserve(expected_bytes);
    std::array<char, 8192> chunk{};
    DWORD read_bytes = 0;
    bool ok = true;
    bool overflow = false;
    while (true) {
      if (!ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &read_bytes, nullptr)) {
        ok = false; break;
      }
      if (!read_bytes) break;
      if (contents.size() + read_bytes > kMaxConfigBytes) { overflow = true; break; }
      contents.append(chunk.data(), read_bytes);
    }
    BY_HANDLE_FILE_INFORMATION post_handle{};
    const bool post_handle_ok = ok && !overflow && GetFileInformationByHandle(file, &post_handle) != 0;
    CloseHandle(file);
    WIN32_FILE_ATTRIBUTE_DATA after_info{};
    const bool consistent = post_handle_ok && contents.size() == expected_bytes &&
        post_handle.nFileSizeHigh == 0 && post_handle.nFileSizeLow == info.nFileSizeLow &&
        post_handle.ftLastWriteTime.dwLowDateTime == info.ftLastWriteTime.dwLowDateTime &&
        post_handle.ftLastWriteTime.dwHighDateTime == info.ftLastWriteTime.dwHighDateTime &&
        GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &after_info) != 0 &&
        (after_info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
        after_info.nFileSizeHigh == info.nFileSizeHigh && after_info.nFileSizeLow == info.nFileSizeLow &&
        after_info.ftLastWriteTime.dwLowDateTime == info.ftLastWriteTime.dwLowDateTime &&
        after_info.ftLastWriteTime.dwHighDateTime == info.ftLastWriteTime.dwHighDateTime;
    if (!consistent) {
      // File changed mid-save or truncated; retain last valid config and retry next tick.
      return ConfigLoadStatus::TransientFailure;
    }
    stamp = {true, info.nFileSizeLow, info.nFileSizeHigh, info.ftLastWriteTime};
    config = ParseHapticsConfigIni(contents.data(), contents.size());
#ifndef ED_CROSSOVER_COMPAT
    stamp.tag=seat::LiveLevels::Tag(contents);
#endif
    return ConfigLoadStatus::Loaded;
  } catch (...) {
    return ConfigLoadStatus::TransientFailure;
  }
}
void ApplyNativeConfig(const HapticsConfig& config) noexcept {
  XInputOutputSetNativeStrength(config.native.EffectiveMainScale(), config.native.EffectiveTriggerScale());
  XInputOutputSetComfortConfig(config.comfort);
  SetNativeMotionCategoryScales(config.native);
  GameInputOutputSetFfbConfig(config.ffb);
#ifndef ED_CROSSOVER_COMPAT
  DInputFfbSetConfig(config.ffb);
#endif
}
void SaveStatus() noexcept {
  if (log_directory.empty()) return;
  try {
    const auto s = RestorationGetStatus();
    const auto routing = GameInputOutputGetRoutingSnapshot();
    const auto gi_stats = GameInputOutputGetStats();
    const auto supplemental = GetOnFootRuntimeStats();
    const auto dynamic_ship = GetDynamicShipCueStats();
    const auto trace_stats = GetOnFootEventTraceStats();
    const auto comfort_cfg = XInputOutputGetComfortConfig();
    const auto event_bridge = EventBridgeGetStats();
#ifndef ED_CROSSOVER_COMPAT
    const auto di_ffb = DInputFfbGetStats();
#endif
#ifdef ED_CROSSOVER_COMPAT
    const auto mac = MacOutputGetStats();
#endif
    const char* active_output = "xinput";
    if (edtrace::routing::enabled.load()) active_output = "multi";
    else if (routing.linux_output && routing.linux_motors) {
      active_output = routing.linux_direct_hid ? "linux-hid" : "linux-sdl";
    } else if (s.gameinput_selected) {
      active_output = s.gameinput_compat_ready ? "gameinput-compat-hid" : "gameinput";
    } else if (routing.ffb_primary && routing.ffb_active) {
      active_output = "gameinput-ffb";
#ifndef ED_CROSSOVER_COMPAT
    } else if (steam_motors.load()) {
      active_output = "steam-hid";
    } else if (const auto* stick_route = FlightStickRoute()) {
      active_output = stick_route;
    } else if (di_ffb.primary && di_ffb.active) {
      active_output = "dinput-ffb";
#endif
    } else if (routing.explicit_choice) {
      active_output = "saved-quiet";
    }
#ifdef ED_CROSSOVER_COMPAT
    if (mac.active) active_output = "macos-corehaptics";
    else if (mac.blocks_fallback) active_output = "macos-handoff";
#endif
    const std::string text = std::string("{\"schema\":8,\"build\":\"" EDUP_BUILD_IDENTITY "\",\"host\":\"dinput8\",\"output\":\"") +
      active_output + "\",\"profile_match\":" + std::to_string(s.profile_match) +
      ",\"resolution_mode\":\"" + resolution_mode + "\"" +
      ",\"resolution_stage\":\"" + resolution_stage + "\"" +
      ",\"exact_hash_match\":" + std::to_string(exact_hash_match.load(std::memory_order_acquire)) +
      ",\"target_mask\":" + std::to_string(resolved_target_mask.load(std::memory_order_acquire)) +
      ",\"start_error\":" + std::to_string(s.start_error) + ",\"shutdown_error\":" + std::to_string(shutdown_error.load()) +
      ",\"output_hook\":" + std::to_string(s.output_hook) +
      ",\"startup_stage\":\"" + startup_stage + "\"" +
      ",\"output_hook_error\":" + std::to_string(XInputOutputGetStats().error) +
      ",\"headroom_error\":" + std::to_string(MotorHeadroomGetStats().installation_error) +
      ",\"headroom_minhook_status\":" + std::to_string(MotorHeadroomGetStats().minhook_status) +
      ",\"minhook_fallback_slots\":" + std::to_string(MH_GetFallbackSlotsInUse()) +
      ",\"headroom_frame_slot\":" + std::to_string(MotorHeadroomGetStats().frame_slot) +
      ",\"headroom_frame_slot_rollback_error\":" + std::to_string(MotorHeadroomGetStats().frame_slot_rollback_error) +
      ",\"output_restore_error\":" + std::to_string(output_restore_error.load()) +
      ",\"controller_output_mode\":\"" + controller_output_mode + "\"" +
#ifdef ED_CROSSOVER_COMPAT
      ",\"platform_profile\":\"macos-crossover\",\"output_routing\":\"game-slots\"" +
      ",\"macos_bridge_error\":" + std::to_string(mac.error) +
      ",\"macos_launch_error\":" + std::to_string(mac.launch_error) +
      ",\"macos_helper_launched\":" + std::to_string(mac.launched) +
      ",\"macos_helper_polls\":" + std::to_string(mac.polls) +
      ",\"macos_frames\":" + std::to_string(mac.frames) +
      ",\"macos_trigger_frames\":" + std::to_string(mac.trigger_frames) +
      ",\"macos_relaunches\":" + std::to_string(mac.relaunches) +
      ",\"macos_status_file\":\"" + MacStatusFilename(mac.relaunches) + "\"" +
      ",\"macos_client_error\":" + std::to_string(mac.client_error) +
      ",\"macos_native_active\":" + std::to_string(mac.active) +
      ",\"macos_blocks_fallback\":" + std::to_string(mac.blocks_fallback) +
      ",\"macos_acquiring\":" + std::to_string(mac.acquiring) +
      ",\"macos_controller_count\":" + std::to_string(mac.controllers) +
      ",\"macos_motor_mask\":" + std::to_string(mac.motors) +
#else
      ",\"platform_profile\":\"standard\",\"output_routing\":\"" + output_routing.load() + "\"" +
#endif
      ",\"headroom\":" + std::to_string(s.headroom) + ",\"gain_enabled\":" + std::to_string(s.gain_enabled) +
      ",\"natural_gain_root_seen\":" + std::to_string(NaturalRestorationGetStatus().root_seen) +
      ",\"natural_gain_layout_mismatch\":" + std::to_string(NaturalRestorationGetStatus().layout_mismatch) +
      ",\"routing_ready\":" + std::to_string(s.routing_ready) + ",\"stopped\":" + std::to_string(s.stopped) +
      ",\"motor_calls\":" + std::to_string(s.motor_calls) + ",\"wwise_calls\":" + std::to_string(s.wwise_calls) +
      ",\"suppressed_engine_zeros\":" + std::to_string(s.suppressed_engine_zeros) +
      ",\"gameinput_error\":" + std::to_string(s.gameinput_error) + ",\"gameinput_initialized\":" + std::to_string(s.gameinput_initialized) +
      ",\"gameinput_attempted\":" + std::to_string(gameinput_attempted) +
      ",\"gameinput_selected\":" + std::to_string(s.gameinput_selected) + ",\"gameinput_matches\":" + std::to_string(s.gameinput_matches) +
      ",\"gameinput_submissions\":" + std::to_string(s.gameinput_submissions) + ",\"gameinput_stops\":" + std::to_string(s.gameinput_stops) +
      ",\"gameinput_runtime_calls\":" + std::to_string(s.gameinput_runtime_calls) + ",\"gameinput_runtime_nonzero_calls\":" + std::to_string(s.gameinput_runtime_nonzero_calls) +
      ",\"gameinput_runtime_last_result\":" + std::to_string(s.gameinput_runtime_last_result) +
      ",\"trigger_hook_error\":" + std::to_string(s.trigger_hook_error) + ",\"trigger_hook_ready\":" + std::to_string(s.trigger_hook_ready) +
      ",\"trigger_contexts\":" + std::to_string(s.trigger_contexts) + ",\"trigger_negotiated\":" + std::to_string(s.trigger_negotiated) +
      ",\"trigger_frames\":" + std::to_string(s.trigger_frames) + ",\"trigger_late_frames\":" + std::to_string(s.trigger_late_frames) +
      ",\"trigger_consume_two\":" + std::to_string(s.trigger_consume_two) + ",\"trigger_consume_four\":" + std::to_string(s.trigger_consume_four) +
      ",\"native_category_scaling\":" + std::to_string(AuthoredTriggersOwnsMotionExecute()) +
      ",\"gameinput_supported_motors\":" + std::to_string(s.gameinput_supported_motors) + ",\"gameinput_trigger_submissions\":" + std::to_string(s.gameinput_trigger_submissions) +
      ",\"gameinput_ffb_active\":" + std::to_string(gi_stats.ffb_active) +
      ",\"gameinput_ffb_error\":" + std::to_string(gi_stats.ffb_error) +
      ",\"gameinput_ffb_motors\":" + std::to_string(gi_stats.ffb_motors) +
      ",\"gameinput_ffb_effects\":" + std::to_string(gi_stats.ffb_effects) +
      ",\"gameinput_ffb_submissions\":" + std::to_string(gi_stats.ffb_submissions) +
      ",\"gameinput_ffb_stops\":" + std::to_string(gi_stats.ffb_stops) +
#ifndef ED_CROSSOVER_COMPAT
      ",\"dinput_ffb_configured\":" + std::to_string(di_ffb.configured) +
      ",\"dinput_ffb_active\":" + std::to_string(di_ffb.active) +
      ",\"dinput_ffb_error\":" + std::to_string(di_ffb.error) +
      ",\"dinput_ffb_axes\":" + std::to_string(di_ffb.axes) +
      ",\"dinput_ffb_effects\":" + std::to_string(di_ffb.effects) +
      ",\"dinput_ffb_submissions\":" + std::to_string(di_ffb.submissions) +
      ",\"dinput_ffb_stops\":" + std::to_string(di_ffb.stops) +
#endif
      ",\"trigger_trace_error\":" + std::to_string(s.trigger_trace_error) +
      ",\"trigger_trace_time_limit_reached\":" + std::to_string(s.trigger_trace_time_limit_reached) +
      ",\"gameinput_compat_error\":" + std::to_string(s.gameinput_compat_error) + ",\"gameinput_compat_ready\":" + std::to_string(s.gameinput_compat_ready) +
      ",\"gameinput_compat_waiting_zero\":" + std::to_string(s.gameinput_compat_waiting_zero) + ",\"gameinput_compat_pending_stop\":" + std::to_string(s.gameinput_compat_pending_stop) +
      ",\"gameinput_hid_error\":" + std::to_string(s.gameinput_hid_error) + ",\"gameinput_hid_write_error\":" + std::to_string(s.gameinput_hid_write_error) +
      ",\"gameinput_hid_writes\":" + std::to_string(s.gameinput_hid_writes) + ",\"gameinput_hid_failures\":" + std::to_string(s.gameinput_hid_failures) +
      ",\"gameinput_compat_triggers\":" + std::to_string(s.gameinput_compat_triggers) + ",\"gameinput_compat_refreshes\":" + std::to_string(s.gameinput_compat_refreshes) +
      ",\"gameinput_compat_native_fences\":" + std::to_string(s.gameinput_compat_native_fences) + ",\"gameinput_compat_suppressed_native\":" + std::to_string(s.gameinput_compat_suppressed_native) +
      ",\"gameinput_compat_vendor\":" + std::to_string(s.gameinput_compat_vendor) + ",\"gameinput_compat_product\":" + std::to_string(s.gameinput_compat_product) +
      ",\"gameinput_compat_matches\":" + std::to_string(s.gameinput_compat_matches) + ",\"gameinput_compat_gamepads\":" + std::to_string(s.gameinput_compat_gamepads) +
      ",\"gameinput_compat_steam_alias\":" + std::to_string(s.gameinput_compat_steam_alias) +
      ",\"onfoot_trace_error\":" + std::to_string(s.onfoot_trace_error) + ",\"onfoot_trace_log_error\":" + std::to_string(s.onfoot_trace_log_error) +
      ",\"onfoot_trace_enabled\":" + std::to_string(s.onfoot_trace_enabled) + ",\"onfoot_trace_open\":" + std::to_string(s.onfoot_trace_open) +
      ",\"onfoot_trace_hooked\":" + std::to_string(s.onfoot_trace_hooked) + ",\"onfoot_trace_posts\":" + std::to_string(s.onfoot_trace_posts) +
      ",\"onfoot_trace_written\":" + std::to_string(s.onfoot_trace_written) + ",\"onfoot_trace_drops\":" + std::to_string(s.onfoot_trace_drops) +
      ",\"onfoot_trace_hook_mask\":" + std::to_string(s.onfoot_trace_hook_mask) + ",\"onfoot_trace_rtpc\":" + std::to_string(s.onfoot_trace_rtpc) +
      ",\"onfoot_trace_time_limit_reached\":" + std::to_string(s.onfoot_trace_time_limit_reached) +
      ",\"onfoot_trace_switch\":" + std::to_string(s.onfoot_trace_switch) + ",\"onfoot_trace_register\":" + std::to_string(s.onfoot_trace_register) +
      ",\"onfoot_trace_unregister\":" + std::to_string(s.onfoot_trace_unregister) +
      ",\"onfoot_trace_positions\":" + std::to_string(trace_stats.position_calls) +
      ",\"onfoot_trace_states\":" + std::to_string(trace_stats.state_calls) +
      ",\"onfoot_configured\":" + std::to_string(s.onfoot_configured) + ",\"onfoot_active\":" + std::to_string(s.onfoot_active) +
      ",\"onfoot_faulted\":" + std::to_string(s.onfoot_faulted) + ",\"onfoot_queued\":" + std::to_string(s.onfoot_queued) +
      ",\"onfoot_processed\":" + std::to_string(s.onfoot_processed) + ",\"onfoot_dropped\":" + std::to_string(s.onfoot_dropped) +
      ",\"onfoot_effects\":" + std::to_string(s.onfoot_effects) + ",\"onfoot_rejected\":" + std::to_string(s.onfoot_rejected) +
      ",\"onfoot_duplicates\":" + std::to_string(s.onfoot_duplicates) + ",\"onfoot_expired_holds\":" + std::to_string(s.onfoot_expired_holds) +
      ",\"onfoot_actor_overflows\":" + std::to_string(s.onfoot_actor_overflows) + ",\"onfoot_output_frames\":" + std::to_string(s.onfoot_output_frames)
      + ",\"ship_combat_configured\":" + std::to_string(supplemental.ship_configured) +
      ",\"ship_combat_active\":" + std::to_string(supplemental.ship_active) +
      ",\"ship_motion_posts\":" + std::to_string(supplemental.ship_motion_posts) +
      ",\"ship_motion_rejected\":" + std::to_string(supplemental.ship_motion_rejected) +
      ",\"ship_dynamic_cues\":" + std::to_string(dynamic_ship.registered_cues) +
      ",\"ship_dynamic_rtpcs\":" + std::to_string(dynamic_ship.registered_rtpcs) +
      ",\"ship_dynamic_cue_overflows\":" + std::to_string(dynamic_ship.cue_overflows) +
      ",\"ship_dynamic_rtpc_overflows\":" + std::to_string(dynamic_ship.rtpc_overflows) +
      ",\"sco_configured\":" + std::to_string(supplemental.sco_configured) +
      ",\"sco_active\":" + std::to_string(supplemental.sco_active) +
      ",\"event_bridge_enabled\":" + std::to_string(event_bridge.enabled) +
      ",\"event_bridge_active\":" + std::to_string(event_bridge.active) +
      ",\"event_bridge_error\":" + std::to_string(event_bridge.error) +
      ",\"event_bridge_published\":" + std::to_string(event_bridge.published) +
      ",\"comfort_enabled\":" + std::to_string(comfort_cfg.enabled) +
      ",\"comfort_apply_to_native\":" + std::to_string(comfort_cfg.apply_to_native) +
      ",\"comfort_mute_menu_cameras\":" + std::to_string(comfort_cfg.mute_menu_cameras) +
      ",\"camera_mute_mask\":" + std::to_string(trace_stats.camera_mute_mask) +
      ",\"camera_muted\":" + std::to_string(XInputOutputCameraMuted()) +
      ",\"trigger_handedness\":\"" + TriggerHandednessName(static_cast<TriggerHandedness>(trigger_handedness_mode.load(std::memory_order_acquire))) + "\"" +
      ",\"trigger_swap_mask\":" + std::to_string(trigger_swap_mask.load(std::memory_order_acquire)) +
      ",\"bindings_loaded\":" + std::to_string(trigger_bindings_loaded.load(std::memory_order_acquire))
#ifdef ED_VR_HAPTICS_MIRROR
      + ",\"vr_listening\":" + std::to_string(VrOutputGetStats().listening)
      + ",\"vr_error\":" + std::to_string(VrOutputGetStats().error)
      + ",\"vr_polls\":" + std::to_string(VrOutputGetStats().polls)
      + ",\"vr_replies\":" + std::to_string(VrOutputGetStats().replies)
      + ",\"vr_frames\":" + std::to_string(VrOutputGetStats().frames)
      + ",\"vr_enabled\":" + std::to_string(VrOutputGetStats().enabled)
      + ",\"vr_session_focused\":" + std::to_string(VrOutputGetStats().focused)
      + ",\"vr_backend\":" + std::to_string(VrOutputGetStats().backend)
      + ",\"vr_generation\":" + std::to_string(VrOutputGetStats().generation)
      + ",\"vr_helper_running\":" + std::to_string(VrAutoLaunchGetStats().child_running)
      + ",\"vr_helper_error\":" + std::to_string(VrAutoLaunchGetStats().error)
      + ",\"vr_meta_error\":" + std::to_string(MetaOutputGetStats().error)
      + ",\"vr_meta_session\":" + std::to_string(MetaOutputGetStats().session)
#endif
      + "}\n";
    HANDLE file = CreateFileW((log_directory + L"\\restoration-status.json").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file != INVALID_HANDLE_VALUE) { DWORD count = 0; WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr); CloseHandle(file); }
  } catch (...) { /* Diagnostic I/O cannot change forwarding. */ }
}

struct ControllerRoutingLog {
  const std::uint64_t started = GetTickCount64();
  const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_host_version") != nullptr;
  std::string previous;
  std::string selection;
  bool seat_connected = false;
  unsigned seat_outputs = 0, seat_connected_count = 0;
  bool steam_selected = false;
  unsigned steam_errors[FeedbackRoutes::capacity]{}, steam_masks[FeedbackRoutes::capacity]{};
  unsigned outputs = 0, effects = 0;
  const char* phase = "idle";
  std::uint64_t active_since = 0, last_sample = 0, last_event = 0;
};

const char* HidRoutingState(const GameInputCompatStats& compat, const GameInputCompatHidStats& hid) noexcept {
  if (compat.ready) return "ready";
  if (compat.initial_failure) return "handoff-failed";
  if (compat.pending_stop) return "stopping";
  if (compat.waiting_native_zero) return "waiting-for-native-stop";
  if (hid.error == ERROR_ACCESS_DENIED) return "permission-denied";
  if (hid.error == ERROR_DUP_NAME || compat.matches > 1) return "ambiguous-device";
  if (hid.error == ERROR_REVISION_MISMATCH) return "hid-profile-mismatch";
  if (hid.error == ERROR_NOT_FOUND) return "no-matching-hid-endpoint";
  if (hid.error == ERROR_WRITE_FAULT) return "hid-write-failed";
  if (!compat.started) return "unavailable";
  if (!compat.matches) return "no-supported-device-for-hid";
  return hid.started ? "connecting" : "not-started";
}

void SaveControllerRouting(ControllerRoutingLog& log, unsigned slot_mask, bool desktop_focused,
                           bool vr_focused, bool output_ready) noexcept {
  if (log_directory.empty()) return;
  try {
    const bool focused = desktop_focused || vr_focused;
    const auto snapshot = GameInputOutputGetRoutingSnapshot();
    const auto compat = GameInputCompatGetStats();
    const auto hid = GameInputCompatHidGetStats();
#ifndef ED_CROSSOVER_COMPAT
    const auto di_ffb = DInputFfbGetStats();
#endif
    const auto failure = start_error.load();
    const auto initialization_error = gameinput_error.load();
    DWORD selected_motors = 0;
    std::string devices;
    for (const auto& device : snapshot.devices) {
      if (!device.connection) continue;
      if (device.selected) selected_motors = device.motor_mask;
      char details[160];
      std::snprintf(details, sizeof(details), " pad={connection=%u vid:pid=%04x:%04x slot=%d motor_mask=%lu ffb_motors=%u selected=%u}",
                    device.connection, static_cast<unsigned>(device.vendor), static_cast<unsigned>(device.product),
                    device.xinput_slot, static_cast<unsigned long>(device.motor_mask), device.ffb_motors,
                    (device.selected || device.ffb_selected) ? 1u : 0u);
      devices += details;
    }
    const char* route = "xinput-two-motor";
    const char* reason = "no-selected-gameinput-device";
    if (routing::enabled.load()) {
      route = "multi";
      reason = routing::paused ? "paused" : routing::context == 0 ? "ship" :
               routing::context == 1 ? "srv" : routing::context == 2 ? "on-foot" : "unknown-context";
    } else if (log.steam_selected) {
      const unsigned mask = snapshot.linux_output ? snapshot.linux_motors : log.steam_masks[0];
      const unsigned error = snapshot.linux_output ? snapshot.linux_backend_error : log.steam_errors[0];
      route = mask ? "steam-hid" : "inactive";
      reason = mask ? "saved-controller-present" : error == 4 ? "steam-write-failed" : "steam-unavailable";
      devices += " steam_motor_mask=" + std::to_string(mask) + " steam_error=" + std::to_string(error);
    } else if (snapshot.linux_output && snapshot.linux_motors) {
      route = snapshot.linux_direct_hid ? "linux-hid-four-motor" :
          snapshot.linux_motors == 15 ? "linux-sdl-four-motor" : "linux-sdl-two-motor";
      reason = "saved-controller-present";
    } else if (snapshot.ffb_primary && snapshot.ffb_active) {
      route = "gameinput-ffb";
      reason = snapshot.ffb_vid_pid_fallback ? "saved-ffb-vid-pid-fallback" : "saved-ffb-device-ready";
#ifndef ED_CROSSOVER_COMPAT
    } else if (const auto* stick_route = FlightStickRoute()) {
      route = stick_route;
      reason = "saved-controller-present";
    } else if (di_ffb.primary && di_ffb.active) {
      route = "dinput-ffb";
      reason = "saved-ffb-device-ready";
#endif
    } else if ((selected_motors & 15u) == 15u) {
      route = compat.ready ? "hid-four-motor" : "gameinput-four-motor";
      reason = compat.ready ? "verified-hid-endpoint" :
          snapshot.steam_virtual_fallback ? "saved-controller-steam-virtual" :
          snapshot.vid_pid_fallback ? "saved-controller-vid-pid-fallback" : "gameinput-reports-four-motors";
    } else if (selected_motors & 3u) {
      route = (selected_motors & 12u) ? "gameinput-three-motor" : "gameinput-two-motor";
      reason = snapshot.steam_virtual_fallback ? "saved-controller-steam-virtual" :
          snapshot.vid_pid_fallback ? "saved-controller-vid-pid-fallback" : "gameinput-missing-trigger-capability";
    } else if (snapshot.overflowed || snapshot.matches > 1 || snapshot.ffb_matches > 1) reason = "ambiguous-gameinput-device";
    else if (snapshot.explicit_choice) {
      route = "inactive";
      reason = snapshot.linux_error ? "saved-controller-companion-launch-failed" :
          snapshot.linux_backend_error == 2 ? "saved-controller-sdl-unavailable" :
          snapshot.linux_backend_error == 1 ? "saved-controller-sdl-output-rejected" : "saved-controller-unavailable";
    }
    else if (std::strcmp(controller_output_mode, "xinput") == 0) reason = "configured-xinput";
    else if (!snapshot.initialized) reason = "gameinput-unavailable";
#ifdef ED_CROSSOVER_COMPAT
    const auto mac = MacOutputGetStats();
    if (mac.active) { route = "macos-four-motor"; reason = "native-companion-ready"; }
    else if (mac.blocks_fallback) { route = "inactive"; reason = "native-companion-handoff"; }
#endif
    if (snapshot.explicit_choice && std::strcmp(route, "xinput-two-motor") == 0) route = "inactive";
    if (stopped.load() || failure) { route = "inactive"; reason = failure ? "runtime-error" : "session-ended"; }
    else if (!focused) { route = "inactive"; reason = "game-not-focused"; }
    else if (!output_ready) { route = "inactive"; reason = "game-output-unavailable"; }
    else if (!(slot_mask & 1u) && std::strcmp(route, "xinput-two-motor") == 0) {
      route = "inactive"; reason = "no-connected-primary-xinput-slot";
    }

    const char* ffb_route = "none";
    unsigned ffb_effects = 0;
    DWORD ffb_error = ERROR_SUCCESS;
    if (snapshot.ffb_configured) {
      ffb_route = snapshot.ffb_active ? "gameinput-ffb" : "inactive";
      ffb_effects = snapshot.ffb_effects;
      ffb_error = snapshot.ffb_error;
#ifndef ED_CROSSOVER_COMPAT
    } else if (di_ffb.configured) {
      ffb_route = di_ffb.active ? "dinput-ffb" : "inactive";
      ffb_effects = di_ffb.effects;
      ffb_error = di_ffb.error;
#endif
    }

    std::string entry = std::string("stage=") + startup_stage + " wine=" + std::to_string(log.wine) + " mode=" + controller_output_mode +
      " route=" + route + " reason=" + reason + " ffb_route=" + ffb_route + " ffb_effects=" + std::to_string(ffb_effects) +
      " ffb_error=" + std::to_string(ffb_error) + " desktop_focused=" + std::to_string(desktop_focused) +
      " vr_focused=" + std::to_string(vr_focused) + " xinput_slot_mask=" + std::to_string(slot_mask) +
      " runtime_error=" + std::to_string(failure) + " gameinput_attempted=" + std::to_string(gameinput_attempted) +
      " gameinput_error=" + std::to_string(initialization_error) + " gameinput_matches=" + std::to_string(snapshot.matches) +
      " linux_companion_error=" + std::to_string(snapshot.linux_error) +
      " hid=" + HidRoutingState(compat, hid) + " compat_error=" + std::to_string(compat.error) +
      " compat_matches=" + std::to_string(compat.matches) + " compat_slot=" + std::to_string(compat.slot) +
      " steam_alias=" + std::to_string(compat.steam_virtual_alias) + " native_motor_mask=" + std::to_string(compat.native_motors) +
      " handoff_error=" + std::to_string(compat.initial_failure_reason) + " hid_error=" + std::to_string(hid.error) +
      " hid_physical_product=" + std::to_string(hid.physical_product) +
      " hid_write_error=" + std::to_string(hid.last_write_error) + devices;
    entry += log.selection;
    if (routing::seat_enabled) {
      entry += " seat_connected=" + std::to_string(log.seat_connected) + " seat_context=" + std::to_string(routing::context);
      if (log.seat_outputs > 1)
        entry += " seat_outputs=" + std::to_string(log.seat_outputs) +
                 " seat_connected_count=" + std::to_string(log.seat_connected_count);
    }
#ifndef ED_CROSSOVER_COMPAT
    entry += FlightStickDiagnostics();
    if (routing::enabled.load()) {
      entry += " routes=" + std::to_string(routing::plan.count);
      for (unsigned i = 0; i < routing::plan.count; ++i) {
        const auto& row = routing::plan.rows[i];
        const auto* model = FlightStickForId(row.id);
        const char* kind = SteamMotorMask(row.id) ? row.id : model ? model->id : IsLinuxControllerId(row.id) ? "linux-pad" : IsGameInputRumbleId(row.id) ? "gamepad" :
                           IsDirectInputFfbId(row.id) ? "directinput-ffb" : "gameinput-ffb";
        entry += " output={row=" + std::to_string(i+1) + " type=" + kind;
        if (IsLinuxControllerId(row.id)) {
          const auto status = LinuxRouteStatus(i);
          entry += " motor_mask=" + std::to_string(status.motors) + " error=" + std::to_string(status.error) +
                   " direct_hid=" + std::to_string(status.direct_hid) + " timed_out=" + std::to_string(status.timed_out);
        } else if (SteamMotorMask(row.id))
          entry += " motor_mask=" + std::to_string(log.steam_masks[i]) + " error=" + std::to_string(log.steam_errors[i]);
        else if (IsGameInputRumbleId(row.id)) entry += " connected=" + std::to_string(GameInputRouteConnected(i));
        else if (IsGameInputFfbId(row.id))
          entry += " active=" + std::to_string(snapshot.ffb_active) + " error=" + std::to_string(snapshot.ffb_error);
        else if (IsDirectInputFfbId(row.id))
          entry += " active=" + std::to_string(di_ffb.active) + " error=" + std::to_string(di_ffb.error);
        entry += " gains=";
        for (unsigned k = 0; k < 8; ++k) entry += (k ? "," : "") + std::to_string(row.gain[k]);
        entry += "}";
      }
    }
#endif
    if (entry == log.previous) return;
    const auto text = "ms=" + std::to_string(GetTickCount64() - log.started) + " " + entry + "\n";
    if (AppendDeviceLog(log_directory + L"\\controller-routing.log",
                        "EDUP-NHOE controller routing build=" EDUP_BUILD_IDENTITY "\n", text))
      log.previous = std::move(entry);
  } catch (...) {}
}

#ifndef ED_CROSSOVER_COMPAT
struct LiveMeter {
  HANDLE file=INVALID_HANDLE_VALUE;
  seat::LiveLevels levels{};
  ~LiveMeter() { if (file!=INVALID_HANDLE_VALUE) CloseHandle(file); }
  void Open(const std::wstring& path) {
    const auto create=[&] {
      return CreateFileW(path.c_str(),GENERIC_WRITE|DELETE,FILE_SHARE_READ|FILE_SHARE_DELETE,
          nullptr,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    };
    file=create();
    if (file!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_FILE_EXISTS) return;
    HANDLE stale=CreateFileW(path.c_str(),GENERIC_READ|DELETE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (stale==INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION info{};
    seat::LiveLevels previous{};
    DWORD bytes=0;
    FILE_DISPOSITION_INFO remove{TRUE};
    const bool cleared=GetFileInformationByHandle(stale,&info) && info.nNumberOfLinks==1 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) &&
        !info.nFileSizeHigh && info.nFileSizeLow==sizeof(previous) &&
        ReadFile(stale,&previous,sizeof(previous),&bytes,nullptr) && bytes==sizeof(previous) && previous.Valid() && SetFileInformationByHandle(stale,FileDispositionInfo,&remove,sizeof(remove));
    CloseHandle(stale);
    if (cleared) file=create();
  }
  void Publish(std::uint32_t tag) {
    if (file==INVALID_HANDLE_VALUE) return;
    levels.config=tag;
    levels.commit=++levels.serial;
    DWORD bytes{};
    SetFilePointer(file,0,nullptr,FILE_BEGIN);
    WriteFile(file,&levels,sizeof(levels),&bytes,nullptr);
    levels.outputs={};
  }
};
struct SeatRoute {
  seat::Output output;
  seat::EffectWindow window;
  std::uint64_t retry = 0;
  unsigned attempts = 0;
  bool running = false, connected = false;
};
void LogFeedback(ControllerRoutingLog& log, const std::vector<seat::Profile>& profiles, const std::deque<SeatRoute>& seats, bool seat_ready, std::uint64_t now) noexcept try {
  const auto& trace = routing::trace;
  const auto& e = routing::seat_effects;
  float seat_level = 0;
  for (unsigned i=0;i<profiles.size();++i) if (seats[i].connected && seat_ready) {
    seat_level = std::max(seat_level,profiles[i].Peak(e,routing::paused ? -1 : routing::context.load()));
  }
  const auto peak = [](HapticFrame f) { return std::max({f.low,f.high,f.left,f.right}); };
  const auto mix = XInputOutputLastMix();
  unsigned outputs = (HapticNonzero(mix) ? 1u : 0u) | (seat_level > 0 ? 2u : 0u);
  for (const auto& stick:trace.sticks) if (stick.base || stick.grip) outputs|=4;
  unsigned effects=0;
  for (float v:{e.engine_only,e.boost,e.travel,e.weapons,e.impacts,e.shields,e.equipment,e.srv,e.turret,e.landing,e.hit})
    effects=effects*2+(v>0);
  const bool new_event=trace.time!=log.last_event && now-log.last_sample>=40;
  if (!new_event && outputs==log.outputs && effects==log.effects && trace.phase==log.phase &&
      (!outputs || now-log.last_sample<250)) return;
  log.last_event=trace.time;
  log.effects=effects;
  log.phase=trace.phase;
  if (!log.outputs) log.active_since = now;
  const auto duration = now-log.active_since;
  const auto value = [](float x) { return std::to_string(std::lround(x*1000)); };
  std::string line = "ms=" + std::to_string(now-log.started) + " feedback=" +
      (!outputs ? (log.outputs ? "stop" : "quiet") : !log.outputs ? "start" : duration >= 5000 ? "sustained" : "active") +
      " duration_ms=" + std::to_string(duration) + " context=" + std::to_string(routing::context.load()) +
      " phase=" + trace.phase + " event_ms=" + std::to_string(trace.time>=log.started ? trace.time-log.started : 0) +
      " last_wwise_id=" + std::to_string(trace.event) +
      " age_ms=" + (trace.time && now >= trace.time ? std::to_string(now-trace.time) : "unknown") +
      " remaining_ms=" + std::to_string(trace.expires > now ? trace.expires-now : 0) +
      " expired_holds=" + std::to_string(trace.expired_holds) +
      " levels_per_1000 mix=" + value(peak(mix)) + " seat=" + value(seat_level) +
      " engine=" + value(e.engine) + " boost=" + value(e.boost) + " travel=" + value(trace.travel) +
      " dynamics=" + value(trace.dynamics) + " impacts=" + value(e.impacts) + " shields=" + value(e.shields) +
      " weapons=" + value(e.weapons) + " equipment=" + value(e.equipment) +
      " srv=" + value(e.srv) + " turret=" + value(e.turret) +
      " landing=" + value(e.landing) + " hit=" + value(e.hit);
  if (routing::enabled.load()) {
    line += " movement="+value(peak(routing::categories[0]))+" recoil="+value(peak(routing::categories[1]))+
            " impact="+value(peak(routing::categories[2]))+" other="+value(peak(routing::categories[3]));
  }
  for (unsigned i=0; i<routing::plan.count; ++i)
    line += " route" + std::to_string(i+1) + "=" + value(peak(routing::For(routing::plan.rows[i].id)));
  line += " mix_channels=" + value(mix.low)+","+value(mix.high)+","+value(mix.left)+","+value(mix.right);
  if (!outputs) line += routing::paused ? " stop_reason=paused" : XInputOutputCameraMuted() ?
      " stop_reason=camera" : !seat_ready && !XInputOutputGetStats().ready ?
      " stop_reason=not-ready" : " stop_reason=quiet";
  for (unsigned i=0;i<std::size(trace.sticks);++i) {
    const auto& s=trace.sticks[i];
    if (!s.sent && !HapticNonzero(s.source)) continue;
    line += " stick="+std::string(kFlightStickModels[i].id)+" input="+value(peak(s.source))+
            " base_byte="+std::to_string(s.base)+" grip_byte="+std::to_string(s.grip)+
            (s.sent ? " sent=1" : log.wine && IsLinuxControllerId(routing::plan.rows[0].id) ? " relay=requested" : " sent=0");
  }
  for (unsigned i=0;i<seats.size();++i) {
    const auto& p=profiles[i];
    line += " seat"+std::to_string(i+1)+(seats[i].connected ? "=online" : "=offline");
    std::uint32_t mask=0;
    std::array<unsigned,seat::voices> active_channels{};
    const float level=p.Peak(e,seats[i].connected && seat_ready && !routing::paused ? routing::context.load() : -1,&mask,&active_channels);
    line += " endpoint="+std::to_string(seat::LiveLevels::Tag(p.id))+" peak="+value(level);
    if (seat::IsAudio(p.model)) {
      line+=" layout="+p.layout+" hz=";
      constexpr const char* names[]{"engine","weapons","equipment","hull","srv","turret","landing","hit","boost","travel","shields"};
      for (int v=0;v<seat::voices;++v) if (mask&(1u<<v)) {
        for (unsigned c=0;c<p.zones.size();++c) {
          if (!(active_channels[v]&(1u<<c))) continue;
          const auto& channel=p.Channel(c);
          if (p.split()) line+="ch"+std::to_string(c+1)+"/";
          line+=std::string(names[v])+":"+std::to_string(channel.Frequency(v));
          if (v==9 && channel.sweep) line+="->"+std::to_string(channel.sweep);
          line+=",";
          if (!p.split()) break;
        }
      }
    }
  }
  AppendDeviceLog(log_directory + L"\\feedback-timing.log",
                  "EDUP-NHOE feedback timing build=" EDUP_BUILD_IDENTITY "\n", line + "\n");
  log.outputs = outputs;
  log.last_sample = now;
} catch (...) {}
#endif

DWORD WINAPI Run(void*) noexcept {
  DWORD result = ERROR_SUCCESS;
  std::wstring onfoot_marker;
  CaptureRequest capture_claim;
  ControllerRoutingLog controller_log;
#ifndef ED_CROSSOVER_COMPAT
  std::deque<SeatRoute> seats;
  std::array<SteamControllerOutput,FeedbackRoutes::capacity> steam;
#endif
  try {
    std::array<wchar_t, 32768> temporary{};
    const DWORD count = GetTempPathW(static_cast<DWORD>(temporary.size()), temporary.data());
    if (!count || count >= temporary.size()) throw DWORD(ERROR_BAD_PATHNAME);
    const auto parent = std::wstring(temporary.data(), count) + L"EDRumbleRestoration";
    if (!CreateDirectoryW(parent.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) throw GetLastError();
    SYSTEMTIME local{};
    GetLocalTime(&local);
    const DWORD pid = GetCurrentProcessId();
    std::wstring session;
    std::wstring candidate_directory;
    for (unsigned attempt = 1; attempt <= 99; ++attempt) {
      session = FormatDiagnosticSessionName(pid, local, attempt == 1 ? 0u : attempt);
      candidate_directory = parent + L"\\" + session;
      if (CreateDirectoryW(candidate_directory.c_str(), nullptr)) break;
      const DWORD create_error = GetLastError();
      if (create_error != ERROR_ALREADY_EXISTS || attempt == 99) throw create_error;
    }
    log_directory = candidate_directory;
    PruneDiagnosticSessions(parent, session);
#ifndef ED_CROSSOVER_COMPAT
    try {
      if (DetailedDeviceLogging(parent))
        AppendDeviceLog(log_directory + L"\\controller-routing.log",
                        "EDUP-NHOE controller routing build=" EDUP_BUILD_IDENTITY "\n",
                        "stage=startup" + ControllerHidDiagnostics() + "\n");
    } catch (...) {}
#endif
    const auto executable = Path(nullptr);
    const std::string exe_sha256 = Hash(executable);
    const bool known_hash = exe_sha256 == kGameSha256;
    exact_hash_match.store(known_hash, std::memory_order_release);
    const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    GameTargets targets{};
    const bool resolved = ResolveLiveGameTargets(image, targets);
    resolved_target_mask.store(targets.target_mask, std::memory_order_release);
    resolution_stage = targets.failure_stage ? targets.failure_stage : "unknown";
    if (!resolved || !targets.core_ready) {
      resolution_mode = "failed";
      throw DWORD(ERROR_REVISION_MISMATCH);
    }
    resolution_mode = known_hash ? "exact-hash" : "signature-scan";
    const std::size_t size = targets.image_size;
    profile_match.store(true, std::memory_order_release);
#ifdef ED_CROSSOVER_COMPAT
    if (IsArmCrossOver()) MH_EnableMainImageFallback();
#endif
    const auto directory = executable.substr(0, executable.find_last_of(L"\\/"));
    const auto nhoe_config = directory + L"\\nhoe.ini";
    ConfigFileStamp config_stamp{};
    HapticsConfig config{};
    // Retry brief startup share/mid-save conflicts so a concurrent edit or scanner
    // lock at launch never latches sections to missing-file defaults.
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
      const auto status = LoadHapticsConfigFile(nhoe_config, config_stamp, config, true);
      if (status != ConfigLoadStatus::TransientFailure) break;
      Sleep(20);
    }
    ApplyNativeConfig(config);
    BindingsTriggerWatcher bindings_watcher;
    bindings_watcher.Configure(directory);
    const auto sync_trigger_routing = [&](TriggerHandedness mode, bool force_resolve) noexcept -> bool {
      const bool changed = bindings_watcher.Refresh(mode, force_resolve);
      const auto next_routing = bindings_watcher.Routing();
      SetOnFootTriggerRouting(next_routing);
      trigger_handedness_mode.store(static_cast<std::uint8_t>(mode), std::memory_order_release);
      trigger_swap_mask.store(next_routing.ToMask(), std::memory_order_release);
      trigger_bindings_loaded.store(bindings_watcher.BindingsLoaded(), std::memory_order_release);
      return changed;
    };
    sync_trigger_routing(config.trigger_handedness, true);
    const std::string controller_id(config.controller_device.data());
    const std::string saved_mirror(config.ffb_mirror_device.data());
    std::string_view ffb_mirror_id(saved_mirror);
#ifdef ED_CROSSOVER_COMPAT
    constexpr bool multi = false;
#else
    routing::Configure(config.routes);
    const auto read_ini_percent = [&](const std::wstring& section, const wchar_t* key, int fallback) -> int {
      wchar_t buffer[32]{};
      const DWORD n = GetPrivateProfileStringW(section.c_str(), key, L"", buffer, static_cast<DWORD>(std::size(buffer)),
                                               nhoe_config.c_str());
      if (!n) return fallback;
      wchar_t* end = nullptr;
      const long parsed = std::wcstol(buffer, &end, 10);
      while (end && (*end == L' ' || *end == L'\t')) ++end;
      if (end == buffer || (*end && *end != L';' && *end != L'#')) return fallback;
      return parsed < 0 ? 0 : parsed > 100 ? 100 : static_cast<int>(parsed);
    };
    const auto load_levels = [&](edtrace::MotorLevels& levels, const std::wstring& section, int count) {
      constexpr const wchar_t* categories[]{L"ShipMotor", L"SrvMotor", L"OnFootMotor"};
      for (int mode=0; mode<3; ++mode) for (int m=0; m<count; ++m) {
        const auto key = categories[mode] + std::to_wstring(m+1);
        auto& level = levels.activity[mode][m];
        level = read_ini_percent(section, key.c_str(), 100);
        if (level != 100) routing::track_motors.store(true, std::memory_order_relaxed);
      }
    };
    auto profiles = seat::ParseOutputs(config.seat_profile);
    seats.resize(profiles.size());
    controller_log.seat_outputs = static_cast<unsigned>(profiles.size());
    routing::seat_enabled = !profiles.empty();
    const bool multi = routing::enabled.load();
    LiveMeter meter;
    meter.Open(directory+L"\\nhoe.live");
    const auto pulse_path = directory + L"\\nhoe.motor-pulse";
    const auto reload_outputs = [&](bool seats_active) {
      for (unsigned i=0;i<routing::plan.count;++i) {
        auto& row=routing::plan.rows[i];
        const int match=config.routes.Find(row.id);
        if (match>=0) {
          std::copy_n(config.routes.rows[match].gain,8,row.gain);
          row.effects=config.routes.rows[match].effects;
          row.motors=config.routes.rows[match].motors;
          row.master=config.routes.rows[match].master;
          row.owns_levels=config.routes.rows[match].owns_levels;
        }
      }
      if (!seats_active) return;
      const auto updated=seat::ParseOutputs(config.seat_profile);
      for (size_t i=0;i<profiles.size();++i) {
        auto& p=profiles[i];
        auto& route=seats[i];
        const auto next=std::find_if(updated.begin(),updated.end(),[&](const auto& item){return p.SameRouting(item);});
        if (next!=updated.end() && p.Encode()!=next->Encode()) {
          p=*next;
          if (route.running) {
            if (p.Linux()) TuneLinuxSeat(static_cast<unsigned>(i),p.Encode());
            else route.output.Tune(p);
          }
        }
        if (!route.running && !p.muted && !p.Linux()) {
          try { route.output.Start(p,Hash); route.running=true; }
          catch (const std::system_error&) { continue; }
        }
      }
    };
    const auto* flight_stick = FlightStickForId(controller_id);
    if (flight_stick) controller_log.selection = std::string(" selected=") + flight_stick->id;
    else if (controller_id == "invalid") controller_log.selection = " selected=invalid";
    std::string_view multi_di;
    controller_log.steam_selected = SteamMotorMask(controller_id) != 0;
    if (controller_log.steam_selected) controller_log.selection = " selected=" + std::string(controller_id);
    bool multi_pads = false;
    bool single_gi_connected = false, single_di_connected = false;
    if (multi) {
      ffb_mirror_id = {};
      for (unsigned i = 0; i < routing::plan.count; ++i) {
        const std::string_view id(routing::plan.rows[i].id);
        if (IsGameInputFfbId(id)) ffb_mirror_id = id;
        if (IsDirectInputFfbId(id)) multi_di = id;
        if (const auto* stick = FlightStickForId(id); stick && !IsLinuxControllerId(id)) flight_stick = stick;
      }
    }
    const auto reload_motor_tuning = [&]() {
#ifdef ED_VR_HAPTICS_MIRROR
      routing::vr_enabled = read_ini_percent(L"VR",L"EnableHaptics",1)!=0;
      wchar_t encoded[512]{};
      const auto n=GetPrivateProfileStringW(L"VR",L"HandMix",L"",encoded,std::size(encoded),nhoe_config.c_str());
      MotorBanks<4> hands{};
      const bool custom=routing::vr_enabled && n && n<std::size(encoded)-1 && ParseMix(std::string(encoded,encoded+n),hands);
      routing::vr_mix=custom ? hands : MotorBanks<4>{};
      routing::vr_filtered=false;
      for (const auto& bank:routing::vr_mix)
        routing::vr_filtered |= bank[0].filtered() || bank[1].filtered();
      routing::vr_custom=custom;
      routing::SetVrActivity(read_ini_percent(L"VR",L"Ship",100),read_ini_percent(L"VR",L"Srv",100),
                             read_ini_percent(L"VR",L"OnFoot",100));
#endif
      routing::track_motors.store(routing::vr_custom || !routing::VrActivityDefault(), std::memory_order_relaxed);
      if (!multi && (controller_id == "auto" || SteamMotorMask(controller_id) || IsGameInputRumbleId(controller_id) || IsLinuxControllerId(controller_id))) {
        const auto section = L"Gamepad." + std::wstring(controller_id.begin(), controller_id.end());
        MotorLevels levels;
        load_levels(levels, section, 4);
        const float strength = read_ini_percent(section, L"Strength", 100) * .01f;
        XInputOutputSetPadTuning(levels,strength*(read_ini_percent(section,L"MainMotors",100)*.01f),
                                       strength*(read_ini_percent(section,L"TriggerMotors",100)*.01f));
      } else XInputOutputSetPadTuning({},1,1);
      if (multi) {
        for (unsigned i = 0; i < routing::plan.count; ++i) {
          const std::string_view id(routing::plan.rows[i].id);
          if (routing::plan.rows[i].owns_levels) {
            routing::route_levels[i]={};
            continue;
          }
          if (const auto* stick = FlightStickForId(id); stick && IsLinuxControllerId(id)) {
            const std::string_view section(stick->section);
            load_levels(routing::route_levels[i], std::wstring(section.begin(), section.end()), stick->single() ? 1 : 2);
          } else if (SteamMotorMask(id) || IsGameInputRumbleId(id) || IsLinuxControllerId(id))
            load_levels(routing::route_levels[i], L"Gamepad." + std::wstring(id.begin(), id.end()), 4);
        }
      }
      for (unsigned i = 0; i < std::size(kFlightStickModels); ++i) {
        const auto& model = kFlightStickModels[i];
        const int route = routing::plan.Find(model.id);
        if (multi && route>=0 && routing::plan.rows[route].owns_levels) routing::stick_levels[i]={};
        else if (multi ? route>=0 :
            flight_stick == &model || (flight_stick == &kWinwingAll && model.winwing())) {
          std::string_view section(model.section);
          load_levels(routing::stick_levels[i], std::wstring(section.begin(), section.end()), model.single() ? 1 : 2);
        }
      }
    };
    reload_motor_tuning();
#endif
    const bool explicit_controller = controller_id != "auto";
    const bool linux_multi = multi && IsLinuxControllerId(config.routes.rows[0].id);
    const bool gameinput_controller = (multi && !linux_multi) || IsGameInputRumbleId(controller_id) || IsGameInputFfbId(controller_id);
    const bool gameinput_ffb_mirror = !IsGameInputFfbId(controller_id) && IsGameInputFfbId(ffb_mirror_id);
    GameInputOutputConfigure(controller_id, directory);
    std::array<wchar_t,16> output_mode{};
    for (std::size_t i = 0; i + 1 < output_mode.size() && config.controller_output[i]; ++i) {
      output_mode[i] = static_cast<wchar_t>(static_cast<unsigned char>(config.controller_output[i]));
    }
#ifdef ED_CROSSOVER_COMPAT
    const auto preference = ParseMacOutputPreference(output_mode.data());
    const bool allow_auto_rumble = preference.gameinput;
    const bool use_gameinput = (explicit_controller ? gameinput_controller : preference.gameinput) || gameinput_ffb_mirror;
    controller_output_mode = preference.name;
#else
    const bool allow_auto_rumble = _wcsicmp(output_mode.data(), L"xinput") != 0;
    const bool use_gameinput = (explicit_controller ? gameinput_controller : allow_auto_rumble) || gameinput_ffb_mirror;
    controller_output_mode = allow_auto_rumble ? "auto" : "xinput";
#endif
    GameInputOutputConfigureFfb(ffb_mirror_id, config.ffb, allow_auto_rumble);
#ifndef ED_CROSSOVER_COMPAT
    const bool dinput_ffb_primary = IsDirectInputFfbId(controller_id);
    const bool dinput_ffb_mirror = !multi_di.empty() || (!dinput_ffb_primary && IsDirectInputFfbId(ffb_mirror_id));
    const bool use_dinput_ffb = dinput_ffb_primary || dinput_ffb_mirror;
    if (use_dinput_ffb) {
      std::uint16_t gi_conflict_vid = 0, gi_conflict_pid = 0;
      const std::string_view active_gi_ffb = IsGameInputFfbId(controller_id) ? controller_id
          : (gameinput_ffb_mirror ? ffb_mirror_id : std::string_view{});
      if (!active_gi_ffb.empty()) {
        ExtractControllerVidPid(active_gi_ffb, gi_conflict_vid, gi_conflict_pid);
      }
      DInputFfbConfigure(dinput_ffb_primary ? controller_id : multi ? multi_di : ffb_mirror_id, dinput_ffb_primary,
                         config.ffb, gi_conflict_vid, gi_conflict_pid);
    }
#endif
    if (explicit_controller) controller_output_mode = multi ? "multi" : "saved";
    if (!use_gameinput) gameinput_error.store(ERROR_NOT_SUPPORTED);
    startup_stage = "xinput_backend";
    std::array<wchar_t, 32768> system{};
    const UINT n = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    if (!n || n >= system.size()) throw DWORD(ERROR_BAD_PATHNAME);
    std::wstring xinput_dll_w;
    if (targets.xinput_dll_name[0]) {
      for (std::size_t i = 0; i < targets.xinput_dll_name.size() && targets.xinput_dll_name[i]; ++i) {
        xinput_dll_w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(targets.xinput_dll_name[i])));
      }
    } else {
      xinput_dll_w = L"xinput9_1_0.dll";
    }
    const auto library_path = std::wstring(system.data(), n) + L"\\" + xinput_dll_w;
    const HMODULE library = LoadLibraryExW(library_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    if (!library) throw GetLastError();
    const auto named = GetModuleHandleW(xinput_dll_w.c_str());
    const auto set = Symbol<MotorBackend>(library, "XInputSetState");
    const auto capabilities = Symbol<GetCapabilitiesFn>(library, "XInputGetCapabilities");
    if (!set || !capabilities) throw DWORD(ERROR_INVALID_FUNCTION);
    startup_stage = "output_hook";
#ifdef ED_CROSSOVER_COMPAT
    // The proxy's loader-resolved import and the explicit system export
    // independently identify the two XInput bindings we can safely use.
    if (named != library) throw DWORD(ERROR_INVALID_FUNCTION);
    result = XInputOutputStart(__imp_XInputSetState, image, size, true, set,
                               &targets.motor_returns, targets.motor_import_slot_rva,
                               targets.sink.motor_wwise_slot_rva);
#else
    MotorBackend imported = nullptr;
    if (!named || !Read(image + targets.motor_import_slot_rva, imported)) throw DWORD(ERROR_INVALID_FUNCTION);
    const bool proxy = imported != set || Symbol<MotorBackend>(named, "XInputSetState") != set;
    if (proxy) {
      const auto route = ProxyRouting(directory + L"\\" + xinput_dll_w, named, library, imported, controller_log.selection);
      if (!route) throw DWORD(ERROR_INVALID_FUNCTION);
      output_routing.store(route);
    }
    result = XInputOutputStart(imported, image, size, true, proxy ? set : nullptr, &targets.motor_returns,
                               targets.motor_import_slot_rva, targets.sink.motor_wwise_slot_rva);
#endif
    if (result) throw result;
    startup_stage = "headroom";
    result = MotorHeadroomStart(image, size, true, &targets.sink);
    if (result) throw result;
    const bool frame_slot_headroom = MotorHeadroomGetStats().frame_slot;
#ifdef ED_CROSSOVER_COMPAT
    if (frame_slot_headroom) XInputOutputRequireScopedWwiseFrames();
#endif
    startup_stage = "optional_hooks";
    // Negotiate before native sink allocation; existing two-float contexts
    // are diagnosed, never resized in place. Optional failure preserves the
    // verified two-motor restoration instead of disabling that baseline.
    trigger_hook_error.store(frame_slot_headroom ? ERROR_NOT_SUPPORTED :
                             AuthoredTriggersStart(image, size, true, &targets.sink,
                                                   targets.motion_source_ready ? targets.motion_source_execute_rva : 0,
                                                   targets.motion_source_ready ? &targets.source_identity : nullptr));
    onfoot_marker = directory + L"\\ed-onfoot-trace.enable";
#ifdef ED_VR_HAPTICS_MIRROR
    VrOutputStart(GetPrivateProfileIntW(L"VR",L"Enabled",1,(directory+L"\\ed-vr-haptics.ini").c_str())==1);
    if (VrOutputGetStats().enabled) GameInputOutputSetVrFocusQuery(&VrSessionFocused);
#endif
    const bool feedback_requested = config.AnyOnFootEngineEnabled() || routing::seat_enabled || routing::HasOverrides();
    const bool ship_requested = config.ship_combat_enabled;
    const bool sco_requested = config.sco_enabled;
    const bool supplemental_requested = config.AnySupplementalEnabled();
    bool telemetry_requested = config.telemetry_publish_events;
    bool wwise_sources_active = false;
    unsigned event_bridge_retry_ticks = 0;
    capture_claim = ClaimCaptureRequest(onfoot_marker.c_str());
    bool feedback_allowed = feedback_requested;
    bool ship_allowed = ship_requested || routing::HasOverrides();
    bool sco_allowed = sco_requested || routing::HasOverrides();
    const char* active_sha_cstr = exe_sha256.empty() ? nullptr : exe_sha256.c_str();
    const bool wwise_sources_requested = config_stamp.exists || multi || routing::track_motors.load(std::memory_order_relaxed) || routing::seat_enabled || supplemental_requested || telemetry_requested;
    // Start event sources/recorder BEFORE StartAuthoredTriggerTrace so
    // onfoot_event_trace is always the single owner of Wwise SetState
    // and authored_trigger_trace attaches via OnFootEventTraceSetStateObserver.
    if (wwise_sources_requested && targets.wwise_events_ready) {
      StartOnFootFeedback(config.onfoot_strength, ship_requested, config.ship_combat_strength,
                          feedback_requested, &PostAuthoredShipMotion, &CancelAuthoredShipMotion,
                          sco_requested, config.sco_strength);
      ApplyHapticsConfig(config);
      SetOnFootTriggerRouting(bindings_watcher.Routing());
    } else if (telemetry_requested && !targets.wwise_events_ready) {
      EventBridgeSetError(ERROR_REVISION_MISMATCH);
      telemetry_requested = false;
    }
    if (targets.wwise_events_ready) {
      XInputOutputSetCameraMuteQuery(&OnFootEventTraceCameraMuteMask);
      OnFootEventTraceSetCameraMuteEnabled(config.comfort.mute_menu_cameras);
    }
    const auto consumer = (wwise_sources_requested && targets.wwise_events_ready) ? &QueueOnFootInput : nullptr;
    const auto ship_begin = consumer ? &BeginShipWeaponInput : nullptr;
    const DWORD source_result = !targets.wwise_events_ready
        ? ((wwise_sources_requested || capture_claim) ? DWORD(ERROR_REVISION_MISMATCH) : DWORD(ERROR_SUCCESS))
        : (consumer ? StartOnFootEventSources(image, size, true, consumer, ship_begin,
                                              &targets.wwise_events, active_sha_cstr)
                    : StartOnFootEventTrace(image, size, true, static_cast<bool>(capture_claim),
                                            log_directory.c_str(), &targets.wwise_events, active_sha_cstr));
    const DWORD recording_result = !source_result && consumer && capture_claim ?
        StartOnFootEventRecording(log_directory.c_str()) : source_result;
    onfoot_trace_error.store(recording_result);
    wwise_sources_active = wwise_sources_requested && targets.wwise_events_ready && !source_result;
#ifndef ED_CROSSOVER_COMPAT
    reload_outputs(wwise_sources_active);
#endif
    if (wwise_sources_active && telemetry_requested) {
      EventBridgeStart();
      SetOnFootTelemetrySink(&EventBridgePublish);
    } else if (source_result && wwise_sources_requested && targets.wwise_events_ready) {
      SetOnFootTelemetrySink(nullptr);
      EventBridgeStop();
      if (telemetry_requested) EventBridgeSetError(source_result);
      ResetOnFootFeedback();
      telemetry_requested = false;
    }
    // Diagnostic source/audio reads are opt-in, separate from authored motor
    // routing. Each native writer also enforces its own monotonic deadline.
    bool onfoot_capture_active = capture_claim && targets.wwise_events_ready && !recording_result;
    bool trigger_capture_active = false;
    if (capture_claim) {
      const DWORD trig_err = StartAuthoredTriggerTrace(image, size, true, log_directory.c_str(),
                                                       &targets, active_sha_cstr);
      trigger_trace_error.store(trig_err);
      trigger_capture_active = !trig_err;
    }
    if (use_gameinput) {
      startup_stage = "gameinput";
      const auto gameinput_path = directory + L"\\GameInputRedist.dll";
      const auto helper_path = directory + L"\\GameInputRawInputProxy.exe";
      const auto existing_runtime = GetModuleHandleW(L"GameInputRedist.dll");
      if (Hash(gameinput_path) == gameinput_runtime_sha256 && Hash(helper_path) == gameinput_helper_sha256 &&
          (!existing_runtime || Hash(Path(existing_runtime)) == gameinput_runtime_sha256)) {
        gameinput_attempted = true;
#ifdef ED_CROSSOVER_COMPAT
        gameinput_error.store(ERROR_IO_PENDING);
        SaveStatus();
#endif
        gameinput_error.store(GameInputOutputStart(gameinput_path, XInputOutputNativeBackend()));
      } else if (GetFileAttributesW(gameinput_path.c_str()) == INVALID_FILE_ATTRIBUTES ||
                 GetFileAttributesW(helper_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        gameinput_error.store(GetLastError());
      } else gameinput_error.store(ERROR_REVISION_MISMATCH);
    }
#ifndef ED_CROSSOVER_COMPAT
    if (use_dinput_ffb) {
      DInputFfbStart();
    }
#endif
#ifdef ED_CROSSOVER_COMPAT
    startup_stage = "macos_bridge";
    SaveStatus();
    if (!explicit_controller) MacOutputStart(directory,log_directory,preference.native);
#endif
    startup_stage = "natural_gain";
    if (!MotorHeadroomReady()) throw MotorHeadroomGetStats().installation_error;
    result = NaturalRestorationStart(image, true, log_directory, &MotorHeadroomReady,
                                     targets.wwise_index_global_rva, targets.wwise_bus_vtable_rva);
    if (result) throw result;
    start_error.store(ERROR_SUCCESS, std::memory_order_release);
    startup_stage = "running";
    bool previous_ready = false, previous_camera_muted = false; unsigned ticks = 0, control_ticks = 0;
    std::uint32_t last_settings_exit_epoch = OnFootEventTraceSettingsExitEpoch();
    while (WaitForSingleObject(stop_event, 20) != WAIT_OBJECT_0) {
      XINPUT_CAPABILITIES capability{};
      const auto gain = NaturalRestorationGetStatus();
      if (gain.error) throw gain.error;
      unsigned connected_slots = 0;
      unsigned slot_mask = 0;
      for (DWORD slot = 0; slot < 4; ++slot) {
        if (capabilities(slot, 0, &capability) == ERROR_SUCCESS) {
          ++connected_slots;
          slot_mask |= 1u << slot;
        }
      }
      DWORD foreground_pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &foreground_pid);
      const bool desktop_focused = foreground_pid == GetCurrentProcessId();
      const bool output_bound = XInputOutputRefresh();
      bool vr_connected = false;
      bool vr_focused = false;
#ifdef ED_VR_HAPTICS_MIRROR
      if (VrOutputGetStats().enabled) {
        MetaOutputPoll();
        VrAutoLaunchPoll(VrOutputGetStats().backend <= 1);
      }
      vr_connected = VrOutputPoll(gain.enabled, desktop_focused);
      vr_focused = VrOutputGetStats().focused;
#endif
      const bool haptic_focused = desktop_focused || vr_focused;
      bool connected = explicit_controller ? false : (slot_mask & 1u) != 0;
      bool ffb_connected = false;
#ifndef ED_CROSSOVER_COMPAT
      PollMotorPulse(pulse_path,GetTickCount64(),control_ticks%4==0);
      // Device readiness comes from the previous poll so all outputs consume this tick's mix together below.
      if (multi) {
        connected = multi_pads || FlightStickRoute();
        ffb_connected = GameInputOutputFfbActive() || (use_dinput_ffb && DInputFfbActive());
      } else {
        connected = single_gi_connected || connected;
        if (flight_stick) connected = FlightStickRoute() != nullptr;
        ffb_connected = GameInputOutputFfbActive() || (use_dinput_ffb && single_di_connected);
        if (use_dinput_ffb && dinput_ffb_primary && single_di_connected) connected = true;
      }
#endif
      const bool output_connected = vr_connected || connected || ffb_connected;
#ifdef ED_CROSSOVER_COMPAT
      MacOutputPoll();
#endif
      XInputOutputSetReady(gain.enabled && haptic_focused && output_bound, output_connected, haptic_focused,
                           connected_slots == 1, explicit_controller, allow_auto_rumble);
      const bool route_ready = XInputOutputGetStats().ready;
      AuthoredTriggersSetReady(route_ready);
#ifndef ED_CROSSOVER_COMPAT
      const bool seat_focused = gain.enabled && haptic_focused && output_bound && !XInputOutputCameraMuted();
      controller_log.seat_connected = false;
      controller_log.seat_connected_count = 0;
      if (wwise_sources_active) for (unsigned i=0;i<profiles.size();++i) {
        auto& route = seats[i];
        if (!profiles[i].Linux()) route.connected = route.output.connected.load();
        else if (!route.running && !profiles[i].muted && route.attempts < 3 && GetTickCount64() >= route.retry) {
          ++route.attempts;
          route.running = StartLinuxSeat(i,directory,profiles[i].Encode());
          route.retry = GetTickCount64()+10000;
        }
        controller_log.seat_connected |= route.connected;
        if (route.connected) ++controller_log.seat_connected_count;
      }
#endif
      if (!control_ticks)
        SaveControllerRouting(controller_log, slot_mask, desktop_focused, vr_focused, gain.enabled && output_bound);
#ifdef ED_CROSSOVER_COMPAT
      constexpr bool seat_ready = false;
#else
      const bool seat_ready = controller_log.seat_connected && seat_focused;
      if (!control_ticks) {
        const bool detailed = DetailedDeviceLogging(parent);
        if (routing::trace.enabled != detailed) {
          routing::trace = routing::EffectTrace{};
          routing::trace.enabled = detailed;
          controller_log.outputs = controller_log.effects = 0;
          controller_log.last_event = 0;
        }
      }
#endif
      const auto settings_epoch = OnFootEventTraceSettingsExitEpoch();
      if (settings_epoch != last_settings_exit_epoch) {
        last_settings_exit_epoch = settings_epoch;
        if (sync_trigger_routing(config.trigger_handedness, true)) {
          SaveStatus();
        }
      }
      const auto now = GetTickCount64();
      TickOnFootFeedback(feedback_allowed && (route_ready || seat_ready), now, {}, ship_allowed && route_ready,
                         sco_allowed && route_ready, seat_ready);
#ifndef ED_CROSSOVER_COMPAT
      if (routing::seat_enabled) {
        const int context = seat_ready && !routing::paused ? routing::context.load() : -1;
        for (unsigned i=0;i<profiles.size();++i) {
          auto& route = seats[i];
          const auto& p = profiles[i];
          const auto sample = routing::Pulsing(p.id) && !p.muted && routing::pulse.master &&
              routing::pulse.motor < p.zones.size() && p.zones[routing::pulse.motor]!='X' ? routing::pulse : MotorPulse{};
          const bool preview = seat::IsAudio(p.model) && !p.muted && routing::pulse.level &&
              routing::pulse.level<=2*seat::preview_count && !routing::pulse_id.empty() && routing::Pulsing("voice:"+p.id);
          const int voice = routing::pulse.level-1;
          const auto effects = preview ? seat::PreviewRequest(voice,routing::pulse.motor) : routing::seat_effects;
          const bool wanted=preview || (seat_focused && !routing::paused);
          const int mode = preview ? seat::PreviewMode(voice) : wanted ? context : -1;
          auto& level=meter.levels.outputs[i];
          level.id=seat::LiveLevels::Tag(p.id);
          level.connected=route.connected;
          if (route.connected) {
            const auto peak=sample.level ? sample.SeatGain() : p.Peak(effects,mode,&level.effects);
            level.peak=std::max(level.peak,static_cast<std::uint32_t>(std::lround(peak*1000)));
          }
          if (!p.Linux()) route.output.Submit(effects,mode,now,sample);
          else if (route.running) {
            const auto fx=route.window.Record(effects,mode,now);
            PublishLinuxSeat(i,seat::IsAudio(p.model) ? p.AudioFrame(fx,mode) : p.Mix(fx,mode));
            const auto status = PollLinuxSeat(i,wanted,sample);
            if (status.polled || !wanted || sample.level || status.timed_out) route.window={};
            if (status.polled) route.attempts = 0;
            route.connected = status.motors != 0;
            if (status.timed_out) {
              StopLinuxSeat(i);
              route.running = false;
            }
          }
        }
      }
      if (!(control_ticks%5)) meter.Publish(config_stamp.tag);
      if (multi || routing::vr_custom)
        XInputOutputMixRoutes(route_ready && haptic_focused, multi ? ffb_mirror_id : std::string_view{}, multi_di);
#ifdef ED_VR_HAPTICS_MIRROR
      VrOutputUpdateHands();
#endif
      if (multi) {
        if (linux_multi) {
          multi_pads = PollLinuxRoutes(directory,seat_focused && !routing::paused,config);
        } else {
          GameInputOutputPoll(gain.enabled && output_bound, desktop_focused, slot_mask);
          if (use_dinput_ffb) DInputFfbPoll(gain.enabled && output_bound, desktop_focused);
          // Resolve rumble after FFB so a newly acquired device cannot receive both outputs.
          multi_pads = GameInputPollRoutes(gain.enabled && output_bound && haptic_focused, DInputFfbProduct());
          GameInputRouteOutputs();
        }
      } else {
        single_gi_connected = GameInputOutputPoll(gain.enabled && output_bound, desktop_focused, slot_mask);
        if (use_dinput_ffb) single_di_connected = DInputFfbPoll(gain.enabled && output_bound, desktop_focused);
      }
      if (!linux_multi && (multi || (controller_log.steam_selected && !IsLinuxControllerId(controller_id)))) {
        for (unsigned i=0; i<(multi ? routing::plan.count : 1u); ++i) {
          const auto id = multi ? std::string_view(routing::plan.rows[i].id) : controller_id;
          if (!SteamMotorMask(id)) continue;
          const auto mask = steam[i].Select(id);
          controller_log.steam_masks[i] = mask;
          controller_log.steam_errors[i] = steam[i].Error();
          const bool active = mask && seat_focused && route_ready && !routing::paused;
          if (multi) multi_pads |= mask != 0;
          else {
            single_gi_connected = mask != 0;
            steam_motors = mask;
          }
          if (mask && routing::Pulsing(id)) {
            if (!multi) XInputOutputRefreshSteam(nullptr);
            steam[i].Apply(routing::pulse.Pad(mask),100);
          } else if (multi) {
            if (mask) steam[i].Apply(routing::RoutePad(i,mask), active ? 100 : 0);
          } else {
            XInputOutputRefreshSteam(active ? &steam[i] : nullptr);
            if (mask && !active) steam[i].Apply({},0);
          }
        }
      }
      if (flight_stick) FlightStickPoll(*flight_stick, gain.enabled && output_bound && haptic_focused, config, DInputFfbProduct(), XInputOutputCameraMuted());
      if (routing::trace.enabled) LogFeedback(controller_log,profiles,seats,seat_ready,now);
#endif
#ifdef ED_CROSSOVER_COMPAT
      MacOutputPoll();
#endif
      ServiceAuthoredShipMotion();
      if (++control_ticks >= 25) {
        control_ticks = 0;
        const auto reload_status = LoadHapticsConfigFile(nhoe_config, config_stamp, config, false);
        if (reload_status == ConfigLoadStatus::Loaded || reload_status == ConfigLoadStatus::Missing) {
          ApplyNativeConfig(config);
#ifndef ED_CROSSOVER_COMPAT
          reload_outputs(wwise_sources_active);
          reload_motor_tuning();
#endif
          sync_trigger_routing(config.trigger_handedness, false);
          if (targets.wwise_events_ready && config.comfort.mute_menu_cameras) {
            const auto mute_trace = GetOnFootEventTraceStats();
            if (!mute_trace.started) {
              OnFootEventTraceSetCameraMuteEnabled(true);
              const DWORD mute_start = StartOnFootEventTrace(
                  image, size, true, false, log_directory.c_str(), &targets.wwise_events, active_sha_cstr);
              onfoot_trace_error.store(mute_start);
            } else {
              const DWORD mute_enable = OnFootEventTraceSetCameraMuteEnabled(true);
              if (mute_enable) onfoot_trace_error.store(mute_enable);
            }
          } else if (targets.wwise_events_ready) OnFootEventTraceSetCameraMuteEnabled(false);
          if (wwise_sources_active) {
            ApplyHapticsConfig(config);
            feedback_allowed = config.AnyOnFootEngineEnabled() || routing::seat_enabled || routing::HasOverrides();
            ship_allowed = config.ship_combat_enabled || routing::HasOverrides();
            sco_allowed = config.sco_enabled || routing::HasOverrides();
          }
          if (config.telemetry_publish_events != telemetry_requested) {
            if (config.telemetry_publish_events) {
              if (!wwise_sources_active) {
                if (!targets.wwise_events_ready) {
                  EventBridgeSetError(ERROR_REVISION_MISMATCH);
                  SaveStatus();
                } else {
                  StartOnFootFeedback(0.0f, false, 0.0f, false, nullptr, nullptr, false, 0.0f);
                  const auto trace_stats = GetOnFootEventTraceStats();
                  const DWORD hot_source = trace_stats.started
                      ? AttachOnFootEventConsumer(&QueueOnFootInput)
                      : StartOnFootEventSources(image, size, true, &QueueOnFootInput, nullptr,
                                                &targets.wwise_events, active_sha_cstr);
                  if (!hot_source) {
                    wwise_sources_active = true;
                  } else {
                    ResetOnFootFeedback();
                    EventBridgeSetError(hot_source);
                    SaveStatus();
                  }
                }
              }
              if (wwise_sources_active) {
                if (GetOnFootRuntimeStats().faulted) {
                  EventBridgeSetError(ERROR_OPERATION_ABORTED);
                  SaveStatus();
                } else {
                  telemetry_requested = true;
                  event_bridge_retry_ticks = 0;
                  EventBridgeStart();
                  SetOnFootTelemetrySink(&EventBridgePublish);
                  SaveStatus();
                }
              }
            } else {
              telemetry_requested = false;
              event_bridge_retry_ticks = 0;
              SetOnFootTelemetrySink(nullptr);
              EventBridgeStop();
              SaveStatus();
            }
          } else {
            SaveStatus();
          }
        } else if (sync_trigger_routing(config.trigger_handedness, false)) {
          SaveStatus();
        }
        if (telemetry_requested && wwise_sources_active) {
          if (GetOnFootRuntimeStats().faulted) {
            telemetry_requested = false;
            event_bridge_retry_ticks = 0;
            SetOnFootTelemetrySink(nullptr);
            EventBridgeStop();
            EventBridgeSetError(ERROR_OPERATION_ABORTED);
            SaveStatus();
          } else if (EventBridgeGetStats().active) {
            event_bridge_retry_ticks = 0;
            EventBridgeHeartbeat();
          } else if (++event_bridge_retry_ticks >= 5) {
            event_bridge_retry_ticks = 0;
            EventBridgeStart();
            if (EventBridgeGetStats().active) SaveStatus();
          }
        }
        const auto capture = GetOnFootEventTraceStats();
        const auto trigger_capture = GetAuthoredTriggerTraceStats();
        if (!capture_claim && (capture_claim = ClaimCaptureRequest(onfoot_marker.c_str()))) {
          const DWORD rearmed = !targets.wwise_events_ready ? DWORD(ERROR_REVISION_MISMATCH) :
            (capture.started ? StartOnFootEventRecording(log_directory.c_str()) :
             StartOnFootEventTrace(image, size, true, true, log_directory.c_str(),
                                   &targets.wwise_events, active_sha_cstr));
          onfoot_trace_error.store(rearmed);
          onfoot_capture_active = targets.wwise_events_ready && !rearmed;
          if (!GetAuthoredTriggerTraceStats().started) {
            const DWORD trig_err = StartAuthoredTriggerTrace(image, size, true, log_directory.c_str(),
                                                             &targets, active_sha_cstr);
            trigger_trace_error.store(trig_err);
            trigger_capture_active = !trig_err;
          } else {
            trigger_capture_active = !trigger_capture.stopped && !trigger_capture.time_limit_reached &&
                                     !trigger_capture.logging_error;
          }
          SaveStatus();
        } else if (capture_claim) {
          const bool request_active = CaptureRequestActive(onfoot_marker.c_str(), capture_claim);
          bool status_changed = false;
          if (trigger_capture_active &&
              (!request_active || trigger_capture.limit_reached || trigger_capture.time_limit_reached ||
               trigger_capture.logging_error || trigger_capture.stopped)) {
            if (!StopAuthoredTriggerTrace()) trigger_trace_error.store(ERROR_TIMEOUT);
            trigger_capture_active = false;
            status_changed = true;
          }
          if (onfoot_capture_active &&
              (!request_active || capture.limit_reached || capture.time_limit_reached ||
               capture.logging_error || onfoot_trace_error.load())) {
            if (!StopOnFootEventTrace()) onfoot_trace_error.store(ERROR_TIMEOUT);
            onfoot_capture_active = false;
            status_changed = true;
          }
          if (!request_active || (!onfoot_capture_active && !trigger_capture_active)) {
            RetireCaptureRequest(onfoot_marker.c_str(), capture_claim);
            capture_claim = {};
            status_changed = true;
          }
          if (status_changed) SaveStatus();
        }
      }
      const bool active = XInputOutputGetStats().ready;
      const bool camera_muted = XInputOutputCameraMuted();
      if (active != previous_ready || camera_muted != previous_camera_muted || ++ticks >= 250) {
        SaveStatus(); ticks = 0; previous_ready = active; previous_camera_muted = camera_muted;
      }
    }
  } catch (DWORD failure) { result = failure ? failure : ERROR_GEN_FAILURE; }
  catch (...) { result = ERROR_NOT_ENOUGH_MEMORY; }
  if (result) start_error.store(result, std::memory_order_release);
  // Never remove a live trampoline. Inactive hooks forward until process exit.
  routing::seat_enabled = false;
  SetOnFootTelemetrySink(nullptr);
  EventBridgeStop();
  ClearOnFootEventConsumer();
  XInputOutputSetCameraMuteQuery(nullptr);
  OnFootEventTraceSetCameraMuteEnabled(false);
  XInputOutputSetStationMenuMute(false);
  XInputOutputBeginShutdown();
  XInputOutputSetReady(false, false, false);
  GameInputOutputStop();
#ifndef ED_CROSSOVER_COMPAT
  DInputFfbStop();
  XInputOutputRefreshSteam(nullptr);
  steam_motors = 0;
  FlightStickStop();
  StopLinuxRoutes();
  StopLinuxSeat();
  seats.clear();
#endif
#ifdef ED_CROSSOVER_COMPAT
  MacOutputStop();
#endif
#ifdef ED_VR_HAPTICS_MIRROR
  VrOutputStop();
  MetaOutputStop();
  VrAutoLaunchStop();
#endif
  // Keep the verified stop adapter resident until cancellation is accepted.
  // RestorationStop bounds the caller's wait while this worker retries.
  const auto stop_started = GetTickCount64();
  // Gain restoration must progress even if a native cue refuses cancellation.
  // In particular, CrossOver may rebuild its audio binding during this wait.
  DWORD restoration = ERROR_SUCCESS;
  for (;;) {
    const bool feedback_stopped = StopOnFootFeedback();
    const DWORD output_stop = XInputOutputServiceShutdown();
    const bool gain_stopped = NaturalProbePollStop(restoration);
    const bool gain_pending = !gain_stopped || NaturalRestorationGetStatus().owns_change;
    if (gain_pending && OutputSlotsActive()) XInputOutputRefresh();
    if (restoration) {
      DWORD expected = ERROR_SUCCESS;
      auto& destination = gain_stopped ? start_error : shutdown_error;
      if (destination.compare_exchange_strong(expected,restoration,std::memory_order_acq_rel)) SaveStatus();
      SetEvent(error_event);
    }
    if (feedback_stopped && !output_stop && !gain_pending) break;
    if ((!feedback_stopped || output_stop) && !shutdown_error.load() && GetTickCount64() - stop_started >= 2000) {
      shutdown_error.store(output_stop ? output_stop : ERROR_TIMEOUT,std::memory_order_release);
      SaveStatus();
      SetEvent(error_event);
    }
    Sleep(20);
  }
  AuthoredTriggersStop();
  if (!StopAuthoredTriggerTrace()) trigger_trace_error.store(ERROR_TIMEOUT);
  if (!StopOnFootEventTrace()) onfoot_trace_error.store(ERROR_TIMEOUT);
  if (capture_claim) RetireCaptureRequest(onfoot_marker.c_str(), capture_claim);
#ifdef ED_CROSSOVER_COMPAT
  // This only retries a failed frame-slot installation before gain started.
  MotorHeadroomRetryFrameSlotRollback();
#endif
  if (!NaturalRestorationGetStatus().owns_change) {
    DWORD output_restore = OutputSlotsActive() ? OutputSlotsStop() : ERROR_SUCCESS;
    if (output_restore) {
      Sleep(20);
      output_restore = OutputSlotsStop();
    }
    output_restore_error.store(output_restore, std::memory_order_release);
    if (!output_restore) XInputOutputEndShutdown();
  }
  stopped.store(true, std::memory_order_release); SaveStatus();
  SaveControllerRouting(controller_log, 0, false, false, false);
  bool failed = start_error.load() != ERROR_SUCCESS || shutdown_error.load() != ERROR_SUCCESS;
  failed = failed || output_restore_error.load() != ERROR_SUCCESS ||
           MotorHeadroomGetStats().frame_slot_rollback_error != ERROR_SUCCESS;
  if (failed && error_event) SetEvent(error_event);
  SetEvent(done_event); return 0;
}
BOOL CALLBACK Start(PINIT_ONCE, PVOID context, PVOID*) noexcept {
  const auto self = static_cast<HMODULE>(context);
  HMODULE pinned = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                         reinterpret_cast<LPCWSTR>(self), &pinned)) { start_error.store(GetLastError()); return TRUE; }
  wchar_t name[100]{};
  EdTraceEventName(name, 100, GetCurrentProcessId(), L"Stop");
  HANDLE local_stop = CreateEventW(nullptr, TRUE, FALSE, name);
  EdTraceEventName(name, 100, GetCurrentProcessId(), L"Done");
  HANDLE local_done = CreateEventW(nullptr, TRUE, FALSE, name);
  EdTraceEventName(name, 100, GetCurrentProcessId(), L"Error");
  HANDLE local_error = CreateEventW(nullptr, TRUE, FALSE, name);
  if (!local_stop || !local_done || !local_error) {
    start_error.store(GetLastError());
    if (local_stop) CloseHandle(local_stop);
    if (local_done) CloseHandle(local_done);
    if (local_error) CloseHandle(local_error);
    return TRUE;
  }
  stop_event = local_stop;
  done_event = local_done;
  error_event = local_error;
  events_ready.store(true, std::memory_order_release);
  HANDLE thread = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr);
  if (thread) CloseHandle(thread);
  else { start_error.store(GetLastError()); SetEvent(error_event); SetEvent(done_event); }
  return TRUE;
}
}}

namespace edtrace {
void RequestRestorationStart(HMODULE self) noexcept {
  const auto incoming = GetLastError(); InitOnceExecuteOnce(&once, Start, self, nullptr); SetLastError(incoming);
}
DWORD RestorationStop(DWORD timeout_ms) noexcept {
  if (!events_ready.load(std::memory_order_acquire) || !stop_event || !done_event || !error_event)
    return ERROR_NOT_READY;
  SetEvent(stop_event);
  const HANDLE events[]{done_event,error_event};
  const DWORD wait = WaitForMultipleObjects(2,events,FALSE,timeout_ms);
  if (wait == WAIT_TIMEOUT) return ERROR_TIMEOUT;
  if (wait != WAIT_OBJECT_0 && wait != WAIT_OBJECT_0 + 1) return GetLastError();
  const DWORD error = start_error.load() ? start_error.load() :
    (wait == WAIT_OBJECT_0 + 1 ? shutdown_error.load() : ERROR_SUCCESS);
  if (!error) {
    const DWORD rollback = MotorHeadroomGetStats().frame_slot_rollback_error;
    const auto output = rollback ? rollback : output_restore_error.load();
    return output ? output : (wait == WAIT_OBJECT_0 + 1 ? ERROR_GEN_FAILURE : ERROR_SUCCESS);
  }
  return error;
}
RestorationStatus RestorationGetStatus() noexcept {
  const auto output = XInputOutputGetStats();
  RestorationStatus result{};
  result.start_error = start_error.load(); result.profile_match = profile_match.load(); result.output_hook = output.installed;
  result.headroom = MotorHeadroomGetStats().active; result.gain_enabled = NaturalRestorationGetStatus().enabled;
  result.routing_ready = output.ready; result.stopped = stopped.load(); result.motor_calls = output.calls; result.wwise_calls = output.wwise_calls;
  result.suppressed_engine_zeros = MotorOwnershipGetStats().suppressed;
  const auto gameinput = GameInputOutputGetStats();
  result.gameinput_error = gameinput_error.load(); result.gameinput_initialized = gameinput.initialized;
  result.gameinput_selected = gameinput.selected; result.gameinput_matches = gameinput.matches;
  result.gameinput_submissions = gameinput.submissions; result.gameinput_stops = gameinput.stops;
  result.gameinput_runtime_calls = output.runtime_calls; result.gameinput_runtime_nonzero_calls = output.runtime_nonzero_calls;
  result.gameinput_runtime_last_result = output.runtime_last_result;
  const auto triggers = AuthoredTriggersGetStats();
  result.trigger_hook_error = trigger_hook_error.load(); result.trigger_hook_ready = triggers.ready;
  result.trigger_contexts = static_cast<DWORD>(triggers.registered_contexts);
  result.trigger_negotiated = triggers.negotiated; result.trigger_frames = triggers.valid_frames; result.trigger_late_frames = triggers.existing_two_channel_frames;
  result.trigger_consume_two = triggers.consume_two_channel_buffers; result.trigger_consume_four = triggers.consume_four_channel_buffers;
  result.gameinput_supported_motors = gameinput.supported_motors; result.gameinput_trigger_submissions = gameinput.trigger_submissions;
  result.trigger_trace_error = trigger_trace_error.load();
  result.trigger_trace_time_limit_reached = GetAuthoredTriggerTraceStats().time_limit_reached;
  const auto compat = GameInputCompatGetStats();
  const auto hid = GameInputCompatHidGetStats();
  result.gameinput_compat_error = compat.error; result.gameinput_compat_ready = compat.ready;
  result.gameinput_compat_waiting_zero = compat.waiting_native_zero; result.gameinput_compat_pending_stop = compat.pending_stop;
  result.gameinput_hid_error = hid.error; result.gameinput_hid_write_error = hid.last_write_error;
  result.gameinput_hid_writes = hid.writes; result.gameinput_hid_failures = hid.write_failures;
  result.gameinput_compat_triggers = compat.trigger_submissions; result.gameinput_compat_refreshes = compat.refreshes;
  result.gameinput_compat_native_fences = compat.native_fences; result.gameinput_compat_suppressed_native = compat.stale_native_suppressed;
  result.gameinput_compat_vendor = compat.vendor; result.gameinput_compat_product = compat.product;
  result.gameinput_compat_matches = compat.matches; result.gameinput_compat_gamepads = compat.connected_gamepads;
  result.gameinput_compat_steam_alias = compat.steam_virtual_alias;
  const auto onfoot = GetOnFootEventTraceStats();
  result.onfoot_trace_error = onfoot_trace_error.load(); result.onfoot_trace_log_error = onfoot.logging_error;
  result.onfoot_trace_enabled = onfoot.enabled; result.onfoot_trace_open = onfoot.capture_open; result.onfoot_trace_hooked = onfoot.hooked;
  result.onfoot_trace_time_limit_reached = onfoot.time_limit_reached;
  result.onfoot_trace_posts = onfoot.post_calls; result.onfoot_trace_written = onfoot.written;
  result.onfoot_trace_drops = onfoot.queue_drops + onfoot.admission_drops + onfoot.storage_drops;
  result.onfoot_trace_hook_mask = onfoot.hook_mask; result.onfoot_trace_rtpc = onfoot.rtpc_calls;
  result.onfoot_trace_switch = onfoot.switch_calls; result.onfoot_trace_register = onfoot.register_calls;
  result.onfoot_trace_unregister = onfoot.unregister_calls;
  const auto feedback = GetOnFootRuntimeStats();
  result.onfoot_configured = feedback.configured; result.onfoot_active = feedback.active; result.onfoot_faulted = feedback.faulted;
  result.onfoot_queued = feedback.queued; result.onfoot_processed = feedback.processed; result.onfoot_dropped = feedback.dropped;
  result.onfoot_effects = feedback.accepted; result.onfoot_rejected = feedback.rejected; result.onfoot_duplicates = feedback.duplicate_cues;
  result.onfoot_expired_holds = feedback.expired_holds; result.onfoot_actor_overflows = feedback.actor_overflows;
  result.onfoot_output_frames = feedback.output_frames;
  return result;
}
}
