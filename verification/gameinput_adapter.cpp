#include "edtrace/gameinput_output.hpp"
#include <GameInput.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

// The real SDK interfaces are the only mocked seam. No production helper or
// cache is replaced, and this process never loads the Microsoft runtime or
// calls a hardware backend.
namespace gi = GameInput::v4;
namespace {
unsigned unexpected_calls = 0;
void Check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
bool WriteResult(const wchar_t* path, const std::string& value) noexcept {
  HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD count = 0;
  const bool ok = WriteFile(file, value.data(), static_cast<DWORD>(value.size()), &count, nullptr) && count == value.size();
  CloseHandle(file);
  return ok;
}

class Device final : public gi::IGameInputDevice {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0;
  bool connected = true, index_valid = true;
  std::uint32_t index = 0;
  std::uint16_t vendor = 0x28de, product = 0x11ff;
  gi::GameInputRumbleMotors motors = static_cast<gi::GameInputRumbleMotors>(3);
  std::array<gi::GameInputRumbleParams, 64> writes{};
  unsigned write_count = 0;
  const char* path = "";
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** result) override {
    ++unexpected_calls; *result = nullptr; return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  bool STDMETHODCALLTYPE IsConnected() override { return connected; }
  bool STDMETHODCALLTYPE GetXInputDeviceIndex(std::uint32_t* value) override {
    // Reporting connection and slot separately also exercises a stale slot
    // report during disconnect: both public predicates must be checked.
    *value = index_valid ? index : 0;
    return index_valid;
  }
  gi::GameInputRumbleMotors STDMETHODCALLTYPE GetSupportedRumbleMotors() override { return motors; }
  void STDMETHODCALLTYPE SetRumbleState(const gi::GameInputRumbleParams* value) override {
    Check(write_count < writes.size(), "fixture output capacity");
    writes[write_count++] = value ? *value : gi::GameInputRumbleParams{};
  }
  const gi::GameInputRumbleParams& Last() const {
    Check(write_count != 0, "controller has an observed output");
    return writes[write_count - 1];
  }

  // Every unrelated SDK operation is observable as a forbidden call. These
  // implementations exist only to satisfy the actual v4 pure interfaces.
#define UNUSED_VALUE(type, method) type STDMETHODCALLTYPE method() override { ++unexpected_calls; return {}; }
#define UNUSED_INFO(type, method) bool STDMETHODCALLTYPE method(type*) override { ++unexpected_calls; return false; }
#define UNUSED_ARRAY(type, method) std::uint32_t STDMETHODCALLTYPE method(std::uint32_t, type*) override { ++unexpected_calls; return 0; }
  std::uint16_t STDMETHODCALLTYPE GetVendorId() override { return vendor; }
  std::uint16_t STDMETHODCALLTYPE GetProductId() override { return product; }
  UNUSED_VALUE(std::uint16_t, GetRevisionNumber)
  void STDMETHODCALLTYPE GetUsage(gi::GameInputUsage*) override { ++unexpected_calls; }
  void STDMETHODCALLTYPE GetHardwareVersion(gi::GameInputVersion*) override { ++unexpected_calls; }
  void STDMETHODCALLTYPE GetFirmwareVersion(gi::GameInputVersion*) override { ++unexpected_calls; }
  void STDMETHODCALLTYPE GetDeviceId(APP_LOCAL_DEVICE_ID*) override { ++unexpected_calls; }
  void STDMETHODCALLTYPE GetDeviceRootId(APP_LOCAL_DEVICE_ID*) override { ++unexpected_calls; }
  UNUSED_VALUE(gi::GameInputDeviceFamily, GetDeviceFamily)
  UNUSED_VALUE(gi::GameInputKind, GetSupportedInput)
  UNUSED_VALUE(gi::GameInputSystemButtons, GetSupportedSystemButtons)
  UNUSED_VALUE(gi::GameInputLightingGroups, GetSupportedLightingGroups)
  std::uint32_t STDMETHODCALLTYPE GetSupportedLightingGroupSize(gi::GameInputLightingGroups) override { ++unexpected_calls; return 0; }
  void STDMETHODCALLTYPE GetContainerId(GUID*) override { ++unexpected_calls; }
  UNUSED_ARRAY(char, GetDisplayName)
  std::uint32_t STDMETHODCALLTYPE GetPnpPath(std::uint32_t capacity, char* buffer) override {
    const auto size = static_cast<std::uint32_t>(std::strlen(path) + 1);
    if (capacity >= size) std::memcpy(buffer, path, size);
    return size;
  }
  UNUSED_INFO(gi::GameInputKeyboardInfo, GetKeyboardInfo)
  UNUSED_INFO(gi::GameInputMouseInfo, GetMouseInfo)
  UNUSED_INFO(gi::GameInputSensorsInfo, GetSensorsInfo)
  UNUSED_VALUE(std::uint32_t, GetControllerAxisCount)
  UNUSED_ARRAY(gi::GameInputLabel, GetControllerAxisLabels)
  UNUSED_VALUE(std::uint32_t, GetControllerButtonCount)
  UNUSED_ARRAY(gi::GameInputLabel, GetControllerButtonLabels)
  UNUSED_VALUE(std::uint32_t, GetControllerSwitchCount)
  UNUSED_ARRAY(gi::GameInputControllerSwitchInfo, GetControllerSwitchInfo)
  UNUSED_INFO(gi::GameInputArcadeStickInfo, GetArcadeStickInfo)
  UNUSED_INFO(gi::GameInputFlightStickInfo, GetFlightStickInfo)
  UNUSED_INFO(gi::GameInputGamepadInfo, GetGamepadInfo)
  UNUSED_INFO(gi::GameInputRacingWheelInfo, GetRacingWheelInfo)
  UNUSED_VALUE(std::uint32_t, GetForceFeedbackMotorCount)
  UNUSED_ARRAY(gi::GameInputForceFeedbackMotorInfo, GetForceFeedbackMotorInfo)
  UNUSED_VALUE(std::uint32_t, GetInputReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetInputReportInfo)
  UNUSED_VALUE(std::uint32_t, GetOutputReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetOutputReportInfo)
  UNUSED_VALUE(std::uint32_t, GetFeatureReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetFeatureReportInfo)
  HRESULT STDMETHODCALLTYPE GetHapticInfo(gi::GameInputHapticInfo*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateForceFeedbackEffect(std::uint32_t, const gi::GameInputForceFeedbackParams*, gi::IGameInputForceFeedbackEffect**) override { ++unexpected_calls; return E_NOTIMPL; }
  bool STDMETHODCALLTYPE IsForceFeedbackMotorPoweredOn(std::uint32_t) override { ++unexpected_calls; return false; }
  void STDMETHODCALLTYPE SetForceFeedbackMotorGain(std::uint32_t, float) override { ++unexpected_calls; }
  HRESULT STDMETHODCALLTYPE DirectInputEscape(std::uint32_t, const void*, std::uint32_t, void*, std::uint32_t, std::uint32_t*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateInputMapper(gi::IGameInputMapper**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetExtraAxisCount(gi::GameInputKind, std::uint32_t*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetExtraButtonCount(gi::GameInputKind, std::uint32_t*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetExtraAxisIndexes(gi::GameInputKind, std::uint32_t, std::uint8_t*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetExtraButtonIndexes(gi::GameInputKind, std::uint32_t, std::uint8_t*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateRawDeviceReport(std::uint32_t, gi::GameInputRawDeviceReportKind, gi::IGameInputRawDeviceReport**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetRawDeviceFeature(std::uint32_t, gi::IGameInputRawDeviceReport**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetRawDeviceFeature(gi::IGameInputRawDeviceReport*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SendRawDeviceOutput(gi::IGameInputRawDeviceReport*) override { ++unexpected_calls; return E_NOTIMPL; }
  void STDMETHODCALLTYPE SetLightingColor(gi::GameInputColor, gi::GameInputLightingGroups, std::uint32_t) override { ++unexpected_calls; }
  void STDMETHODCALLTYPE ApplyLightingColors() override { ++unexpected_calls; }
  void STDMETHODCALLTYPE ApplyLightingSystemDefault() override { ++unexpected_calls; }
  UNUSED_VALUE(std::uint32_t, GetTouchSurfaceCount)
  HRESULT STDMETHODCALLTYPE GetTouchSurfaceInfo(std::uint32_t, gi::GameInputTouchSurfaceInfo*) override { ++unexpected_calls; return E_NOTIMPL; }
#undef UNUSED_VALUE
#undef UNUSED_INFO
#undef UNUSED_ARRAY
};

class Runtime final : public gi::IGameInput {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0, registrations = 0, unregistrations = 0;
  bool gamepad_only = false, shutdown_callback_completed = false;
  gi::GameInputDeviceCallback callback = nullptr;
  void* context = nullptr;
  Device* shutdown_device = nullptr;
  static constexpr gi::GameInputCallbackToken expected_token = 0x4433;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** value) override { ++unexpected_calls; *value = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  HRESULT STDMETHODCALLTYPE RegisterDeviceCallback(gi::IGameInputDevice* device, gi::GameInputKind kind, void* value,
      gi::GameInputDeviceCallback function, gi::GameInputCallbackToken* result) override {
    ++registrations;
    gamepad_only = device == nullptr && kind == gi::GameInputKindGamepad;
    context = value; callback = function; *result = expected_token; return S_OK;
  }
  bool STDMETHODCALLTYPE UnregisterCallback(gi::GameInputCallbackToken value) override {
    ++unregistrations;
    Check(value == expected_token, "the registered callback is unregistered");
    // A boundary-controlled in-flight callback completes during unregister.
    // This deadlocks if the adapter waits while holding its cache lock.
    if (shutdown_device && callback) {
      Emit(gi::GameInputDeviceEventConnected, *shutdown_device);
      shutdown_callback_completed = true;
    }
    callback = nullptr;
    return true;
  }
  void Emit(gi::GameInputDeviceEvent event, Device& device) {
    Check(callback != nullptr, "callback remains registered for device events");
    callback(expected_token, context, event, &device);
  }
  std::uint64_t STDMETHODCALLTYPE GetCurrentTimestamp() override { ++unexpected_calls; return 0; }
  HRESULT STDMETHODCALLTYPE GetCurrentReading(gi::GameInputKind, gi::IGameInputDevice*, gi::IGameInputReading**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetNextReading(gi::IGameInputReading*, gi::GameInputKind, gi::IGameInputDevice*, gi::IGameInputReading**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetPreviousReading(gi::IGameInputReading*, gi::GameInputKind, gi::IGameInputDevice*, gi::IGameInputReading**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE RegisterReadingCallback(gi::IGameInputDevice*, gi::GameInputKind, void*, gi::GameInputReadingCallback, gi::GameInputCallbackToken*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateDispatcher(gi::IGameInputDispatcher**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE FindDeviceFromId(const APP_LOCAL_DEVICE_ID*, gi::IGameInputDevice**) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE FindDeviceFromPlatformString(LPCWSTR, gi::IGameInputDevice**) override { ++unexpected_calls; return E_NOTIMPL; }
  void STDMETHODCALLTYPE EnableBackgroundInput(bool) override { ++unexpected_calls; }
  HRESULT STDMETHODCALLTYPE CreateAggregateDevice(gi::GameInputKind, APP_LOCAL_DEVICE_ID*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE DisableAggregateDevice(const APP_LOCAL_DEVICE_ID*) override { ++unexpected_calls; return E_NOTIMPL; }
};

Runtime runtime;
unsigned factory_calls = 0;
bool factory_iid_matched = false;
HRESULT WINAPI Factory(REFIID iid, void** result) {
  // Literal from the approved v4 ABI, independent of the SDK's IID constant
  // used by the production adapter.
  const GUID expected{0xf2daae4c, 0x4d21, 0x4250, {0x89, 0x53, 0x4f, 0x79, 0x1e, 0x62, 0x79, 0xab}};
  ++factory_calls;
  factory_iid_matched = std::memcmp(&iid, &expected, sizeof(expected)) == 0;
  *result = nullptr;
  if (!factory_iid_matched) return E_NOINTERFACE;
  runtime.AddRef(); *result = static_cast<gi::IGameInput*>(&runtime); return S_OK;
}
bool Zero(const gi::GameInputRumbleParams& value) {
  return value.lowFrequency == 0.0f && value.highFrequency == 0.0f &&
      value.leftTrigger == 0.0f && value.rightTrigger == 0.0f;
}
void Verify() {
  using S = edtrace::GameInputSubmission;
  const XINPUT_VIBRATION effect{65535, 32768}, zero{};
  Device a, b, late;
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback, "missing runtime preserves native output");
  Check(edtrace::GameInputOutputStartControlled(nullptr) == ERROR_PROC_NOT_FOUND, "missing factory is reported");
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback, "failed initialization preserves native output");
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS && factory_calls == 1 && factory_iid_matched,
      "exact v4 factory IID creates the runtime");
  Check(runtime.registrations == 1 && runtime.gamepad_only, "only gamepad device events are subscribed");
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback, "no matching device preserves native output");

  a.index_valid = false;
  runtime.Emit(gi::GameInputDeviceEventConnected, a);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && a.write_count == 0,
      "false slot result writing zero never selects a controller");
  a.index_valid = true; a.index = 1;
  runtime.Emit(gi::GameInputDeviceEventXInputIndexUpdated, a);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && a.write_count == 0,
      "a different XInput slot is not selected");
  a.index = 0; a.motors = gi::GameInputRumbleLowFrequency;
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && a.write_count == 0,
      "both main motors are required for output substitution");
  a.motors = static_cast<gi::GameInputRumbleMotors>(3); a.connected = false;
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && a.write_count == 0,
      "a disconnected device with a stale slot report is not selected");
  a.connected = true;
  runtime.Emit(gi::GameInputDeviceEventXInputIndexUpdated, a);
  runtime.Emit(gi::GameInputDeviceEventConnected, a);  // Duplicate event, same device.
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted && a.write_count == 1,
      "one connected slot-zero controller receives authored rumble");
  const auto grip_route = edtrace::GameInputOutputGetRoutingSnapshot().devices.front();
  Check(grip_route.connection != 0 && grip_route.vendor == 0x28de && grip_route.product == 0x11ff &&
        grip_route.xinput_slot == 0 && grip_route.motor_mask == 3 && grip_route.selected,
        "routing diagnostics identify the selected Steam virtual pad and its two motors");
  const auto& first = a.Last();
  Check(first.lowFrequency == 1.0f && first.highFrequency == 0.5000076295f &&
      first.leftTrigger == 0.0f && first.rightTrigger == 0.0f,
      "main motor words map to independent exact floats without trigger effects");
  Check(edtrace::GameInputOutputSubmit(0, zero) == S::Submitted && Zero(a.Last()),
      "authored zero reaches both main motors and clears triggers");
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
      a.Last().leftTrigger == 0 && a.Last().rightTrigger == 0,
      "unsupported trigger motors never receive emulated authored channels");
  Check(edtrace::GameInputOutputSubmit(0, zero, .5f, 1.0f) == S::Submitted &&
      a.Last().lowFrequency == .25f && a.Last().highFrequency == .5f &&
      a.Last().leftTrigger == 0 && a.Last().rightTrigger == 0,
      "a trigger-only cue supplies bounded grip rumble on a two-motor controller");
  a.motors = static_cast<gi::GameInputRumbleMotors>(7);
  Check(edtrace::GameInputOutputSubmit(0, zero, .75f, .5f) == S::Submitted &&
      a.Last().lowFrequency == 0 && a.Last().highFrequency == .25f &&
      a.Last().leftTrigger == .75f && a.Last().rightTrigger == 0,
      "an exposed trigger stays independent when the other trigger needs grip fallback");
  a.motors = static_cast<gi::GameInputRumbleMotors>(15);
  Check(edtrace::GameInputOutputGetRoutingSnapshot().devices.front().motor_mask == 15,
        "routing diagnostics report both triggers when the runtime exposes all four motors");
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
      a.Last().lowFrequency == 1 && a.Last().highFrequency == 0.5000076295f &&
      a.Last().leftTrigger == .25f && a.Last().rightTrigger == .75f,
      "four-motor GameInput receives original distinct authored trigger amplitudes");
  const auto before_trigger_only = edtrace::GameInputOutputGetStats().stops;
  Check(edtrace::GameInputOutputSubmit(0, zero, .125f, .5f) == S::Submitted &&
      a.Last().lowFrequency == 0 && a.Last().highFrequency == 0 &&
      a.Last().leftTrigger == .125f && a.Last().rightTrigger == .5f &&
      edtrace::GameInputOutputGetStats().stops == before_trigger_only,
      "trigger-only authored output is active vibration rather than a stop");
  Check(edtrace::GameInputOutputSubmit(0, zero) == S::Submitted && Zero(a.Last()),
      "a following native stop clears all four motors");
  a.motors = static_cast<gi::GameInputRumbleMotors>(3);
  const auto before_other_slot = a.write_count;
  Check(edtrace::GameInputOutputSubmit(1, effect) == S::NativeFallback && a.write_count == before_other_slot,
      "other controllers retain native output");
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted, "nonzero output precedes identity loss");
  runtime.Emit(gi::GameInputDeviceEventConnected, b);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && Zero(a.Last()) && b.write_count == 0,
      "ambiguous duplicate slots stop old output and preserve native fallback");
  a.motors = static_cast<gi::GameInputRumbleMotors>(15);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .5f) == S::NativeFallback && Zero(a.Last()) && b.write_count == 0,
      "four-motor capability does not break a tie between two slot-zero devices");
  b.motors = gi::GameInputRumbleNone;
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .5f) == S::NativeFallback && Zero(a.Last()) && b.write_count == 0,
      "a slot-zero device without rumble still makes the GameInput target ambiguous");
  b.motors = static_cast<gi::GameInputRumbleMotors>(15);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .5f) == S::NativeFallback && Zero(a.Last()) && b.write_count == 0,
      "two four-motor controllers on slot 0 remain ambiguous");
  a.motors = static_cast<gi::GameInputRumbleMotors>(3);
  b.motors = static_cast<gi::GameInputRumbleMotors>(3);
  b.index = 1;
  runtime.Emit(gi::GameInputDeviceEventXInputIndexUpdated, b);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted && !Zero(a.Last()),
      "slot update restores a unique controller without input reads");
  a.index = 1;
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && Zero(a.Last()),
      "submission revalidates a changed slot before forwarding");
  a.index = 0;
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted, "effect resumes after identity is restored");
  a.connected = false;
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && Zero(a.Last()),
      "disconnect stops stale selected output before another submission");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, a);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback, "disconnect event removes cached identity");
  a.connected = true;
  runtime.Emit(gi::GameInputDeviceEventConnected, a);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted, "reconnection can restore unique output");
  Check(edtrace::GameInputOutputGetRoutingSnapshot().devices.front().connection != grip_route.connection,
        "a reconnect has a new session-local connection number");
  edtrace::GameInputOutputPoll(true, false);
  Check(Zero(a.Last()) && edtrace::GameInputOutputSubmit(0, effect) == S::Quiet,
      "focus loss stops rumble and requests quiet output");
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted && !Zero(a.Last()),
      "restored focus permits fresh authored rumble");
  edtrace::GameInputOutputPoll(false, true);
  Check(Zero(a.Last()) && edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback,
      "disabling substitution stops the old backend and restores native output");

  runtime.Emit(gi::GameInputDeviceEventDisconnected, a);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, b);
  Device xbox, dualsense;
  xbox.vendor = 0x045e; xbox.product = 0x0b12; xbox.index = 3;
  xbox.motors = static_cast<gi::GameInputRumbleMotors>(15);
  dualsense.vendor = 0x054c; dualsense.product = 0x0ce6; dualsense.index_valid = false;
  runtime.Emit(gi::GameInputDeviceEventConnected, xbox);
  Check(!edtrace::GameInputOutputPoll(true, true, 8) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::NativeFallback && xbox.write_count == 0,
        "a sole nonprimary controller does not become Elite's output target");
  xbox.index = 0;
  Check(!edtrace::GameInputOutputPoll(true, true, 8) &&
        edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && xbox.write_count == 0,
        "a stale GameInput mapping does not override the live XInput slot mask");
  xbox.index = 3;
  runtime.Emit(gi::GameInputDeviceEventDisconnected, xbox);
  runtime.Emit(gi::GameInputDeviceEventConnected, dualsense);
  Check(!edtrace::GameInputOutputPoll(true, true, 0) &&
        edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && dualsense.write_count == 0,
        "a sole pad without a confirmed XInput mapping stays on native forwarding");
  dualsense.index_valid = true;
  runtime.Emit(gi::GameInputDeviceEventConnected, xbox);
  Check(edtrace::GameInputOutputPoll(true, true, 9) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        dualsense.Last().lowFrequency == 1 && dualsense.Last().highFrequency == 0.5000076295f &&
        dualsense.Last().leftTrigger == 0 && dualsense.Last().rightTrigger == 0 && xbox.write_count == 0,
        "the primary pad gets its grip output and the four-motor secondary pad stays quiet");
  xbox.index = 0; dualsense.index = 3;
  Check(edtrace::GameInputOutputPoll(true, true, 9) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        Zero(dualsense.Last()) && xbox.Last().leftTrigger == .25f && xbox.Last().rightTrigger == .75f,
        "a new primary stops old output and receives its advertised trigger channels");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, xbox);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, dualsense);
  runtime.Emit(gi::GameInputDeviceEventConnected, a);
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Submitted, "fresh effect is active before shutdown");
  runtime.shutdown_device = &late;
  edtrace::GameInputOutputStop();
  Check(Zero(a.Last()) && runtime.unregistrations == 1 && runtime.shutdown_callback_completed && runtime.callback == nullptr,
      "shutdown stops output and lets an in-flight callback complete before context release");
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
      a.references == 1 && a.adds == a.releases && b.references == 1 && b.adds == b.releases &&
      late.references == 1 && late.adds == late.releases,
      "runtime and all cached device references are balanced after shutdown");
  edtrace::GameInputOutputStop();
  edtrace::GameInputOutputPoll(true, true);
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::NativeFallback && runtime.unregistrations == 1,
      "stopped output cannot resume through a stale poll");
  Check(unexpected_calls == 0, "rumble forwarding never reads input or changes background aggregate raw input or system buttons");
}

void VerifySavedSelection() {
  using S = edtrace::GameInputSubmission;
  Device primary, steam_virtual, chosen, duplicate;
  primary.vendor = 0x045e; primary.product = 0x0b12; primary.path = "primary";
  steam_virtual.vendor = 0x28de; steam_virtual.product = 0x11ff; steam_virtual.path = "steam-virtual";
  steam_virtual.motors = static_cast<gi::GameInputRumbleMotors>(15);
  chosen.vendor = 0x045e; chosen.product = 0x0b22; chosen.path = "Target";
  chosen.index_valid = false;
  chosen.motors = static_cast<gi::GameInputRumbleMotors>(15);
  duplicate.vendor = 0x045e; duplicate.product = 0x0b22; duplicate.path = "target";
  edtrace::GameInputOutputConfigure("win:746172676574", L"");
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS, "saved-controller runtime starts");
  runtime.Emit(gi::GameInputDeviceEventConnected, primary);
  edtrace::GameInputOutputPoll(true, true, 1);
  const XINPUT_VIBRATION effect{65535, 0}, zero{};
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet && primary.write_count == 0 &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback,
        "a non-matching physical primary pad stays quiet while the saved pad is missing");

  // Preconditions on sole Steam virtual pad (slot 1, invalid slot, 0 slots, 1 motor).
  runtime.Emit(gi::GameInputDeviceEventDisconnected, primary);
  steam_virtual.index = 1;
  runtime.Emit(gi::GameInputDeviceEventConnected, steam_virtual);
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet && steam_virtual.write_count == 0,
        "Steam virtual pad on non-primary slot 1 is not used as fallback");
  steam_virtual.index = 0; steam_virtual.index_valid = false;
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback && steam_virtual.write_count == 0,
        "Steam virtual pad with invalid XInput slot is not used as fallback");
  steam_virtual.index_valid = true;
  Check(!edtrace::GameInputOutputPoll(true, true, 0) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback && steam_virtual.write_count == 0,
        "Steam virtual fallback requires connected slot 0 in live slot mask");
  steam_virtual.motors = gi::GameInputRumbleLowFrequency;
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback && steam_virtual.write_count == 0,
        "Steam virtual fallback requires both main grip motors");

  // 2-motor Steam virtual pad receives grip + trigger-to-grip fallback.
  steam_virtual.motors = static_cast<gi::GameInputRumbleMotors>(3);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, zero, .5f, 1.0f) == S::Submitted &&
        steam_virtual.Last().lowFrequency == .25f && steam_virtual.Last().highFrequency == .5f &&
        steam_virtual.Last().leftTrigger == 0.0f && steam_virtual.Last().rightTrigger == 0.0f,
        "2-motor sole Steam virtual pad receives trigger-to-grip fallback");

  // 4-motor sole Steam virtual pad on slot 0 receives all 4 channels.
  steam_virtual.motors = static_cast<gi::GameInputRumbleMotors>(15);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        steam_virtual.Last().lowFrequency == 1.0f && steam_virtual.Last().highFrequency == 0.0f &&
        steam_virtual.Last().leftTrigger == .25f && steam_virtual.Last().rightTrigger == .75f,
        "sole Steam Input virtual pad on slot 0 receives rumble when the saved Windows pad is hidden");

  // Focus loss stops rumble and clears steam_virtual_fallback.
  Check(!edtrace::GameInputOutputPoll(true, false, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet,
        "focus loss stops Steam virtual fallback and clears its routing flag");

  // Multiple active XInput slots disable the single-virtual-pad fallback.
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted,
        "Steam virtual fallback resumes on restored focus");
  Check(!edtrace::GameInputOutputPoll(true, true, 3) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet,
        "multiple active XInput slots keep Steam virtual fallback quiet");

  // Mid-frame Submit() revalidation: slot loss or second pad before Poll() detaches and clears flag.
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted,
        "Steam virtual fallback active before mid-frame slot change");
  steam_virtual.index = 1;
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        Zero(steam_virtual.Last()) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback,
        "mid-frame slot change on Steam virtual pad detaches and clears fallback flag");
  steam_virtual.index = 0;

  // Second physical pad disables fallback both mid-frame and on Poll().
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        !Zero(steam_virtual.Last()),
        "Steam virtual fallback resumes when only slot 0 is connected");
  runtime.Emit(gi::GameInputDeviceEventConnected, primary);
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()) && primary.write_count == 0,
        "a second visible pad mid-frame detaches Steam virtual fallback cleanly");
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback && primary.write_count == 0,
        "Poll confirms second visible pad disables Steam virtual fallback");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, primary);

  // Saved pad with 0 motors matches exactly and stays quiet without falling back to Steam virtual pad.
  chosen.motors = gi::GameInputRumbleNone;
  runtime.Emit(gi::GameInputDeviceEventConnected, chosen);
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet && chosen.write_count == 0,
        "an exact saved pad with zero motors stays quiet without Steam virtual fallback");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, chosen);
  chosen.motors = static_cast<gi::GameInputRumbleMotors>(15);

  // Exact saved pad preempts Steam virtual pad, and mid-frame disconnect of exact pad must NOT leave stale flag.
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        !Zero(steam_virtual.Last()),
        "Steam virtual fallback active before saved pad connects");
  runtime.Emit(gi::GameInputDeviceEventConnected, chosen);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        chosen.Last().lowFrequency == 1.0f && chosen.Last().highFrequency == 0.0f &&
        chosen.Last().leftTrigger == .25f && chosen.Last().rightTrigger == .75f,
        "an exact saved controller match preempts and stops Steam virtual fallback");
  chosen.connected = false;
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        Zero(chosen.Last()) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback,
        "mid-frame disconnect of saved pad detaches cleanly without leaving stale fallback flag");
  chosen.connected = true;
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted,
        "reconnected saved pad resumes exact routing");

  runtime.Emit(gi::GameInputDeviceEventDisconnected, steam_virtual);
  Check(edtrace::GameInputOutputPoll(true, true, 0) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        chosen.Last().lowFrequency == 1.0f && chosen.Last().highFrequency == 0.0f &&
        chosen.Last().leftTrigger == .25f && chosen.Last().rightTrigger == .75f && primary.write_count == 0,
        "the saved controller receives all reported motors even without an XInput slot");

  runtime.Emit(gi::GameInputDeviceEventConnected, duplicate);
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        Zero(chosen.Last()) && duplicate.write_count == 0,
        "ambiguous saved hardware IDs stop output without substituting another device");

  edtrace::GameInputOutputStop();
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
        primary.references == 1 && primary.adds == primary.releases &&
        steam_virtual.references == 1 && steam_virtual.adds == steam_virtual.releases &&
        chosen.references == 1 && chosen.adds == chosen.releases &&
        duplicate.references == 1 && duplicate.adds == duplicate.releases &&
        unexpected_calls == 0,
        "saved selection session leaves balanced COM references and zero unexpected calls");
}

void VerifyInvalidSavedSelection(const char* selection_id, const wchar_t* directory) {
  using S = edtrace::GameInputSubmission;
  Device steam_virtual;
  steam_virtual.vendor = 0x28de; steam_virtual.product = 0x11ff; steam_virtual.path = "steam-virtual";
  steam_virtual.motors = static_cast<gi::GameInputRumbleMotors>(15);
  edtrace::GameInputOutputConfigure(selection_id, directory);
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS, "non-Windows saved runtime starts");
  runtime.Emit(gi::GameInputDeviceEventConnected, steam_virtual);
  const XINPUT_VIBRATION effect{65535, 0};
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        steam_virtual.write_count == 0,
        "non-Windows or invalid saved controller ID never falls back to a Steam virtual pad");
  edtrace::GameInputOutputStop();
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
        steam_virtual.references == 1 && steam_virtual.adds == steam_virtual.releases &&
        unexpected_calls == 0,
        "non-Windows saved session leaves balanced COM references and zero unexpected calls");
}

// This is a process-deadlock backstop, not a timing expectation for production
// behavior. Normal checks depend only on synchronous controlled outcomes.
HANDLE finished = nullptr;
const wchar_t* result_path = nullptr;
DWORD WINAPI Watchdog(void*) {
  if (WaitForSingleObject(finished, 10000) == WAIT_TIMEOUT) {
    WriteResult(result_path, "FAIL: callback shutdown completes without deadlock");
    TerminateProcess(GetCurrentProcess(), 9);
  }
  return 0;
}
}

int wmain(int argc, wchar_t** argv) {
  HANDLE watchdog = nullptr;
  try {
    Check(argc == 2 || (argc == 3 && (std::wstring_view(argv[1]) == L"saved" ||
                                      std::wstring_view(argv[1]) == L"saved-invalid" ||
                                      std::wstring_view(argv[1]) == L"saved-linux")), "result-file argument");
    result_path = argv[argc - 1];
    finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Check(finished != nullptr, "watchdog completion event created");
    watchdog = CreateThread(nullptr, 0, Watchdog, nullptr, 0, nullptr);
    Check(watchdog != nullptr, "deadlock backstop created");
    if (argc == 3 && std::wstring_view(argv[1]) == L"saved") VerifySavedSelection();
    else if (argc == 3 && std::wstring_view(argv[1]) == L"saved-linux") VerifyInvalidSavedSelection("linux:746172676574", L"\"");
    else if (argc == 3) VerifyInvalidSavedSelection("invalid", L"");
    else Verify();
    SetEvent(finished);
    WaitForSingleObject(watchdog, INFINITE);
    CloseHandle(watchdog); CloseHandle(finished);
    Check(WriteResult(result_path, "PASS"), "result file written");
    std::puts("PASS GameInput adapter: v4 identity, output-only registration, unique slot, exact motor values, stops, focus, fallback and balanced callback shutdown");
    return 0;
  } catch (const std::exception& error) {
    if (finished) SetEvent(finished);
    if (watchdog) { WaitForSingleObject(watchdog, INFINITE); CloseHandle(watchdog); }
    if (finished) CloseHandle(finished);
    if (result_path) WriteResult(result_path, std::string("FAIL: ") + error.what());
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
