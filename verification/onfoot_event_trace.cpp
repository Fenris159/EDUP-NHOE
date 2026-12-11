#include "edtrace/onfoot_event_trace.hpp"
#include "edtrace/capture_request.hpp"
#include "edtrace/onfoot_runtime.hpp"
#include "edtrace/ship_weapon_haptics.hpp"
#include "edtrace/spatial_cache.hpp"
#include "result_file.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
edtrace::HapticFrame output{};
}
namespace edtrace {
void XInputOutputSetOnFootFrame(HapticFrame frame, bool active) noexcept { output = active ? frame : HapticFrame{}; }
}
namespace {
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using Address = std::uintptr_t;
using Callback = void (WINAPI*)(std::int32_t,void*);
using Post = U32 (WINAPI*)(U32,U64,U32,Callback,void*,const void*,U32);
using Rtpc = std::int32_t (WINAPI*)(U32,float,U64,std::int32_t,std::int32_t,bool);
using Switch = std::int32_t (WINAPI*)(U32,U32,U64);
using EventAction = std::int32_t (WINAPI*)(U32,U32,U64,std::int32_t,U32,U32);
using SetPos = std::int32_t (WINAPI*)(U64,const edtrace::AkTransform*);
using SetMultiPos = std::int32_t (WINAPI*)(U64,const edtrace::AkTransform*,std::uint16_t,std::int32_t);
using SetState = std::int32_t (WINAPI*)(U32,U32);
using GetIdFromString = U32 (WINAPI*)(const char*);
std::atomic<U64> clock_ms{1000};
unsigned consumed = 0, consumed_parameters = 0, consumed_states = 0, consumed_switches = 0;
float last_post_distance = -99.0f, last_post_azimuth = -99.0f;
U32 last_state_group = 0, last_state_value = 0;
U32 last_switch_group = 0, last_switch_value = 0;
unsigned ship_admissions = 0, shipped_results = 0;
bool attach_forwarded_after_admission = false;
bool change_focus_during_post = false;
bool use_prior_activity = false;
U64 fixture_time = 0;
U64 prior_activity = 0;
U64 Clock() noexcept { return clock_ms.load(); }
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void VerifySingleUseRequest(const wchar_t* directory) {
  const auto request = std::wstring(directory) + L"\\ed-onfoot-trace.enable";
  constexpr char contents[] = "ed-onfoot-event-trace-v1\n";
  const auto create = [&](DWORD share = FILE_SHARE_READ) {
    const HANDLE file = CreateFileW(request.c_str(), GENERIC_WRITE, share,
                                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE,"could not create an owned recording request");
    DWORD written = 0;
    const bool stored = WriteFile(file,contents,sizeof(contents)-1,&written,nullptr) &&
                        written == sizeof(contents)-1;
    if (!stored) CloseHandle(file);
    Check(stored,"could not write an owned recording request");
    return file;
  };
  const HANDLE file = create();
  const auto claimed_while_locked = edtrace::ClaimCaptureRequest(request.c_str());
  CloseHandle(file);
  Check(!claimed_while_locked,"recording opened when request could not be consumed");
  const auto first = edtrace::ClaimCaptureRequest(request.c_str());
  Check(first && edtrace::CaptureRequestActive(request.c_str(), first),"fresh recording request did not open");
  for (const DWORD share : {DWORD{0}, DWORD{FILE_SHARE_READ}}) {
    const HANDLE locked = CreateFileW(request.c_str(), GENERIC_WRITE, share, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(locked != INVALID_HANDLE_VALUE,"could not open the active marker in the fixture");
    const bool still_active = edtrace::CaptureRequestActive(request.c_str(), first);
    CloseHandle(locked);
    Check(still_active,"a temporary sharing conflict cancelled the active recording");
  }
  Check(!edtrace::ClaimCaptureRequest(request.c_str()),"recording rearmed when an old marker survived shutdown");
  Check(DeleteFileW(request.c_str()),"could not cancel the first request");
  const HANDLE replacement = create(0);
  const bool old_request_active = edtrace::CaptureRequestActive(request.c_str(), first);
  CloseHandle(replacement);
  Check(!old_request_active,"a locked replacement marker kept the canceled recording active");
  Check(!edtrace::RetireCaptureRequest(request.c_str(), first),"cleanup deleted a fresh recording request");
  const auto second = edtrace::ClaimCaptureRequest(request.c_str());
  Check(second && !edtrace::CaptureRequestActive(request.c_str(), first) &&
        !edtrace::RetireCaptureRequest(request.c_str(), first),"cleanup affected another claimed request");
  Check(edtrace::RetireCaptureRequest(request.c_str(), second) && GetFileAttributesW(request.c_str()) == INVALID_FILE_ATTRIBUTES,
        "cleanup did not remove the consumed request");
}
struct PostObservation { U32 event; U64 object; U32 flags; Callback callback; void* cookie; const void* external; U32 playing; DWORD error; };
struct RtpcObservation { U32 parameter; float value; U64 object; std::int32_t duration,curve; bool bypass; DWORD error; };
struct EventActionObservation { U32 event, action; U64 object; std::int32_t transition; U32 curve, playing; DWORD error; };
struct GetIdObservation { const char* name; DWORD error; };
PostObservation post_observed{};
RtpcObservation rtpc_observed{};
EventActionObservation event_action_observed{};
GetIdObservation get_id_observed{};
extern "C" __attribute__((noinline)) U32 WINAPI OwnedPost(U32 event,U64 object,U32 flags,Callback callback,
                                                         void* cookie,const void* external,U32 playing) {
  post_observed = {event,object,flags,callback,cookie,external,playing,GetLastError()};
  if (change_focus_during_post) {
    edtrace::TickOnFootFeedback(false,fixture_time);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
  }
  SetLastError(0x2323); return event == 1851848329u ? 0 : 31337;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedRtpc(U32 parameter,float value,U64 object,
                                                                std::int32_t duration,std::int32_t curve,bool bypass) {
  rtpc_observed = {parameter,value,object,duration,curve,bypass,GetLastError()};
  if (parameter == 1497268741) attach_forwarded_after_admission = ship_admissions == 1;
  SetLastError(0x3434); return parameter == 2581359525u ? -17 : 1;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedSwitch(U32 group,U32 state,U64 object) {
  SetLastError(group ^ state); return object ? 1 : 2;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedRegister(U64 object) {
  SetLastError(static_cast<DWORD>(object)); return object ? 1 : 2;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedUnregister(U64 object) {
  SetLastError(static_cast<DWORD>(object + 1)); return object ? 1 : 2;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedEventAction(
    U32 event,U32 action,U64 object,std::int32_t transition,U32 curve,U32 playing) {
  event_action_observed = {event,action,object,transition,curve,playing,GetLastError()};
  SetLastError(0x4545);
  return transition < 0 ? 2 : 1;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedSetPos(U64 object, const edtrace::AkTransform* transform) {
  volatile U64 keep = object ^ reinterpret_cast<Address>(transform);
  (void)keep;
  SetLastError(0x5656);
  return transform ? 1 : 2;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedSetMultiPos(
    U64 object, const edtrace::AkTransform* transforms, std::uint16_t count, std::int32_t type) {
  volatile U64 keep = object ^ static_cast<U64>(count) ^ static_cast<U64>(type);
  (void)keep;
  SetLastError(0x6767);
  return transforms && count ? 1 : 2;
}
extern "C" __attribute__((noinline)) std::int32_t WINAPI OwnedSetState(U32 group, U32 state) {
  volatile U32 keep = group ^ state;
  (void)keep;
  SetLastError(0x7878);
  return group ? 1 : 2;
}
extern "C" __attribute__((noinline)) U32 WINAPI OwnedGetIdFromString(const char* name) {
  get_id_observed = {name, GetLastError()};
  U32 hash = 2166136261u;
  if (name) {
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p; ++p) {
      unsigned char c = *p;
      if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
      hash = (hash * 16777619u) ^ c;
    }
  } else {
    hash = 0;
  }
  SetLastError(0x8989);
  return hash;
}
Post volatile call_post = &OwnedPost;
Rtpc volatile call_rtpc = &OwnedRtpc;
Switch volatile call_switch = &OwnedSwitch;
EventAction volatile call_event_action = &OwnedEventAction;
SetPos volatile call_set_pos = &OwnedSetPos;
SetMultiPos volatile call_set_multi_pos = &OwnedSetMultiPos;
SetState volatile call_set_state = &OwnedSetState;
GetIdFromString volatile call_get_id = &OwnedGetIdFromString;
std::int32_t (WINAPI* volatile call_register)(U64) = &OwnedRegister;
std::int32_t (WINAPI* volatile call_unregister)(U64) = &OwnedUnregister;
U32 observed_ship_motion = 0;
U64 observed_ship_object = 0;
bool replace_during_motion = false;
bool overflow_during_motion = false;
unsigned motion_native_calls = 0;
bool motion_native_active = false;
unsigned motion_cancels = 0;
unsigned failed_cancels = 0;
bool CancelObservedMotion(U64) noexcept {
  ++motion_cancels;
  if (failed_cancels) { --failed_cancels; return false; }
  motion_native_active = false;
  return true;
}
edtrace::ShipMotionResult ObserveShipMotion(U32 event, U64 object) noexcept {
  ++motion_native_calls;
  motion_native_active = true;
  observed_ship_motion = event;
  observed_ship_object = object;
  if (replace_during_motion) {
    edtrace::OnFootInput input{edtrace::OnFootInputKind::Unregister,object,fixture_time};
    input.result = 1;
    input.ship = edtrace::BeginShipWeaponInput(input.kind,object,0);
    edtrace::QueueOnFootInput(input);
    input.kind = edtrace::OnFootInputKind::Register;
    input.ship = edtrace::BeginShipWeaponInput(input.kind,object,0);
    edtrace::QueueOnFootInput(input);
  }
  if (overflow_during_motion) {
    for (unsigned i = 0; i < 2050; ++i) {
      edtrace::OnFootInput input{edtrace::OnFootInputKind::Post,object,fixture_time,252839122u,0,31337};
      input.ship = edtrace::BeginShipWeaponInput(input.kind,object,input.id);
      edtrace::QueueOnFootInput(input);
    }
  }
  return edtrace::ShipMotionResult::Posted;
}
edtrace::ShipWeaponAdmission AdmitShip(edtrace::OnFootInputKind kind, U64 object, U32 id) noexcept {
  auto admission = edtrace::BeginShipWeaponInput(kind,object,id);
  if (admission.tracked && kind == edtrace::OnFootInputKind::Parameter) ++ship_admissions;
  if (change_focus_during_post && admission.tracked) prior_activity = admission.activity;
  if (use_prior_activity && admission.tracked) admission.activity = prior_activity;
  SetLastError(0x8888);
  return admission;
}
void Consume(const edtrace::OnFootInput& input) noexcept {
  ++consumed;
  if (input.kind == edtrace::OnFootInputKind::Parameter) ++consumed_parameters;
  if (input.kind == edtrace::OnFootInputKind::Post) {
    last_post_distance = input.distance;
    last_post_azimuth = input.azimuth;
  }
  if (input.kind == edtrace::OnFootInputKind::State) {
    ++consumed_states;
    last_state_group = input.id;
    last_state_value = input.state;
  }
  if (input.kind == edtrace::OnFootInputKind::Switch) {
    ++consumed_switches;
    last_switch_group = input.id;
    last_switch_value = input.state;
  }
  if (input.result == 1 && input.ship.tracked && input.kind == edtrace::OnFootInputKind::Parameter)
    ++shipped_results;
  auto timed = input;
  timed.milliseconds = fixture_time;
  edtrace::QueueOnFootInput(timed);
  SetLastError(0x9999);
}
void WINAPI CallbackToken(std::int32_t,void*) {}
template <typename T> Address Bits(T pointer) {
  Address value = 0; static_assert(sizeof(value) == sizeof(pointer)); std::memcpy(&value,&pointer,sizeof(value)); return value;
}
void PostEvent(U32 event, U64 object = 42) {
  std::array<U64,2> opaque{{0x1122334455667788ULL,0x9988776655443322ULL}};
  const auto original = opaque; SetLastError(0x1212);
  const U32 result = call_post(event,object,9,&CallbackToken,opaque.data()+1,opaque.data(),901);
  Check(result == (event == 1851848329u ? 0u : 31337u) && GetLastError() == 0x2323,"Post result/outgoing LastError changed");
  Check(post_observed.event == event && post_observed.object == object && post_observed.flags == 9 &&
        post_observed.callback == &CallbackToken && post_observed.cookie == opaque.data()+1 &&
        post_observed.external == opaque.data() && post_observed.playing == 901 && post_observed.error == 0x1212 && opaque == original,
        "Post arguments, opaque memory or incoming LastError changed");
}
void Parameter(U32 parameter,float value,U64 object = 42) {
  SetLastError(0x1313); const auto result = call_rtpc(parameter,value,object,-25,7,true);
  Check(result == (parameter == 2581359525u ? -17 : 1) && GetLastError() == 0x3434,"RTPC result/outgoing LastError changed");
  Check(rtpc_observed.parameter == parameter && rtpc_observed.value == value && rtpc_observed.object == object &&
        rtpc_observed.duration == -25 && rtpc_observed.curve == 7 && rtpc_observed.bypass && rtpc_observed.error == 0x1313,
        "RTPC arguments or incoming LastError changed");
}
void BeamAction(U32 action,U32 playing,std::int32_t milliseconds) {
  SetLastError(0x1414);
  const auto result = call_event_action(4054225129u,action,42,milliseconds,4,playing);
  Check(result == (milliseconds < 0 ? 2 : 1) && GetLastError() == 0x4545,
        "event action result or outgoing LastError changed");
  const auto& observed = event_action_observed;
  Check(observed.event == 4054225129u && observed.action == action && observed.object == 42 &&
        observed.transition == milliseconds && observed.curve == 4 && observed.playing == playing &&
        observed.error == 0x1414,"event action arguments or incoming LastError changed");
}
std::string ReadRecording(const wchar_t* directory) {
  WIN32_FIND_DATAW found{}; const std::wstring pattern = std::wstring(directory)+L"\\onfoot-events-*.jsonl";
  HANDLE search = FindFirstFileW(pattern.c_str(),&found); Check(search != INVALID_HANDLE_VALUE,"recording missing");
  FindClose(search);
  const std::wstring path = std::wstring(directory)+L"\\"+found.cFileName;
  FILE* file = _wfopen(path.c_str(),L"rb"); Check(file != nullptr,"recording unreadable");
  std::string text; std::array<char,4096> buffer{};
  for (;;) { const auto count = std::fread(buffer.data(),1,buffer.size(),file); text.append(buffer.data(),count); if (count < buffer.size()) break; }
  std::fclose(file); return text;
}
std::string EventLine(const std::string& text,U32 event) {
  const auto at = text.find("\"event_id\":"+std::to_string(event)+","); Check(at != std::string::npos,"recorded event missing");
  return text.substr(at,text.find('\n',at)-at);
}
}
int wmain(int argc,wchar_t** argv) {
  if (argc != 3 && argc != 4) return 2;
  const bool menu_only_mode = argc == 4 && std::wcscmp(argv[2], L"menu-only") == 0;
  verification_result_path = argv[argc - 1];
  try {
    const Address image = Bits(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    edtrace::OnFootEventTraceFixtureTarget target{}; target.image = image; target.image_size = nt->OptionalHeader.SizeOfImage;
    target.addresses = {{Bits(&OwnedPost),Bits(&OwnedRtpc),Bits(&OwnedSwitch),Bits(&OwnedRegister),Bits(&OwnedUnregister)}};
    for (std::size_t i = 0; i < target.addresses.size(); ++i) std::memcpy(target.signatures[i].data(),reinterpret_cast<const void*>(target.addresses[i]),32);
    target.event_action = Bits(&OwnedEventAction);
    std::memcpy(target.event_action_signature.data(),reinterpret_cast<const void*>(target.event_action),32);
    target.extended_addresses = {{Bits(&OwnedSetPos),Bits(&OwnedSetMultiPos),Bits(&OwnedSetState)}};
    for (std::size_t i = 0; i < target.extended_addresses.size(); ++i)
      std::memcpy(target.extended_signatures[i].data(),reinterpret_cast<const void*>(target.extended_addresses[i]),32);
    target.get_id_from_string = Bits(&OwnedGetIdFromString);
    std::memcpy(target.get_id_from_string_signature.data(),reinterpret_cast<const void*>(target.get_id_from_string),16);
    target.observation_clock = &Clock;
    edtrace::ResetDynamicShipCueRegistry();
    if (menu_only_mode) {
      target.max_capture_ms = 600000;
      // Verify native-only menu_only startup path (no consumer, no capture):
      // enables ONLY SetState (bit 8), tracks camera mute bitmask and session
      // failsafes, supports live disable/re-enable, and upgrades cleanly to a
      // live consumer without recreating hooks.
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(true) == ERROR_SUCCESS,
            "pre-start camera mute enable failed");
      Check(edtrace::StartOnFootEventCameraMuteControlledFixture(target) == ERROR_SUCCESS,
            "menu-only controlled fixture start failed");
      Check(edtrace::GetOnFootEventTraceStats().hook_mask == (1u << 8) &&
            edtrace::OnFootEventTraceOwnsSetState(),
            "menu-only start must enable only the SetState hook");
      Check(call_set_state(4275619030u, 2083421123u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 1u &&
            edtrace::GetOnFootEventTraceStats().camera_mute_mask == 1u,
            "menu-only SetState hook tracks ShipYard mute bit");
      // Pause/Game must NOT clear active ShipYard mute; MainGameflow=Menu and
      // InLoadingScreen=True MUST clear all bits.
      Check(call_set_state(3677675732u, 3092587493u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "MainGameflow=Pause preserves ShipYard mute");
      Check(call_set_state(3677675732u, 702482391u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "MainGameflow=Game preserves ShipYard mute after pause resume");
      Check(call_set_state(3677675732u, 2607556080u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "MainGameflow=Menu clears stale mute on exit to main menu");
      Check(call_set_state(1112732945u, 1256264639u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == (1u << 3),
            "External_VanityGUIVisible sets vanity bit in menu-only mode");
      Check(call_set_state(1955047116u, 3053630529u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "InLoadingScreen=True clears stale mute on reload/mode switch");
      // Live disable clears mask and disables SetState; live re-enable re-arms it!
      Check(call_set_state(4275619030u, 2788831924u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "OutFitting sets mute bit before live disable");
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(false) == ERROR_SUCCESS &&
            edtrace::OnFootEventTraceCameraMuteMask() == 0u &&
            edtrace::GetOnFootEventTraceStats().hook_mask == 0,
            "live disabling camera mute clears mask and disables SetState hook");
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(true) == ERROR_SUCCESS &&
            edtrace::GetOnFootEventTraceStats().hook_mask == (1u << 8) &&
            edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "live re-enabling camera mute re-arms SetState hook cleanly");
      Check(call_set_state(2327735549u, 1845389165u) == 1 &&
            edtrace::OnFootEventTraceCameraMuteMask() == (1u << 2),
            "re-armed SetState hook tracks Holo-Me Body");
      // Repeated enable(true) (as during unrelated INI hot-reload) preserves active mask!
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(true) == ERROR_SUCCESS &&
            edtrace::OnFootEventTraceCameraMuteMask() == (1u << 2),
            "redundant enable(true) preserves active mute bitmask across INI reloads");
      // Live upgrade from menu-only to full consumer works cleanly!
      Check(edtrace::AttachOnFootEventConsumer(&Consume) == ERROR_SUCCESS &&
            (edtrace::GetOnFootEventTraceStats().hook_mask & 0x1DFu) == 0x1DFu,
            "AttachOnFootEventConsumer upgrades cleanly from menu-only startup");
      const std::size_t before_posts = consumed;
      PostEvent(1851848329u);
      Check(consumed == before_posts + 1, "upgraded consumer receives live post events");
      edtrace::ClearOnFootEventConsumer();
      edtrace::OnFootEventTraceSetCameraMuteEnabled(false);
      Check(edtrace::StopOnFootEventTrace() && edtrace::GetOnFootEventTraceStats().hook_mask == 0 &&
            edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "menu-only fixture shuts down cleanly");
      Check(VerificationResult("PASS"), "menu-only result file failed");
      std::puts("PASS menu-only startup, session failsafes, live toggle, and consumer upgrade");
      return 0;
    }
    VerifySingleUseRequest(argv[1]);
    target.max_capture_ms = 600001;
    Check(edtrace::StartOnFootEventTraceControlledFixture(target,argv[1]) == ERROR_INVALID_PARAMETER,"longer-than-ten-minute recording accepted");
    target.max_capture_ms = 600000;
    const auto missing_directory = std::wstring(argv[1]) + L"\\nonexistent";
    Check(edtrace::StartOnFootEventTraceControlledFixture(target,missing_directory.c_str()) == ERROR_PATH_NOT_FOUND,
          "initial recorder accepted an unavailable log directory");
    edtrace::StartOnFootFeedback(0,true,1,false,&ObserveShipMotion,&CancelObservedMotion);
    Check(edtrace::StartOnFootEventSourcesControlledFixture(target,&Consume,&AdmitShip) == ERROR_SUCCESS,
          "the initial file error blocked a fresh start");
    Check(edtrace::StartOnFootEventRecording(missing_directory.c_str()) != ERROR_SUCCESS &&
          edtrace::GetOnFootEventTraceStats().hook_mask == 1023,"failed recorder setup disabled numeric hooks");
    SetLastError(0x1357);
    const U32 discovered_large = call_get_id("Firing_Hpt_FSDDestabiliser_Fixed_Large_lod0");
    Check(GetLastError() == 0x8989 && get_id_observed.error == 0x1357 && discovered_large != 0 &&
          edtrace::ShipWeaponHaptics::Observes(edtrace::OnFootInputKind::Post, discovered_large),
          "GetIDFromString discovery hook registers dynamic cue and preserves LastError");
    Parameter(2581359525u,88.0f,std::numeric_limits<U64>::max());
    Check(!edtrace::GetOnFootEventTraceStats().capture_open && consumed_parameters == 0,"unforwarded diagnostic RTPC enabled recording or an effect input");
    Parameter(1326349511u,75.5f,std::numeric_limits<U64>::max());
    Check(!edtrace::GetOnFootEventTraceStats().capture_open && consumed_parameters == 1,"shield_strength_self opened recording or missed live consumer");
    Check(edtrace::StartOnFootEventRecording(argv[1]) == ERROR_SUCCESS,"manual recording failed");
    Parameter(1326349511u,75.5f,std::numeric_limits<U64>::max()); Parameter(2581359525u,88.0f);
    Parameter(1951144523u,12.25f); Parameter(4274346379u,.5f); Parameter(123456789u,.5f);
    Parameter(1497268741u,1.0f);
    Check(attach_forwarded_after_admission && shipped_results == 1,"ship admission spans the original parameter call");
    Check(consumed_parameters == 3,"unforwarded diagnostic strength/velocity parameters leaked into the on-foot effect consumer");
    for (const U32 event : {685855539u,1357267772u,285258775u,123456789u,1851848329u}) PostEvent(event);
    clock_ms.store(600999); PostEvent(2879602485u);
    Check(!edtrace::GetOnFootEventTraceStats().time_limit_reached,"recording stopped before its deadline");
    clock_ms.store(601000);
    const ULONGLONG deadline = GetTickCount64()+5000;
    while (edtrace::GetOnFootEventTraceStats().capture_open && GetTickCount64() < deadline) Sleep(1);
    Check(edtrace::GetOnFootEventTraceStats().time_limit_reached && !edtrace::GetOnFootEventTraceStats().capture_open,"idle recording did not stop at ten minutes");
    PostEvent(111); Parameter(2581359525u,50.0f); Parameter(1326349511u,50.0f);
    Check(consumed == 11 && consumed_parameters == 4,"deadline changed the live consumer or its parameter filter");
    Check(edtrace::StopOnFootEventTrace(),"recording drain failed");
    const auto stats = edtrace::GetOnFootEventTraceStats();
    Check(stats.written == 11 && stats.post_calls == 6 && stats.rtpc_calls == 5 && !stats.queue_drops && !stats.storage_drops && !stats.logging_error,
          "recording changed call counts or lost records");
    Check(stats.hook_mask == 1023 && !stats.capture_open,"recording deadline changed live hooks or restarted itself");
    const auto text = ReadRecording(argv[1]);
    Check(text.find("\"max_capture_ms\":600000") != std::string::npos && text.find("\"native_motion_route_schema\":1") != std::string::npos,"recording metadata missing");
    const std::string end_key = "\"capture_end_qpc\":";
    const auto deadline_field = text.find(end_key);
    const std::string start_key = "\"start_qpc\":";
    LONGLONG last_recorded_start = 0;
    for (auto field = text.find(start_key); field != std::string::npos; field = text.find(start_key, field + start_key.size()))
      last_recorded_start = std::max(last_recorded_start, std::stoll(text.substr(field + start_key.size())));
    Check(deadline_field != std::string::npos && last_recorded_start > 0 &&
          std::stoll(text.substr(deadline_field + end_key.size())) == last_recorded_start,
          "a late timeout cannot claim coverage past the last recorded call start");
    for (const char* name : {"shield_strength_self","hull_strength_self","collision_velocity","friction_velocity"})
      Check(text.find(std::string("\"parameter_name\":\"")+name+"\"") != std::string::npos,"named strength parameter missing");
    Check(text.find("\"game_object_id\":18446744073709551615,\"result\":1,\"parameter_id\":1326349511") != std::string::npos,"global strength request discarded");
    Check(text.find("\"parameter_id\":123456789") == std::string::npos,"unknown parameter captured");
    Check(EventLine(text,1357267772u).find("\"play_source_ids\":[15548333],\"stop_source_ids\":[942997056]") != std::string::npos,"native end/tail annotation missing");
    Check(EventLine(text,2879602485u).find("\"phase\":\"one_shot\"") != std::string::npos,"collision misclassified as a held effect");
    for (const U32 event : {285258775u,123456789u}) Check(EventLine(text,event).find("\"native_motion_route\":null") != std::string::npos,"audio-only/unknown event falsely classified");
    const auto rejected = EventLine(text,1851848329u);
    Check(rejected.find("\"returned_playing_id\":0") != std::string::npos && rejected.find("\"source_execution_observed\":false") != std::string::npos &&
          rejected.find("\"local_player\":\"unknown\"") != std::string::npos,"failed post acquired execution or ownership proof");

    // Verify extended hooks: SetPositionInternal, SetMultiplePositions, SetState, SCOBoost & dock_status switches!
    {
      const edtrace::AkTransform listener{{0,0,1},{0,1,0},{10,0,0}};
      Check(call_set_pos(1,&listener) == 1 && GetLastError() == 0x5656,"SetPositionInternal preserves result/LastError");
      const edtrace::AkTransform emitter{{0,0,1},{0,1,0},{14,0,3}};  // dx=4, dz=3 => d=5, azimuth=+0.8
      Check(call_set_pos(777,&emitter) == 1,"emitter position cached");
      PostEvent(4286220660u,777);
      Check(std::fabs(last_post_distance - 5.0f) < 1e-4f && std::fabs(last_post_azimuth - 0.8f) < 1e-4f,
            "PostEvent carries lock-free 3D SpatialCache distance and azimuth");
      const edtrace::AkTransform multi[2] = {{{0,0,1},{0,1,0},{50,0,0}}, {{0,0,1},{0,1,0},{12,0,0}}};
      Check(call_set_multi_pos(778,multi,2,1) == 1 && GetLastError() == 0x6767,"SetMultiplePositions preserves result/LastError");
      PostEvent(4286220660u,778);
      Check(std::fabs(last_post_distance - 2.0f) < 1e-4f,"SetMultiplePositions selects nearest emitter to listener 1");
      Check(call_unregister(777) == 1,"Unregister clears spatial cache entry");
      PostEvent(4286220660u,777);
      Check(last_post_distance < 0.0f,"unregistered emitter has no stale spatial distance");
      for (int i = 0; i < 500; ++i) Check(call_set_pos(779,&emitter) == 1,"high-rate position update succeeds");
      Check(edtrace::GetOnFootRuntimeStats().dropped == 0,"high-rate SetPosition calls never overflow the discrete queue");
      Check(call_set_state(3238956108u,1527466781u) == 1 && GetLastError() == 0x7878,"SetState preserves result/LastError");
      Check(consumed_states == 1 && last_state_group == 3238956108u && last_state_value == 1527466781u,
            "forwarded player_location state reaches consumer");
      Check(call_set_state(999999999u,1u) == 1 && consumed_states == 1,"unmapped global state stays filtered");
      Check(call_switch(1615599055u,2077084437u,778) == 1 && consumed_switches == 1 &&
            last_switch_group == 1615599055u && last_switch_value == 2077084437u,
            "SCOBoost switch reaches consumer");
      Check(call_switch(1685058861u,2742168187u,778) == 1 && consumed_switches == 2 &&
            last_switch_group == 1685058861u && last_switch_value == 2742168187u,
            "dock_status switch reaches consumer");
      const auto before_params = consumed_parameters;
      Parameter(1582950663u,0.65f,std::numeric_limits<U64>::max());
      Check(consumed_parameters == before_params + 1,"global Supercruise_SCOInterference RTPC reaches consumer");
      Parameter(4196473400u,4.0f,778);
      Check(consumed_parameters == before_params + 2,"wheelsOnGround_selfVehicle RTPC reaches consumer");
      // Unused Humanoid_speed (2410709172) must NOT be forwarded into the live queue.
      Parameter(2410709172u,5.5f,778);
      Check(consumed_parameters == before_params + 2,"unused Humanoid_speed RTPC is not forwarded to live consumer");
      const auto ext_stats = edtrace::GetOnFootEventTraceStats();
      Check(ext_stats.position_calls == 503 && ext_stats.state_calls == 2,"extended hook counters track calls accurately");

      // Verify lock-free pull camera/menu mute bitmask across all 4 state groups
      // (GUI_StationMenu, GUI_CarrierManagement, AvatarEditor, CameraMode),
      // overlapping bitmask isolation, and session/death failsafes!
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(true) == ERROR_SUCCESS,
            "enabling camera mute tracking failed");
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=ShipYard enables mute");
      Check(call_set_state(4275619030u, 482765745u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "GUI_StationMenu=Services disables mute");
      Check(call_set_state(4275619030u, 2788831924u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=OutFitting enables mute");
      Check(call_set_state(4275619030u, 2099012289u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "GUI_StationMenu=Services_Damaged keeps damaged station effects unmuted");
      Check(call_set_state(4275619030u, 1776654749u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=FleetCarrier_Livery enables mute");
      Check(call_set_state(4275619030u, 2112398805u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "GUI_StationMenu=FleetCarrier_Management clears mute");
      Check(call_set_state(4275619030u, 1326657900u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=EngineersWorkshop_Home enables mute");
      Check(call_set_state(4275619030u, 1783646919u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=EngineersWorkshop_Browse keeps mute");
      Check(call_set_state(4275619030u, 3910977413u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "GUI_StationMenu=EngineersWorkshop_Results keeps mute");
      Check(call_set_state(4275619030u, 3626256742u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "GUI_StationMenu=_NoStationMenu clears mute");
      // Carrier 3D view vs static view
      Check(call_set_state(545900802u, 2753618539u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u << 1),
            "GUI_CarrierManagement=On_3dView enables mute");
      Check(call_set_state(545900802u, 3131967384u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "GUI_CarrierManagement=On_StaticView clears mute");
      // Holo-Me AvatarEditor overlapping with ShipYard
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard enables station-menu mute bit");
      Check(call_set_state(2327735549u, 1845389165u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u | (1u << 2)),
            "AvatarEditor=Body sets independent mute bit");
      Check(call_set_state(2327735549u, 930712164u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "closing AvatarEditor keeps ShipYard mute active");
      Check(call_set_state(4275619030u, 3626256742u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "closing ShipYard finally unmutes once all bits are clear");
      Check(call_set_state(2327735549u, 2338792953u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u << 2),
            "AvatarEditor=Shoulder enables mute");
      Check(call_set_state(2327735549u, 930712164u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "AvatarEditor=Off clears mute");
      // External Vanity camera vs gameplay exterior cameras + outside_station preservation
      Check(call_set_state(1112732945u, 401894465u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "CameraMode=External_Turret stays unmuted");
      Check(call_set_state(1112732945u, 62368970u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "CameraMode=External_Gunner stays unmuted");
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard sets station-menu bit before vanity overlap");
      Check(call_set_state(1112732945u, 893736375u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u | (1u << 3)),
            "CameraMode=External_VanityGUIHidden sets vanity bit");
      Check(call_set_state(3238956108u, 1639163599u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u << 3),
            "player_location=outside_station clears ShipYard bit but preserves External_Vanity mute");
      Check(call_set_state(1112732945u, 3253018038u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "CameraMode=Internal_Seat clears vanity bit (ShipYard was already cleared by outside_station)");
      // Session/load/death failsafes
      Check(call_set_state(1112732945u, 1256264639u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u << 3),
            "CameraMode=External_VanityGUIVisible enables mute");
      Check(call_set_state(1340660066u, 198343527u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "PlayerVesselShutdown=ShutDown failsafe clears all mute bits");
      Check(call_set_state(1112732945u, 1256264639u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == (1u << 3),
            "re-arm External_Vanity before death failsafe");
      Check(call_set_state(1141615480u, 779278001u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "OnFootDeath=Death failsafe clears vanity mute bit");
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard before GameTransition/Dead failsafes");
      Check(call_set_state(3677675732u, 1802050790u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "MainGameflow=GameTransition clears stale mute");
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard before Dead failsafe");
      Check(call_set_state(3677675732u, 2044049779u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "MainGameflow=Dead clears stale mute");
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard before Dead_CQC failsafe");
      Check(call_set_state(3677675732u, 1393337765u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "MainGameflow=Dead_CQC clears stale mute");
      Check(call_set_state(0u, 2083421123u) == 2 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "failed SetState (result != 1) does not mutate camera mute mask");
      // While consumer is attached, SetState remains hooked so disabling camera
      // mute retention does NOT lose Wwise's latched menu state (allowing live
      // MuteMenuCameras 1->0->1 toggles in ShipYard without waiting for a new SetState).
      Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "ShipYard latched before camera-mute retention toggle");
      Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(false) == ERROR_SUCCESS &&
            edtrace::OnFootEventTraceCameraMuteMask() == 1u,
            "with SetState still hooked, shadow mute mask preserves live latched ShipYard state");
      Check(call_set_state(4275619030u, 3626256742u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
            "leaving ShipYard while retention flag is false still clears shadow mute mask");

      // Verify lock-free settings/pause-exit epoch transitions for immediate .binds refresh
      const auto base_epoch = edtrace::OnFootEventTraceSettingsExitEpoch();
      Check(call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch,
            "MainGameflow=Game without prior Pause/Menu does not bump settings exit epoch");
      Check(call_set_state(3677675732u, 3092587493u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch,
            "MainGameflow=Pause arms settings exit epoch without firing early");
      Check(call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch + 1u,
            "MainGameflow Pause -> Game bumps settings exit epoch");
      Check(call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch + 1u,
            "duplicate MainGameflow=Game does not double-bump settings exit epoch");
      Check(call_set_state(3677675732u, 1193991715u) == 1 &&
                call_set_state(3677675732u, 3092587493u) == 1 &&
                call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch + 2u,
            "MainGameflow Pause_PrePause -> Pause -> Game bumps settings exit epoch once");
      Check(call_set_state(3677675732u, 2607556080u) == 1 &&
                call_set_state(3677675732u, 1802050790u) == 1 &&
                call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch + 3u,
            "MainGameflow Menu -> GameTransition -> Game bumps settings exit epoch once");
      Check(call_set_state(0u, 3092587493u) == 2 &&
                call_set_state(3677675732u, 702482391u) == 1 &&
                edtrace::OnFootEventTraceSettingsExitEpoch() == base_epoch + 3u,
            "failed SetState (result != 1) does not arm settings exit epoch");
    }

    for (int i = 0; i < 2200; ++i) PostEvent(123456789u);
    Check(edtrace::GetOnFootRuntimeStats().dropped == 0,"unmapped audio cannot exhaust the ship-only queue");
    fixture_time = 100;
    Check(call_register(42) == 1,"owned ship hardpoint registration failed");
    Parameter(1497268741u,1.0f);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    fixture_time = 150;
    change_focus_during_post = true;
    PostEvent(4054225129u);
    change_focus_during_post = false;
    edtrace::TickOnFootFeedback(false,160,{},true);
    Check(!edtrace::HapticNonzero(output),"late post from before focus loss reactivated ship output");
    fixture_time = 200;
    PostEvent(4054225129u);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    Check(output.low == .15f && output.high == .25f,"fresh owned post did not reach the real ship policy");
    fixture_time = 240;
    use_prior_activity = true;
    PostEvent(3037970380u);
    use_prior_activity = false;
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    Check(!edtrace::HapticNonzero(output),"a successful release must clear a matching hold across focus epochs");
    fixture_time = 300;
    PostEvent(4054225129u);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    Check(edtrace::HapticNonzero(output),"beam starts before direct action checks");
    fixture_time = 420;
    BeamAction(1,31337,3500);
    BeamAction(0,31338,3500);
    BeamAction(0,31337,-1);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    Check(edtrace::HapticNonzero(output),"other instances, pauses, and rejected actions leave the beam active");
    fixture_time = 460;
    BeamAction(0,31337,3500);
    edtrace::TickOnFootFeedback(false,fixture_time,{},true);
    Check(!edtrace::HapticNonzero(output),"a direct Stop clears beam feedback immediately even with a long audio fade");
    fixture_time = 500;
    PostEvent(252839122u);
    edtrace::TickOnFootFeedback(false,525,{},true);
    const auto ship_motion = edtrace::GetOnFootRuntimeStats();
    Check(ship_motion.ship_motion_posts == 1 && observed_ship_motion == 1472761002u &&
          observed_ship_object == 42 && !edtrace::HapticNonzero(output),
          "captured railgun cue dispatches only authored Motion through the gameplay worker");
    edtrace::SetShipWeaponFeedbackStrength(0);
    fixture_time = 600;
    PostEvent(2249258127u);
    edtrace::TickOnFootFeedback(false,625,{},true);
    edtrace::SetShipWeaponFeedbackStrength(1);
    edtrace::TickOnFootFeedback(false,645,{},true);
    Check(edtrace::GetOnFootRuntimeStats().ship_motion_posts == 1,
          "strength zero discards the cue without dispatching on re-enable");
    edtrace::SetShipWeaponFeedbackStrength(0);
    edtrace::OnFootInput delayed{edtrace::OnFootInputKind::Post,42,700,252839122u,0,31337};
    delayed.ship = edtrace::BeginShipWeaponInput(delayed.kind,42,delayed.id);
    edtrace::SetShipWeaponFeedbackStrength(1);
    edtrace::QueueOnFootInput(delayed);
    edtrace::TickOnFootFeedback(false,725,{},true);
    Check(edtrace::GetOnFootRuntimeStats().ship_motion_posts == 1,
          "a firing result admitted at zero strength cannot revive on re-enable");
    replace_during_motion = true;
    fixture_time = 800;
    PostEvent(252839122u);
    edtrace::TickOnFootFeedback(false,825,{},true);
    const auto reentered = edtrace::GetOnFootRuntimeStats();
    Check(reentered.ship_motion_posts == 1 && reentered.ship_motion_rejected == 1 &&
          !motion_native_active,
          "native post reentrancy can publish lifecycle changes and cancels its own stale correction");
    replace_during_motion = false;
    fixture_time = 1000;
    call_register(42);
    Parameter(1497268741u,1);
    call_register(43);
    Parameter(1497268741u,1,43);
    edtrace::TickOnFootFeedback(false,1000,{},true);
    fixture_time = 1100;
    PostEvent(252839122u);
    fixture_time = 1101;
    PostEvent(2249258127u,43);
    const auto before_native_calls = motion_native_calls;
    overflow_during_motion = true;
    edtrace::TickOnFootFeedback(false,1125,{},true);
    const auto overflowed = edtrace::GetOnFootRuntimeStats();
    Check(overflowed.faulted && overflowed.ship_motion_posts == 1 &&
          overflowed.ship_motion_rejected == 3 && motion_native_calls == before_native_calls + 1 &&
          !motion_native_active && !edtrace::HapticNonzero(output),
          "publication failure cancels the accepted post and prevents the next native dispatch");
    failed_cancels = 1;
    Check(!edtrace::StopOnFootFeedback(), "shutdown reports native stops that still need service");
    Check(edtrace::StopOnFootFeedback(), "a subsequent shutdown service can complete native cancellation");
    const std::wstring completed_directory = std::wstring(argv[1]) + L"\\complete";
    Check(CreateDirectoryW(completed_directory.c_str(), nullptr), "completed recording has its own fixture directory");
    Check(edtrace::StartOnFootEventRecording(completed_directory.c_str()) == ERROR_SUCCESS,
          "a second support recording starts after the deadline of the first");
    PostEvent(1851848329u);
    Check(edtrace::StopOnFootEventTrace(), "support recording closes on request");
    const auto complete = ReadRecording(completed_directory.c_str());
    const std::string begin_key = "\"capture_start_qpc\":";
    const auto begin_field = complete.find(begin_key), end_field = complete.find(end_key);
    Check(begin_field != std::string::npos && end_field != std::string::npos, "completed recording records its covered interval");
    const auto begin = std::stoll(complete.substr(begin_field + begin_key.size()));
    const auto end = std::stoll(complete.substr(end_field + end_key.size()));
    const auto event = complete.find("\"event_id\":1851848329,");
    Check(event != std::string::npos, "completed recording includes the owned post");
    const std::string post_key = "\"end_qpc\":";
    const auto post_end = complete.find(post_key,complete.rfind('\n',event) + 1);
    Check(post_end < event, "queue post records its own timing");
    const auto completed_post = std::stoll(complete.substr(post_end + post_key.size()));
    Check(begin > 0 && begin <= completed_post && completed_post <= end,
          "completed recording reports an interval that includes the observed post");
    edtrace::ClearOnFootEventConsumer(); Check(edtrace::StopOnFootEventTrace(),"final hook shutdown failed");
    // M2: After a capture-only trace stops (hooks disabled while started==true),
    // AttachOnFootEventConsumer must re-enable base+extended+discovery hooks and resume live forwarding.
    Check(edtrace::GetOnFootEventTraceStats().hook_mask == 0, "hooks disabled before live consumer re-attach");
    const U32 ignored_while_disabled = call_get_id("Firing_Hpt_FSDDestabiliser_Fixed_Small_lod0");
    Check(!edtrace::ShipWeaponHaptics::Observes(edtrace::OnFootInputKind::Post, ignored_while_disabled),
          "disabled GetIDFromString hook must not observe calls before re-attach");
    Check(edtrace::AttachOnFootEventConsumer(&Consume) == ERROR_SUCCESS,
          "AttachOnFootEventConsumer failed after capture stop");
    const DWORD reattached_mask = edtrace::GetOnFootEventTraceStats().hook_mask;
    Check((reattached_mask & 0x3DFu) == 0x3DFu,
          "AttachOnFootEventConsumer did not re-enable base, extended, and GetIDFromString hooks");
    const U32 discovered_after_reattach = call_get_id("Firing_Hpt_FSDDestabiliser_Fixed_Small_lod0");
    Check(discovered_after_reattach == ignored_while_disabled &&
          edtrace::ShipWeaponHaptics::Observes(edtrace::OnFootInputKind::Post, discovered_after_reattach),
          "re-attached GetIDFromString hook did not resume dynamic cue discovery");
    const std::size_t consumed_before_reattach = consumed;
    PostEvent(1851848329u);
    Check(consumed == consumed_before_reattach + 1,
          "AttachOnFootEventConsumer did not forward live post after re-enabling hooks");
    edtrace::ClearOnFootEventConsumer();
    Check(edtrace::StopOnFootEventTrace() && edtrace::GetOnFootEventTraceStats().hook_mask == 0,
          "shutdown before recording re-arm failed");
    const std::wstring rearm_directory = std::wstring(argv[1]) + L"\\rearm";
    Check(CreateDirectoryW(rearm_directory.c_str(), nullptr), "re-arm recording directory creation failed");
    Check(edtrace::StartOnFootEventRecording(rearm_directory.c_str()) == ERROR_SUCCESS,
          "StartOnFootEventRecording failed after consumer detach");
    Check((edtrace::GetOnFootEventTraceStats().hook_mask & 0x3DFu) == 0x3DFu,
          "StartOnFootEventRecording did not re-enable base, extended, and GetIDFromString hooks");
    const U32 discovered_after_rearm = call_get_id("ManifestScanNeutraliser_Active_b");
    Check(discovered_after_rearm != 0 &&
          edtrace::ShipWeaponHaptics::Observes(edtrace::OnFootInputKind::Post, discovered_after_rearm),
          "re-armed recording did not restore GetIDFromString dynamic discovery");
    Check(edtrace::StopOnFootEventTrace() && edtrace::GetOnFootEventTraceStats().hook_mask == 0,
          "re-armed recording shutdown failed");
    Check(edtrace::AttachOnFootEventConsumer(&Consume) == ERROR_SUCCESS,
          "re-attach before camera mute retention check failed");
    edtrace::ClearOnFootEventConsumer();
    Check(edtrace::OnFootEventTraceSetCameraMuteEnabled(true) == ERROR_SUCCESS,
          "re-enabling camera mute before consumer stop failed");
    Check(edtrace::StopOnFootEventTrace(), "stop with camera mute active failed");
    Check(edtrace::GetOnFootEventTraceStats().hook_mask == (1u << 8),
          "camera mute must retain only the SetState hook when consumer is detached");
    Check(call_set_state(4275619030u, 2083421123u) == 1 && edtrace::OnFootEventTraceCameraMuteMask() == 1u,
          "retained SetState hook still tracks ShipYard in native-only mode");
    edtrace::OnFootEventTraceSetCameraMuteEnabled(false);
    Check(edtrace::GetOnFootEventTraceStats().hook_mask == 0 && edtrace::OnFootEventTraceCameraMuteMask() == 0u,
          "disabling camera mute clears mask and disables retained SetState hook");
    Check(edtrace::StopOnFootEventTrace(), "final hook shutdown after consumer re-attach failed");
    Check(edtrace::GetOnFootEventTraceStats().hook_mask == 0, "hooks stayed enabled after second shutdown");
    edtrace::ResetDynamicShipCueRegistry();
    Check(VerificationResult("PASS"),"result file failed"); std::puts("PASS bounded native impact recording and forwarding"); return 0;
  } catch (const std::exception& error) {
    edtrace::ClearOnFootEventConsumer();
    edtrace::OnFootEventTraceSetCameraMuteEnabled(false);
    edtrace::StopOnFootEventTrace();
    VerificationResult(std::string("FAIL ")+error.what()); std::fprintf(stderr,"FAIL %s\n",error.what()); return 1;
  }
}
