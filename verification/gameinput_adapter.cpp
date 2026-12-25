#include "edtrace/gameinput_output.hpp"
#include "edtrace/gameinput_controller_id.hpp"
#include <GameInput.h>
#include "edtrace/feedback_mix.hpp"
#include <array>
#include <cmath>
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

class FfbEffect final : public gi::IGameInputForceFeedbackEffect {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0;
  std::uint32_t motor = 0;
  float gain = 1.0f;
  gi::GameInputForceFeedbackParams params{};
  gi::GameInputFeedbackEffectState state = gi::GameInputFeedbackStopped;
  unsigned set_params_calls = 0, set_state_calls = 0, stop_calls = 0;
  bool reject_params = false, reject_params_while_running = false;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** result) override {
    ++unexpected_calls; *result = nullptr; return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  void STDMETHODCALLTYPE GetDevice(gi::IGameInputDevice** device) override { ++unexpected_calls; *device = nullptr; }
  std::uint32_t STDMETHODCALLTYPE GetMotorIndex() override { return motor; }
  float STDMETHODCALLTYPE GetGain() override { return gain; }
  void STDMETHODCALLTYPE SetGain(float value) override { gain = value; }
  void STDMETHODCALLTYPE GetParams(gi::GameInputForceFeedbackParams* out) override { *out = params; }
  bool STDMETHODCALLTYPE SetParams(const gi::GameInputForceFeedbackParams* value) override {
    ++set_params_calls;
    if (reject_params || (reject_params_while_running && state == gi::GameInputFeedbackRunning) || !value) return false;
    params = *value;
    return true;
  }
  gi::GameInputFeedbackEffectState STDMETHODCALLTYPE GetState() override { return state; }
  void STDMETHODCALLTYPE SetState(gi::GameInputFeedbackEffectState value) override {
    ++set_state_calls;
    state = value;
    if (value == gi::GameInputFeedbackStopped) ++stop_calls;
  }
};

class Device final : public gi::IGameInputDevice {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0;
  bool connected = true, index_valid = true;
  std::uint32_t index = 0;
  std::uint16_t vendor = 0x28de, product = 0x11ff;
  gi::GameInputKind supported_input = gi::GameInputKindGamepad;
  gi::GameInputRumbleMotors motors = static_cast<gi::GameInputRumbleMotors>(3);
  std::array<gi::GameInputRumbleParams, 64> writes{};
  unsigned write_count = 0;
  const char* path = "";
  std::uint32_t ffb_motor_count = 0;
  gi::GameInputForceFeedbackMotorInfo ffb_motor_info{};
  bool ffb_powered_on = true;
  unsigned max_ffb_effects = 2;
  std::array<FfbEffect, 8> ffb_effects{};
  unsigned ffb_created_count = 0;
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
  gi::GameInputKind STDMETHODCALLTYPE GetSupportedInput() override { return supported_input; }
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
  std::uint32_t STDMETHODCALLTYPE GetForceFeedbackMotorCount() override { return ffb_motor_count; }
  std::uint32_t STDMETHODCALLTYPE GetForceFeedbackMotorInfo(std::uint32_t count, gi::GameInputForceFeedbackMotorInfo* out) override {
    if (!ffb_motor_count || !count || !out) return 0;
    out[0] = ffb_motor_info;
    return 1;
  }
  UNUSED_VALUE(std::uint32_t, GetInputReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetInputReportInfo)
  UNUSED_VALUE(std::uint32_t, GetOutputReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetOutputReportInfo)
  UNUSED_VALUE(std::uint32_t, GetFeatureReportCount)
  UNUSED_ARRAY(gi::GameInputRawDeviceReportInfo, GetFeatureReportInfo)
  HRESULT STDMETHODCALLTYPE GetHapticInfo(gi::GameInputHapticInfo*) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateForceFeedbackEffect(std::uint32_t motorIndex, const gi::GameInputForceFeedbackParams* params, gi::IGameInputForceFeedbackEffect** effect) override {
    *effect = nullptr;
    if (!ffb_motor_count || motorIndex >= ffb_motor_count || !params) return E_INVALIDARG;
    unsigned live = 0;
    for (unsigned i = 0; i < ffb_created_count; ++i) {
      if (ffb_effects[i].references > 1) ++live;
    }
    if (live >= max_ffb_effects || ffb_created_count >= ffb_effects.size()) return E_OUTOFMEMORY;
    auto& slot = ffb_effects[ffb_created_count++];
    slot.motor = motorIndex;
    slot.params = *params;
    slot.state = gi::GameInputFeedbackStopped;
    slot.AddRef();
    *effect = &slot;
    return S_OK;
  }
  bool STDMETHODCALLTYPE IsForceFeedbackMotorPoweredOn(std::uint32_t motorIndex) override {
    return motorIndex < ffb_motor_count && ffb_powered_on;
  }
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
    const auto forbidden = static_cast<std::uint32_t>(
        gi::GameInputKindKeyboard | gi::GameInputKindMouse | gi::GameInputKindTouch |
        gi::GameInputKindSensors | gi::GameInputKindRawDeviceReport | gi::GameInputKindSystemButton);
    gamepad_only = device == nullptr && kind == edtrace::kGameInputControllerKinds &&
                   (static_cast<std::uint32_t>(kind) & forbidden) == 0;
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
bool mock_vr_focused = false;
bool MockVrFocused() noexcept { return mock_vr_focused; }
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
  Check(runtime.registrations == 1 && runtime.gamepad_only,
        "only output-capable game controller kinds are subscribed and keyboard/mouse/raw/sensors are excluded");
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
  mock_vr_focused = false;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  Check(!edtrace::GameInputOutputPoll(true, false) && !edtrace::GameInputOutputGetStats().foreground &&
        edtrace::GameInputOutputSubmit(0, effect) == S::Quiet,
        "unfocused desktop and unfocused VR keep gamepad output quiet");
  mock_vr_focused = true;
  Check(edtrace::GameInputOutputPoll(true, false) && edtrace::GameInputOutputGetStats().selected &&
        edtrace::GameInputOutputGetStats().foreground &&
        edtrace::GameInputOutputSubmit(0, effect) == S::Submitted && !Zero(a.Last()),
        "focused VR session keeps GameInput gamepad rumble active while desktop window is unfocused");
  mock_vr_focused = false;
  Check(edtrace::GameInputOutputSubmit(0, effect) == S::Quiet && Zero(a.Last()) &&
        !edtrace::GameInputOutputGetStats().selected && !edtrace::GameInputOutputGetStats().foreground,
        "mid-frame VR focus loss immediately stops rumble and quiets output before the next poll");
  mock_vr_focused = true;
  Check(edtrace::GameInputOutputPoll(true, false) &&
        edtrace::GameInputOutputSubmit(0, effect) == S::Submitted && !Zero(a.Last()),
        "restored VR focus resumes GameInput gamepad rumble");
  mock_vr_focused = false;
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);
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

  // H1 & L3 regression: 20 non-output sim-pit HID peripherals AND a rumble-capable
  // flight stick must neither overflow the 16-slot table nor disable Steam virtual fallback.
  std::array<Device, 20> simpit{};
  for (auto& box : simpit) {
    box.vendor = 0x1234; box.product = 0x5678; box.path = "simpit-button-box";
    box.supported_input = gi::GameInputKindController;
    box.index_valid = false; box.motors = gi::GameInputRumbleNone;
    runtime.Emit(gi::GameInputDeviceEventConnected, box);
  }
  Device hotas;
  hotas.vendor = 0x044f; hotas.product = 0xb687; hotas.path = "hotas-rumble-stick";
  hotas.supported_input = gi::GameInputKindFlightStick;
  hotas.index_valid = false; hotas.motors = static_cast<gi::GameInputRumbleMotors>(3);
  runtime.Emit(gi::GameInputDeviceEventConnected, hotas);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().overflowed &&
        edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted,
        "20 sim-pit peripherals and a rumble flight stick neither overflow nor block Steam virtual fallback");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, hotas);
  for (auto& box : simpit) runtime.Emit(gi::GameInputDeviceEventDisconnected, box);

  // Focus loss stops rumble and clears steam_virtual_fallback.
  Check(!edtrace::GameInputOutputPoll(true, false, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet,
        "focus loss stops Steam virtual fallback and clears its routing flag");

  // VR focus keeps Steam virtual fallback active when desktop is unfocused, and stops mid-frame on VR focus loss.
  mock_vr_focused = true;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  Check(edtrace::GameInputOutputPoll(true, false, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        steam_virtual.Last().lowFrequency == 1.0f && steam_virtual.Last().leftTrigger == .25f,
        "focused VR session keeps saved Steam virtual fallback active while desktop is unfocused");
  mock_vr_focused = false;
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        Zero(steam_virtual.Last()),
        "mid-frame VR focus loss stops Steam virtual fallback and clears its routing flag");
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);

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

  // VR focus keeps an exact saved controller active while desktop is unfocused.
  mock_vr_focused = true;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  Check(edtrace::GameInputOutputPoll(true, false, 0) &&
        edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Submitted &&
        chosen.Last().lowFrequency == 1.0f && chosen.Last().leftTrigger == .25f &&
        chosen.Last().rightTrigger == .75f,
        "focused VR session keeps saved controller active while desktop is unfocused");
  mock_vr_focused = false;
  Check(edtrace::GameInputOutputSubmit(0, effect, .25f, .75f) == S::Quiet &&
        Zero(chosen.Last()),
        "mid-frame VR focus loss stops saved controller rumble immediately");
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);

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

bool Near(float a, float b, float eps = 0.002f) {
  return std::fabs(a - b) <= eps;
}

void VerifyMultiReconnect() {
  using namespace edtrace;
  Device pad, twin, stick;
  pad.vendor = twin.vendor = 0x045e;
  pad.product = twin.product = 0x0b12;
  pad.path = "usb#vid_045e&pid_0b12#new";
  twin.path = "usb#vid_045e&pid_0b12#twin";
  pad.motors = twin.motors = static_cast<gi::GameInputRumbleMotors>(3);
  stick.vendor = 0x1209; stick.product = 0x5050;
  stick.path = "usb#vid_1209&pid_5050#new";
  stick.motors = static_cast<gi::GameInputRumbleMotors>(0);
  stick.ffb_motor_count = 1;
  stick.ffb_motor_info.supportedAxes = gi::GameInputFeedbackAxisLinearX;
  stick.ffb_motor_info.isTriangleWaveEffectSupported = true;
  FeedbackRoutes plan;
  auto ffb = EncodeControllerId("giffb:", "usb#vid_1209&pid_5050#old");
  Check(plan.Add(EncodeControllerId("win:", "usb#vid_045e&pid_0b12#old")) && plan.Add(ffb), "two saved routes");
  routing::Configure(plan);
  GameInputOutputConfigure("multi", L"");
  GameInputOutputConfigureFfb(ffb, {0.4f, 22.f, 48.f});
  Check(GameInputOutputStartControlled(Factory) == ERROR_SUCCESS, "multi-device runtime starts");
  runtime.Emit(gi::GameInputDeviceEventConnected, pad);
  runtime.Emit(gi::GameInputDeviceEventConnected, stick);
  routing::Mix({0.5f,0,0,0}, {1,1,1,1}, true);
  GameInputOutputPublishFfb(routing::For(ffb));
  GameInputOutputPoll(true, true, 1);
  Check(GameInputPollRoutes(true, 0), "unique moved pad reconnects");
  GameInputRouteOutputs();
  Check(pad.Last().lowFrequency == 0.5f, "moved pad receives rumble");
  Check(GameInputOutputFfbActive() && stick.ffb_effects[0].state == gi::GameInputFeedbackRunning,
        "unique moved FFB stick receives its routed frame");
  Check(!GameInputPollRoutes(true, MAKELONG(0x045e, 0x0b12)) && Zero(pad.Last()),
        "a new DirectInput claim stops the matching rumble route");
  Check(GameInputPollRoutes(true, 0), "released pad reconnects");
  GameInputRouteOutputs();
  runtime.Emit(gi::GameInputDeviceEventConnected, twin);
  Check(!GameInputPollRoutes(true, 0) && Zero(pad.Last()) && !twin.write_count, "ambiguous pads stop");
  Check(plan.Add(EncodeControllerId("win:", twin.path)), "second saved pad");
  routing::Configure(plan);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, pad);
  routing::Mix({0.75f,0,0,0}, {1,1,1,1}, true);
  Check(GameInputPollRoutes(true, 0) && !GameInputRouteConnected(0) && GameInputRouteConnected(2),
        "a remaining exact pad is never claimed by another saved row");
  GameInputRouteOutputs();
  Check(twin.Last().lowFrequency == 0.75f, "exact pad receives its own frame");

  // Steam Input can hide the saved pad behind Valve's virtual one.
  Device steam;
  steam.vendor = 0x28de; steam.product = 0x11ff; steam.path = "steam-virtual";
  steam.index_valid = true; steam.index = 0;
  steam.motors = static_cast<gi::GameInputRumbleMotors>(15);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, twin);
  runtime.Emit(gi::GameInputDeviceEventConnected, steam);
  Check(!GameInputPollRoutes(true, 0), "a virtual pad cannot stand in for two saved pads");
  FeedbackRoutes solo;
  Check(solo.Add(EncodeControllerId("win:", pad.path)) && solo.Add(ffb), "one saved pad and one saved stick");
  routing::Configure(solo);
  routing::Mix({0.25f,0,0,0}, {1,1,1,1}, true);
  Check(GameInputPollRoutes(true, 0) && GameInputRouteConnected(0), "the only saved pad follows Steam's virtual pad");
  GameInputRouteOutputs();
  Check(steam.Last().lowFrequency == 0.25f, "Steam's virtual pad receives the routed frame");
  Device other;
  other.vendor = 0x045e; other.product = 0x0b22; other.path = "usb#vid_045e&pid_0b22#other";
  other.index = 1;
  runtime.Emit(gi::GameInputDeviceEventConnected, other);
  Check(!GameInputPollRoutes(true, 0) && Zero(steam.Last()), "a second physical pad stops the virtual route");
  runtime.Emit(gi::GameInputDeviceEventConnected, pad);
  Check(GameInputPollRoutes(true, 0), "the saved pad itself always wins");
  GameInputRouteOutputs();
  Check(pad.Last().lowFrequency == 0.25f && Zero(steam.Last()) && !other.write_count,
        "only the saved pad receives the frame");
  GameInputOutputStop();
}

void VerifySavedVidPidFallback() {
  using S = edtrace::GameInputSubmission;
  Device original_pad, moved_port_pad, twin_pad, dualsense, steam_virtual;
  original_pad.vendor = 0x045e; original_pad.product = 0x0b12;
  original_pad.path = "\\\\?\\xgip#vid_045e&pid_0b12#0001";
  original_pad.index_valid = false;
  original_pad.motors = static_cast<gi::GameInputRumbleMotors>(15);

  moved_port_pad.vendor = 0x045e; moved_port_pad.product = 0x0b12;
  moved_port_pad.path = "\\\\?\\usb#vid_045e&pid_0b12#0002";
  moved_port_pad.index_valid = true; moved_port_pad.index = 0;
  moved_port_pad.motors = static_cast<gi::GameInputRumbleMotors>(15);

  twin_pad.vendor = 0x045e; twin_pad.product = 0x0b12;
  twin_pad.path = "\\\\?\\usb#vid_045e&pid_0b12#0003";
  twin_pad.index_valid = true; twin_pad.index = 1;
  twin_pad.motors = static_cast<gi::GameInputRumbleMotors>(15);

  dualsense.vendor = 0x054c; dualsense.product = 0x0ce6;
  dualsense.path = "\\\\?\\hid#vid_054c&pid_0ce6#0001";
  dualsense.index_valid = false;
  dualsense.motors = static_cast<gi::GameInputRumbleMotors>(3);

  steam_virtual.vendor = 0x28de; steam_virtual.product = 0x11ff;
  steam_virtual.path = "steam-virtual";
  steam_virtual.index_valid = true; steam_virtual.index = 0;
  steam_virtual.motors = static_cast<gi::GameInputRumbleMotors>(15);

  const std::string saved_id = edtrace::EncodeControllerId(
      edtrace::kWindowsControllerPrefix, original_pad.path);
  edtrace::GameInputOutputConfigure(saved_id, L"");
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS,
        "VID:PID fallback runtime starts");

  const XINPUT_VIBRATION effect{65535, 32768};

  // 1) Exact PnP path matches first (slot=-1, 4 motors) without fallback flag.
  runtime.Emit(gi::GameInputDeviceEventConnected, original_pad);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted &&
        original_pad.Last().leftTrigger == 0.25f && original_pad.Last().rightTrigger == 0.75f,
        "exact PnP path matches first without setting vid_pid_fallback");

  // 2) Unrelated controller model stays quiet when saved pad disconnects.
  runtime.Emit(gi::GameInputDeviceEventDisconnected, original_pad);
  runtime.Emit(gi::GameInputDeviceEventConnected, dualsense);
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Quiet &&
        dualsense.write_count == 0,
        "different VID:PID controller never receives saved controller fallback");

  // 3) Same Xbox Series X|S model reconnects on a new USB PnP path (slot=0):
  //    unique VID:PID fallback keeps 4-motor rumble active even alongside DualSense!
  runtime.Emit(gi::GameInputDeviceEventConnected, moved_port_pad);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        !edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted &&
        moved_port_pad.Last().lowFrequency == 1.0f &&
        moved_port_pad.Last().leftTrigger == 0.25f && moved_port_pad.Last().rightTrigger == 0.75f &&
        dualsense.write_count == 0,
        "reconnected same VID:PID controller seamlessly resumes 4-motor rumble via vid_pid_fallback");

  // 4) Focus loss stops rumble and clears vid_pid_fallback; VR focus keeps it alive.
  Check(!edtrace::GameInputOutputPoll(true, false, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        Zero(moved_port_pad.Last()),
        "focus loss stops vid_pid_fallback controller and clears routing flag");
  mock_vr_focused = true;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  Check(edtrace::GameInputOutputPoll(true, false, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted &&
        moved_port_pad.Last().leftTrigger == 0.25f,
        "VR focus keeps vid_pid_fallback active while desktop window is unfocused");
  mock_vr_focused = false;
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);

  // 5) Second identical VID:PID pad makes fallback ambiguous and immediately stops output.
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted,
        "vid_pid_fallback active before twin connects");
  runtime.Emit(gi::GameInputDeviceEventConnected, twin_pad);
  Check(edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Quiet &&
        Zero(moved_port_pad.Last()) && twin_pad.write_count == 0 &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback,
        "mid-frame second identical VID:PID pad stops fallback immediately");
  Check(!edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().matches == 2 &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        twin_pad.write_count == 0,
        "two identical VID:PID controllers report ambiguity and stay quiet");
  runtime.Emit(gi::GameInputDeviceEventDisconnected, twin_pad);

  // 6) Exact PnP path reconnecting preempts VID:PID fallback cleanly.
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted,
        "vid_pid_fallback resumes once twin disconnects");
  runtime.Emit(gi::GameInputDeviceEventConnected, original_pad);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        Zero(moved_port_pad.Last()) &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted &&
        original_pad.Last().leftTrigger == 0.25f,
        "exact PnP match preempts vid_pid_fallback and stops old device");

  // 7) When saved physical model is gone and only Steam virtual pad remains, Steam fallback still works.
  runtime.Emit(gi::GameInputDeviceEventDisconnected, original_pad);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, moved_port_pad);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, dualsense);
  runtime.Emit(gi::GameInputDeviceEventConnected, steam_virtual);
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        edtrace::GameInputOutputGetRoutingSnapshot().steam_virtual_fallback &&
        !edtrace::GameInputOutputGetRoutingSnapshot().vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, effect, 0.25f, 0.75f) == S::Submitted &&
        steam_virtual.Last().leftTrigger == 0.25f,
        "Steam Input virtual pad fallback still engages when saved VID:PID is absent");

  edtrace::GameInputOutputStop();
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
        original_pad.references == 1 && original_pad.adds == original_pad.releases &&
        moved_port_pad.references == 1 && moved_port_pad.adds == moved_port_pad.releases &&
        twin_pad.references == 1 && twin_pad.adds == twin_pad.releases &&
        dualsense.references == 1 && dualsense.adds == dualsense.releases &&
        steam_virtual.references == 1 && steam_virtual.adds == steam_virtual.releases &&
        unexpected_calls == 0,
        "VID:PID fallback session leaves balanced COM references and zero unexpected calls");
}

void VerifyFfbPrimary() {
  using S = edtrace::GameInputSubmission;
  Device stick, duplicate, moved_stick;
  stick.vendor = 0x1209; stick.product = 0x5050; stick.path = "\\\\?\\hid#vid_1209&pid_5050#0001";
  stick.index_valid = false;
  stick.motors = gi::GameInputRumbleNone;
  stick.ffb_motor_count = 1;
  stick.ffb_motor_info.supportedAxes = static_cast<gi::GameInputFeedbackAxes>(
      gi::GameInputFeedbackAxisLinearX | gi::GameInputFeedbackAxisLinearY);
  stick.ffb_motor_info.isSineWaveEffectSupported = true;
  duplicate = stick;
  duplicate.path = "\\\\?\\HID#VID_1209&PID_5050#0001";
  moved_stick = stick;
  moved_stick.path = "\\\\?\\hid#vid_1209&pid_5050#0002";

  edtrace::ForceFeedbackConfig cfg{0.30f, 20.0f, 52.0f};
  const std::string saved_ffb_id = edtrace::EncodeControllerId(edtrace::kGameInputFfbPrefix, stick.path);
  edtrace::GameInputOutputConfigure(saved_ffb_id, L"");
  edtrace::GameInputOutputConfigureFfb("none", cfg);
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS, "FFB primary runtime starts");
  runtime.Emit(gi::GameInputDeviceEventConnected, stick);

  // Motor powered off keeps FFB inactive and safe.
  stick.ffb_powered_on = false;
  Check(!edtrace::GameInputOutputPoll(true, true, 0) && !edtrace::GameInputOutputFfbActive() &&
        edtrace::GameInputOutputGetStats().ffb_error == ERROR_NOT_READY,
        "powered-off FFB motor stays inactive and safe");

  // Powering motor on creates dual sine effects and activates primary FFB route.
  stick.ffb_powered_on = true;
  Check(edtrace::GameInputOutputPoll(true, true, 0) && edtrace::GameInputOutputFfbActive() &&
        stick.ffb_created_count == 2 && edtrace::GameInputOutputGetStats().ffb_effects == 2,
        "powered-on FFB stick creates dual low+high periodic effects");
  Check(stick.ffb_effects[0].state == gi::GameInputFeedbackStopped &&
        stick.ffb_effects[1].state == gi::GameInputFeedbackStopped,
        "newly created FFB effects stay stopped until haptic input arrives");

  const XINPUT_VIBRATION vib{65535, 32768};
  Check(edtrace::GameInputOutputSubmit(0, vib) == S::Submitted,
        "primary FFB accepts audio-thread submission without blocking on COM");
  Check(edtrace::GameInputOutputPoll(true, true, 0), "poll applies pending FFB frame");
  const auto& low_eff = stick.ffb_effects[0];
  const auto& high_eff = stick.ffb_effects[1];
  const float expected_low_axis = 0.30f * 0.70710678f;
  const float expected_high_axis = (32768.0f / 65535.0f) * 0.30f * 0.70710678f;
  Check(low_eff.state == gi::GameInputFeedbackRunning && high_eff.state == gi::GameInputFeedbackRunning &&
        low_eff.params.data.sineWave.envelope.sustainDuration == edtrace::kFfbEffectDurationUs &&
        high_eff.params.data.sineWave.envelope.sustainDuration == edtrace::kFfbEffectDurationUs &&
        Near(low_eff.params.data.sineWave.magnitude.linearX, expected_low_axis) &&
        Near(low_eff.params.data.sineWave.magnitude.linearY, expected_low_axis) &&
        Near(low_eff.params.data.sineWave.frequency, 20.0f) &&
        Near(high_eff.params.data.sineWave.magnitude.linearX, expected_high_axis) &&
        Near(high_eff.params.data.sineWave.magnitude.linearY, expected_high_axis) &&
        Near(high_eff.params.data.sineWave.frequency, 52.0f),
        "2-axis X+Y periodic sine effects apply 30 percent cap, finite duration, and 1/sqrt(2) normalization");

  // M2/V2 regression: if hardware finishes a finite effect, the next fresh poll restarts it cleanly.
  stick.ffb_effects[0].state = gi::GameInputFeedbackStopped;
  Check(edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0) &&
        low_eff.state == gi::GameInputFeedbackRunning,
        "expired finite GameInput FFB effect automatically re-arms while frames stay fresh");

  // Batch 2 regression: SetParams failure while running triggers stop -> SetParams -> restart even when !needs_refresh.
  const XINPUT_VIBRATION vib_retry{52000, 32768};
  const auto stops_before_retry = low_eff.stop_calls;
  stick.ffb_effects[0].reject_params_while_running = true;
  Check(edtrace::GameInputOutputSubmit(0, vib_retry) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0) &&
        low_eff.stop_calls == stops_before_retry + 1 && low_eff.state == gi::GameInputFeedbackRunning,
        "SetParams rejection while running stops, updates params, and restarts FFB effect cleanly");
  stick.ffb_effects[0].reject_params_while_running = false;

  // Hot-reload config raises strength to 50% and shifts frequencies cleanly.
  edtrace::GameInputOutputSetFfbConfig({0.50f, 16.0f, 60.0f});
  Check(edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0),
        "hot-reloaded FFB config updates live effects");
  Check(Near(low_eff.params.data.sineWave.magnitude.linearX, 0.50f * 0.70710678f) &&
        Near(low_eff.params.data.sineWave.frequency, 16.0f) &&
        Near(high_eff.params.data.sineWave.frequency, 60.0f),
        "hot-reloaded strength and frequencies reach FFB effects");

  // Source lease expiry (>150 ms without fresh frame) stops running effects automatically.
  Sleep(170);
  Check(edtrace::GameInputOutputPoll(true, true, 0) &&
        low_eff.state == gi::GameInputFeedbackStopped && high_eff.state == gi::GameInputFeedbackStopped,
        "150 ms FFB source lease stops effects automatically when frames cease");

  // Power loss mid-drive stops running effects immediately.
  Check(edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0) &&
        low_eff.state == gi::GameInputFeedbackRunning,
        "FFB resumes when fresh frames arrive");
  stick.ffb_powered_on = false;
  Check(!edtrace::GameInputOutputPoll(true, true, 0) && !edtrace::GameInputOutputFfbActive() &&
        low_eff.state == gi::GameInputFeedbackStopped && high_eff.state == gi::GameInputFeedbackStopped,
        "motor kill-switch stops running FFB effects immediately");
  stick.ffb_powered_on = true;

  // Focus loss stops & releases effects; VR focus keeps FFB active while desktop unfocused.
  Check(edtrace::GameInputOutputPoll(true, true, 0) && edtrace::GameInputOutputSubmit(0, vib) == S::Submitted &&
        edtrace::GameInputOutputPoll(true, true, 0) && low_eff.state == gi::GameInputFeedbackRunning,
        "FFB active before focus loss");
  Check(!edtrace::GameInputOutputPoll(true, false, 0) && !edtrace::GameInputOutputFfbActive() &&
        low_eff.state == gi::GameInputFeedbackStopped && low_eff.references == 1 && high_eff.references == 1,
        "focus loss stops and releases GameInput FFB effects");
  mock_vr_focused = true;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  Check(edtrace::GameInputOutputPoll(true, false, 0) && edtrace::GameInputOutputFfbActive() &&
        edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, false, 0) &&
        stick.ffb_effects[2].state == gi::GameInputFeedbackRunning,
        "VR focus keeps GameInput FFB active when desktop window is unfocused");
  mock_vr_focused = false;
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);

  // Single-effect fallback: limit device to 1 live FFB effect after releasing current pair.
  Check(!edtrace::GameInputOutputPoll(true, false, 0), "unfocused releases previous effect pair");
  stick.max_ffb_effects = 1;
  Check(edtrace::GameInputOutputPoll(true, true, 0) && edtrace::GameInputOutputFfbActive() &&
        edtrace::GameInputOutputGetStats().ffb_effects == 1,
        "single-effect hardware falls back cleanly to 1 combined effect");
  const auto single_idx = stick.ffb_created_count - 1;
  Check(edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0) &&
        stick.ffb_effects[single_idx].state == gi::GameInputFeedbackRunning &&
        Near(stick.ffb_effects[single_idx].params.data.sineWave.magnitude.linearX, 0.50f * 0.70710678f),
        "single-effect fallback drives combined magnitude");

  // Ambiguous duplicate PnP IDs stop FFB cleanly.
  runtime.Emit(gi::GameInputDeviceEventConnected, duplicate);
  Check(!edtrace::GameInputOutputPoll(true, true, 0) && !edtrace::GameInputOutputFfbActive() &&
        stick.ffb_effects[single_idx].state == gi::GameInputFeedbackStopped &&
        edtrace::GameInputOutputSubmit(0, vib) == S::Quiet,
        "ambiguous duplicate FFB device IDs stop output cleanly");

  // Moving the FFB stick to another USB port (new PnP path, same VID:PID) falls back safely,
  // even when a non-FFB device (e.g. sibling HID interface) shares the same VID:PID.
  Device non_ffb_same_vid_pid;
  non_ffb_same_vid_pid.vendor = 0x1209; non_ffb_same_vid_pid.product = 0x5050;
  non_ffb_same_vid_pid.path = "NonFfbSibling"; non_ffb_same_vid_pid.index_valid = false;
  non_ffb_same_vid_pid.motors = gi::GameInputRumbleNone; non_ffb_same_vid_pid.ffb_motor_count = 0;
  runtime.Emit(gi::GameInputDeviceEventDisconnected, duplicate);
  runtime.Emit(gi::GameInputDeviceEventDisconnected, stick);
  runtime.Emit(gi::GameInputDeviceEventConnected, non_ffb_same_vid_pid);
  runtime.Emit(gi::GameInputDeviceEventConnected, moved_stick);
  Check(edtrace::GameInputOutputPoll(true, true, 0) && edtrace::GameInputOutputFfbActive() &&
        edtrace::GameInputOutputGetRoutingSnapshot().ffb_vid_pid_fallback &&
        edtrace::GameInputOutputSubmit(0, vib) == S::Submitted && edtrace::GameInputOutputPoll(true, true, 0) &&
        moved_stick.ffb_effects[0].state == gi::GameInputFeedbackRunning,
        "moved-port FFB stick resumes cleanly via unique VID:PID fallback ignoring non-FFB sibling");

  edtrace::GameInputOutputStop();
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
        stick.references == 1 && stick.adds == stick.releases &&
        duplicate.references == 1 && duplicate.adds == duplicate.releases &&
        non_ffb_same_vid_pid.references == 1 && non_ffb_same_vid_pid.adds == non_ffb_same_vid_pid.releases &&
        moved_stick.references == 1 && moved_stick.adds == moved_stick.releases && unexpected_calls == 0,
        "FFB primary session leaves balanced device/runtime refs and zero unexpected calls");
  for (unsigned i = 0; i < stick.ffb_created_count; ++i) {
    Check(stick.ffb_effects[i].references == 1 && stick.ffb_effects[i].adds == stick.ffb_effects[i].releases,
          "every created GameInput FFB effect has balanced COM references");
  }
  for (unsigned i = 0; i < moved_stick.ffb_created_count; ++i) {
    Check(moved_stick.ffb_effects[i].references == 1 && moved_stick.ffb_effects[i].adds == moved_stick.ffb_effects[i].releases,
          "every moved-port GameInput FFB effect has balanced COM references");
  }
}

void VerifyFfbMirror() {
  using S = edtrace::GameInputSubmission;
  Device pad, stick;
  pad.vendor = 0x045e; pad.product = 0x0b12; pad.path = "xbox-pad";
  pad.index = 0; pad.index_valid = true;
  pad.motors = static_cast<gi::GameInputRumbleMotors>(15);
  stick.vendor = 0x1209; stick.product = 0x5050; stick.path = "FfbMirror";
  stick.index_valid = false; stick.motors = gi::GameInputRumbleNone;
  stick.ffb_motor_count = 1;
  stick.ffb_motor_info.supportedAxes = gi::GameInputFeedbackAxisLinearX;
  stick.ffb_motor_info.isTriangleWaveEffectSupported = true;

  edtrace::GameInputOutputConfigure("auto", L"");
  edtrace::GameInputOutputConfigureFfb("giffb:6666626d6972726f72", {0.40f, 22.0f, 48.0f});
  Check(edtrace::GameInputOutputStartControlled(Factory) == ERROR_SUCCESS, "FFB mirror runtime starts");
  runtime.Emit(gi::GameInputDeviceEventConnected, pad);
  runtime.Emit(gi::GameInputDeviceEventConnected, stick);

  Check(edtrace::GameInputOutputPoll(true, true, 1) && edtrace::GameInputOutputGetStats().selected &&
        edtrace::GameInputOutputFfbActive(),
        "both primary gamepad and parallel FFB mirror activate together");
  const XINPUT_VIBRATION vib{65535, 0};
  edtrace::GameInputOutputPublishFfb({1.0f, 0.0f, 0.25f, 0.75f});
  Check(edtrace::GameInputOutputSubmit(0, vib, 0.25f, 0.75f) == S::Submitted &&
        pad.Last().lowFrequency == 1.0f && pad.Last().leftTrigger == 0.25f && pad.Last().rightTrigger == 0.75f,
        "primary gamepad receives full 4-motor rumble alongside FFB mirror");
  Check(edtrace::GameInputOutputPoll(true, true, 1) &&
        stick.ffb_effects[0].state == gi::GameInputFeedbackRunning &&
        stick.ffb_effects[0].params.kind == gi::GameInputForceFeedbackTriangleWave &&
        Near(stick.ffb_effects[0].params.data.triangleWave.magnitude.linearX, 0.40f) &&
        Near(stick.ffb_effects[0].params.data.triangleWave.frequency, 22.0f),
        "mirror FFB stick drives triangle-wave fallback with scaled magnitude");

  // Focus loss stops BOTH gamepad and mirror FFB stick.
  Check(!edtrace::GameInputOutputPoll(true, false, 1) && Zero(pad.Last()) &&
        !edtrace::GameInputOutputFfbActive() && stick.ffb_effects[0].state == gi::GameInputFeedbackStopped,
        "focus loss stops both primary gamepad and mirror FFB stick");

  // VR focus keeps BOTH active while desktop unfocused.
  mock_vr_focused = true;
  edtrace::GameInputOutputSetVrFocusQuery(&MockVrFocused);
  edtrace::GameInputOutputPublishFfb({0.5f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::GameInputOutputPoll(true, false, 1) && edtrace::GameInputOutputFfbActive() &&
        edtrace::GameInputOutputSubmit(0, vib, 0.25f, 0.75f) == S::Submitted,
        "VR focus keeps both primary gamepad and FFB mirror active");
  mock_vr_focused = false;
  edtrace::GameInputOutputSetVrFocusQuery(nullptr);

  edtrace::GameInputOutputStop();
  Check(runtime.references == 1 && runtime.adds == runtime.releases &&
        pad.references == 1 && pad.adds == pad.releases &&
        stick.references == 1 && stick.adds == stick.releases && unexpected_calls == 0,
        "FFB mirror session leaves balanced COM references and zero unexpected calls");
  for (unsigned i = 0; i < stick.ffb_created_count; ++i) {
    Check(stick.ffb_effects[i].references == 1 && stick.ffb_effects[i].adds == stick.ffb_effects[i].releases,
          "every mirror FFB effect has balanced COM references");
  }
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
    Check(argc == 2 || (argc == 3 && (std::wstring_view(argv[1]) == L"multi" ||
                                      std::wstring_view(argv[1]) == L"saved" ||
                                      std::wstring_view(argv[1]) == L"saved-invalid" ||
                                      std::wstring_view(argv[1]) == L"saved-linux" ||
                                      std::wstring_view(argv[1]) == L"saved-vid-pid" ||
                                      std::wstring_view(argv[1]) == L"ffb" ||
                                      std::wstring_view(argv[1]) == L"ffb-mirror")), "result-file argument");
    result_path = argv[argc - 1];
    finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Check(finished != nullptr, "watchdog completion event created");
    watchdog = CreateThread(nullptr, 0, Watchdog, nullptr, 0, nullptr);
    Check(watchdog != nullptr, "deadlock backstop created");
    if (argc == 3 && std::wstring_view(argv[1]) == L"saved") VerifySavedSelection();
    else if (argc == 3 && std::wstring_view(argv[1]) == L"saved-linux") VerifyInvalidSavedSelection("linux:746172676574", L"\"");
    else if (argc == 3 && std::wstring_view(argv[1]) == L"saved-vid-pid") VerifySavedVidPidFallback();
    else if (argc == 3 && std::wstring_view(argv[1]) == L"multi") VerifyMultiReconnect();
    else if (argc == 3 && std::wstring_view(argv[1]) == L"ffb") VerifyFfbPrimary();
    else if (argc == 3 && std::wstring_view(argv[1]) == L"ffb-mirror") VerifyFfbMirror();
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
