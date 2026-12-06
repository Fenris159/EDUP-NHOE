#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif

#include "edtrace/dinput_ffb.hpp"
#include <dinput.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

constexpr GUID kIidDirectInput8W = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
constexpr GUID kGuidSine         = {0x13541C23, 0x8E33, 0x11D0, {0x9A, 0xD0, 0x00, 0xA0, 0xC9, 0xA0, 0x6E, 0x35}};
constexpr GUID kGuidXAxis        = {0xA36D02E0, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidYAxis        = {0xA36D02E1, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kTargetGuid       = {0x11223344, 0x5566, 0x7788, {0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01}};

unsigned unexpected_calls = 0;

void Check(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}

bool WriteResult(const wchar_t* path, const std::string& value) noexcept {
  HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD count = 0;
  const bool ok = WriteFile(file, value.data(), static_cast<DWORD>(value.size()), &count, nullptr) && count == value.size();
  CloseHandle(file);
  return ok;
}

class MockEffect final : public IDirectInputEffect {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0;
  bool running = false;
  DWORD start_calls = 0, stop_calls = 0, set_params_calls = 0;
  DWORD last_start_flags = 0;
  DWORD last_flags = 0;
  DWORD last_duration = 0;
  DWORD axis_count = 0;
  std::array<DWORD, 2> axes{};
  std::array<LONG, 2> directions{};
  DIPERIODIC periodic{};
  HRESULT next_set_params_hr = S_OK;
  HRESULT next_start_hr = S_OK;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { ++unexpected_calls; *out = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetEffectGuid(LPGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetParameters(LPDIEFFECT, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetParameters(LPCDIEFFECT eff, DWORD) override {
    ++set_params_calls;
    if (next_set_params_hr != S_OK) {
      const HRESULT hr = next_set_params_hr;
      next_set_params_hr = S_OK;
      return hr;
    }
    if (!eff || eff->dwSize != sizeof(DIEFFECT) || eff->cbTypeSpecificParams != sizeof(DIPERIODIC) || !eff->lpvTypeSpecificParams) {
      return E_INVALIDARG;
    }
    last_flags = eff->dwFlags;
    last_duration = eff->dwDuration;
    axis_count = eff->cAxes;
    for (DWORD i = 0; i < eff->cAxes && i < 2; ++i) {
      if (eff->rgdwAxes) axes[i] = eff->rgdwAxes[i];
      if (eff->rglDirection) directions[i] = eff->rglDirection[i];
    }
    periodic = *static_cast<const DIPERIODIC*>(eff->lpvTypeSpecificParams);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Start(DWORD iterations, DWORD flags) override {
    ++start_calls;
    last_start_flags = flags;
    if (next_start_hr != S_OK) {
      const HRESULT hr = next_start_hr;
      next_start_hr = S_OK;
      return hr;
    }
    Check(iterations == 1, "effect starts with 1 infinite iteration");
    Check((flags & DIES_SOLO) == 0, "DIES_SOLO is never passed so centering springs survive");
    running = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Stop() override {
    ++stop_calls;
    running = false;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetEffectStatus(LPDWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Download() override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Unload() override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { ++unexpected_calls; return E_NOTIMPL; }
};

class MockDevice final : public IDirectInputDevice8W {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0;
  bool data_format_set = false;
  HWND coop_hwnd = nullptr;
  DWORD coop_flags = 0;
  bool acquired = false;
  unsigned acquire_calls = 0, unacquire_calls = 0, enum_objects_calls = 0;
  HRESULT acquire_hr = S_OK;
  unsigned advertised_axes = 2;
  unsigned max_effects = 2;
  DWORD ff_state = DIGFFS_POWERON | DIGFFS_ACTUATORSON;
  HRESULT ff_state_hr = S_OK;
  GUID product_guid = {0x50501209, 0x0000, 0x0000, {0x00, 0x00, 'P', 'I', 'D', 'V', 'I', 'D'}};
  std::array<MockEffect, 8> effects{};
  unsigned created_effects = 0;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { ++unexpected_calls; *out = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKW cb, LPVOID ctx, DWORD flags) override {
    ++enum_objects_calls;
    Check((flags & (DIDFT_AXIS | DIDFT_FFACTUATOR)) == (DIDFT_AXIS | DIDFT_FFACTUATOR),
          "EnumObjects filters for FFB actuator axes");
    if (advertised_axes >= 1) {
      DIDEVICEOBJECTINSTANCEW x{};
      x.dwSize = sizeof(x);
      x.guidType = kGuidXAxis;
      x.dwType = DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(0) | DIDFT_FFACTUATOR;
      x.dwFlags = DIDOI_FFACTUATOR;
      if (cb(&x, ctx) == DIENUM_STOP) return S_OK;
    }
    if (advertised_axes >= 2) {
      DIDEVICEOBJECTINSTANCEW y{};
      y.dwSize = sizeof(y);
      y.guidType = kGuidYAxis;
      y.dwType = DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(1) | DIDFT_FFACTUATOR;
      y.dwFlags = DIDOI_FFACTUATOR;
      cb(&y, ctx);
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetProperty(REFGUID, LPDIPROPHEADER) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetProperty(REFGUID, LPCDIPROPHEADER) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Acquire() override {
    ++acquire_calls;
    if (FAILED(acquire_hr)) return acquire_hr;
    acquired = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Unacquire() override {
    ++unacquire_calls;
    acquired = false;
    // DirectInput automatically stops all hardware effects when a device is unacquired.
    for (unsigned i = 0; i < created_effects; ++i) effects[i].running = false;
    return S_OK;
  }
  // Input reads and FFB resets are strictly forbidden.
  HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD, LPVOID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT df) override {
    Check(df && df->dwSize == sizeof(DIDATAFORMAT) && df->dwNumObjs > 0, "valid local DIDATAFORMAT provided");
    data_format_set = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hwnd, DWORD flags) override {
    Check(hwnd != nullptr && flags == (DISCL_EXCLUSIVE | DISCL_FOREGROUND),
          "SetCooperativeLevel uses DISCL_EXCLUSIVE | DISCL_FOREGROUND with valid HWND");
    coop_hwnd = hwnd;
    coop_flags = flags;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEW, DWORD, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEW out) override {
    if (!out || out->dwSize < sizeof(DIDEVICEINSTANCEW)) return E_INVALIDARG;
    out->guidInstance = kTargetGuid;
    out->guidProduct = product_guid;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID guid, LPCDIEFFECT eff, LPDIRECTINPUTEFFECT* out, LPUNKNOWN) override {
    *out = nullptr;
    Check(std::memcmp(&guid, &kGuidSine, sizeof(GUID)) == 0, "CreateEffect requests GUID_Sine");
    Check(eff && eff->dwSize == sizeof(DIEFFECT) && (eff->dwFlags & (DIEFF_OBJECTIDS | DIEFF_CARTESIAN)) == (DIEFF_OBJECTIDS | DIEFF_CARTESIAN),
          "CreateEffect passes DIEFF_OBJECTIDS | DIEFF_CARTESIAN");
    unsigned live = 0;
    for (unsigned i = 0; i < created_effects; ++i) {
      if (effects[i].references > 1) ++live;
    }
    if (live >= max_effects || created_effects >= effects.size()) return DIERR_DEVICEFULL;
    auto& slot = effects[created_effects++];
    slot.last_duration = eff->dwDuration;
    slot.axis_count = eff->cAxes;
    for (DWORD i = 0; i < eff->cAxes && i < 2; ++i) {
      if (eff->rgdwAxes) slot.axes[i] = eff->rgdwAxes[i];
      if (eff->rglDirection) slot.directions[i] = eff->rglDirection[i];
    }
    if (eff->lpvTypeSpecificParams && eff->cbTypeSpecificParams == sizeof(DIPERIODIC)) {
      slot.periodic = *static_cast<const DIPERIODIC*>(eff->lpvTypeSpecificParams);
    }
    slot.AddRef();
    *out = &slot;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKW, LPVOID, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetEffectInfo(LPDIEFFECTINFOW, REFGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD out) override {
    if (!out) return E_POINTER;
    if (FAILED(ff_state_hr)) return ff_state_hr;
    *out = ff_state;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK, LPVOID, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Poll() override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, LPCDIDEVICEOBJECTDATA, LPDWORD, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCWSTR, LPDIENUMEFFECTSINFILECALLBACK, LPVOID, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCWSTR, DWORD, LPDIFILEEFFECT, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE BuildActionMap(LPDIACTIONFORMATW, LPCWSTR, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetActionMap(LPDIACTIONFORMATW, LPCWSTR, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetImageInfo(LPDIDEVICEIMAGEINFOHEADERW) override { ++unexpected_calls; return E_NOTIMPL; }
};

class MockDirectInput final : public IDirectInput8W {
 public:
  ULONG references = 1;
  unsigned adds = 0, releases = 0, create_device_calls = 0;
  MockDevice* device = nullptr;
  GUID expected_guid = kTargetGuid;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { ++unexpected_calls; *out = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { ++adds; return ++references; }
  ULONG STDMETHODCALLTYPE Release() override { ++releases; return --references; }
  HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID guid, LPDIRECTINPUTDEVICE8W* out, LPUNKNOWN) override {
    ++create_device_calls;
    *out = nullptr;
    if (!device || std::memcmp(&guid, &expected_guid, sizeof(GUID)) != 0) return DIERR_DEVICENOTREG;
    device->AddRef();
    *out = device;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE EnumDevices(DWORD, LPDIENUMDEVICESCALLBACKW, LPVOID, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE FindDevice(REFGUID, LPCWSTR, LPGUID) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE EnumDevicesBySemantics(LPCWSTR, LPDIACTIONFORMATW, LPDIENUMDEVICESBYSEMANTICSCBW, LPVOID, DWORD) override { ++unexpected_calls; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE ConfigureDevices(LPDICONFIGUREDEVICESCALLBACK, LPDICONFIGUREDEVICESPARAMSW, DWORD, LPVOID) override { ++unexpected_calls; return E_NOTIMPL; }
};

MockDirectInput mock_di;
MockDevice mock_dev;
unsigned factory_calls = 0;

HRESULT WINAPI MockDirectInput8Create(HINSTANCE, DWORD version, REFIID iid, void** out, IUnknown*) {
  ++factory_calls;
  *out = nullptr;
  if (version != DIRECTINPUT_VERSION) return DIERR_OLDDIRECTINPUTVERSION;
  if (std::memcmp(&iid, &kIidDirectInput8W, sizeof(GUID)) != 0) return E_NOINTERFACE;
  mock_di.AddRef();
  *out = static_cast<IDirectInput8W*>(&mock_di);
  return S_OK;
}

void VerifyDualAxisPrimary() {
  const std::string id = edtrace::EncodeDirectInputFfbId(kTargetGuid);
  GUID roundtrip{};
  Check(edtrace::DecodeDirectInputFfbId(id, roundtrip) &&
        std::memcmp(&roundtrip, &kTargetGuid, sizeof(GUID)) == 0,
        "GUID round-trips losslessly through diffb:<32hex>");

  mock_di.device = &mock_dev;
  const HWND fake_hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x1234));
  edtrace::DInputFfbConfigure(id, true, {0.30f, 20.0f, 52.0f});
  Check(edtrace::DInputFfbStartControlled(&MockDirectInput8Create, fake_hwnd) == ERROR_SUCCESS,
        "controlled DirectInput FFB starts");

  Check(edtrace::DInputFfbPoll(true, true) && edtrace::DInputFfbActive() &&
        factory_calls == 1 && mock_di.create_device_calls == 1 && mock_dev.data_format_set &&
        mock_dev.coop_hwnd == fake_hwnd && mock_dev.acquired && mock_dev.created_effects == 2,
        "DirectInput FFB binds device, acquires exclusive foreground, and creates dual sine effects");
  Check(mock_dev.effects[0].axis_count == 2 && mock_dev.effects[0].directions[0] == 1 &&
        mock_dev.effects[0].directions[1] == 1 && !mock_dev.effects[0].running && !mock_dev.effects[1].running,
        "2-axis stick uses Cartesian (1,1) direction and stays stopped before frames arrive");

  edtrace::DInputFfbPublish({1.0f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true), "poll drives active DirectInput FFB effects");
  Check(mock_dev.effects[0].running && mock_dev.effects[0].last_duration == edtrace::kFfbEffectDurationUs &&
        mock_dev.effects[0].periodic.dwMagnitude == 3000u &&
        mock_dev.effects[0].periodic.dwPeriod == 50000u &&
        mock_dev.effects[1].running && mock_dev.effects[1].last_duration == edtrace::kFfbEffectDurationUs &&
        mock_dev.effects[1].periodic.dwMagnitude == 1500u &&
        mock_dev.effects[1].periodic.dwPeriod == 19231u,
        "30 percent cap, finite 500 ms duration, and 20/52 Hz periods reach low and high DirectInput sine effects");

  // M1 regression: losing acquisition while BOTH effects are running stops hardware effects;
  // re-acquire must reset BOTH slots' running flags and call Start() again on BOTH effects.
  mock_dev.Unacquire();
  mock_dev.effects[0].next_set_params_hr = DIERR_INPUTLOST;
  const DWORD low_starts_before = mock_dev.effects[0].start_calls;
  const DWORD high_starts_before = mock_dev.effects[1].start_calls;
  edtrace::DInputFfbPublish({0.9f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && mock_dev.acquired &&
        mock_dev.effects[0].running && mock_dev.effects[1].running &&
        mock_dev.effects[0].start_calls > low_starts_before &&
        mock_dev.effects[1].start_calls > high_starts_before,
        "M1: mid-drive DIERR_INPUTLOST re-acquires and restarts BOTH running effects");

  // M2 regression: sustained steady frame refreshes finite 500 ms duration every 250 ms.
  const DWORD low_starts_pre_refresh = mock_dev.effects[0].start_calls;
  Sleep(130);
  edtrace::DInputFfbPublish({0.9f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true), "steady frame before 250 ms keeps running");
  Sleep(135);
  edtrace::DInputFfbPublish({0.9f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && mock_dev.effects[0].start_calls > low_starts_pre_refresh,
        "M2: steady sustained rumble re-arms finite DirectInput duration after 250 ms");

  // L9 regression: motor kill switch / power-off stops running effects immediately and recovers cleanly.
  mock_dev.ff_state = DIGFFS_POWEROFF;
  Check(!edtrace::DInputFfbPoll(true, true) && !edtrace::DInputFfbActive() &&
        !mock_dev.effects[0].running && !mock_dev.effects[1].running &&
        edtrace::DInputFfbGetStats().error == ERROR_NOT_READY,
        "L9: DIGFFS_POWEROFF immediately stops running DirectInput FFB effects");
  mock_dev.ff_state = DIGFFS_POWERON | DIGFFS_ACTUATORSON;
  edtrace::DInputFfbPublish({1.0f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && edtrace::DInputFfbActive() &&
        mock_dev.effects[0].running && mock_dev.effects[1].running,
        "L9: restoring motor power resumes DirectInput FFB effects");

  // Hot-reload raises strength to 50% and shifts frequencies cleanly.
  edtrace::DInputFfbSetConfig({0.50f, 16.0f, 64.0f});
  edtrace::DInputFfbPublish({1.0f, 0.5f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) &&
        mock_dev.effects[0].periodic.dwMagnitude == 5000u &&
        mock_dev.effects[0].periodic.dwPeriod == 62500u &&
        mock_dev.effects[1].periodic.dwMagnitude == 2500u &&
        mock_dev.effects[1].periodic.dwPeriod == 15625u,
        "hot-reloaded DirectInput FFB strength and frequencies apply live");

  // 150 ms source lease expiry stops effects cleanly without releasing the device.
  Sleep(170);
  Check(edtrace::DInputFfbPoll(true, true) && !mock_dev.effects[0].running && !mock_dev.effects[1].running,
        "150 ms source lease expiry stops running DirectInput FFB effects");

  // Focus loss stops running effects and calls Unacquire; focus regain reacquires and resumes.
  edtrace::DInputFfbPublish({0.8f, 0.0f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && mock_dev.effects[0].running, "effect resumes on fresh frame");
  const unsigned unacq_before_focus = mock_dev.unacquire_calls;
  Check(!edtrace::DInputFfbPoll(true, false) && !edtrace::DInputFfbActive() &&
        !mock_dev.effects[0].running && !mock_dev.acquired &&
        mock_dev.unacquire_calls == unacq_before_focus + 1,
        "focus loss stops DirectInput FFB effects and calls Unacquire");
  edtrace::DInputFfbPublish({0.8f, 0.0f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && edtrace::DInputFfbActive() &&
        mock_dev.acquired && mock_dev.effects[0].running,
        "focus regain reacquires and resumes DirectInput FFB");

  edtrace::DInputFfbStop();
  Check(!edtrace::DInputFfbActive() && !mock_dev.effects[0].running && !mock_dev.acquired &&
        mock_di.references == 1 && mock_di.adds == mock_di.releases &&
        mock_dev.references == 1 && mock_dev.adds == mock_dev.releases &&
        unexpected_calls == 0,
        "DirectInput FFB stop releases all COM interfaces cleanly with zero forbidden calls");
  for (unsigned i = 0; i < mock_dev.created_effects; ++i) {
    Check(mock_dev.effects[i].references == 1 && mock_dev.effects[i].adds == mock_dev.effects[i].releases,
          "every DirectInput effect has balanced COM references");
  }
}

void VerifyContentionAndSingleEffectFallback() {
  const std::string id = edtrace::EncodeDirectInputFfbId(kTargetGuid);
  mock_di.device = &mock_dev;
  mock_dev.advertised_axes = 1;
  mock_dev.max_effects = 1;
  mock_dev.acquire_hr = DIERR_OTHERAPPHASPRIO;
  const HWND fake_hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x5678));

  edtrace::DInputFfbConfigure(id, false, {0.40f, 20.0f, 52.0f});
  Check(edtrace::DInputFfbStartControlled(&MockDirectInput8Create, fake_hwnd) == ERROR_SUCCESS,
        "contention fixture starts");

  // Exclusive priority held by another app: fail quiet, record error, respect 2s backoff.
  Check(!edtrace::DInputFfbPoll(true, true) && !edtrace::DInputFfbActive() &&
        edtrace::DInputFfbGetStats().error == static_cast<DWORD>(DIERR_OTHERAPPHASPRIO) &&
        mock_dev.acquire_calls == 1,
        "DIERR_OTHERAPPHASPRIO fails quiet without tearing down the device");
  Check(!edtrace::DInputFfbPoll(true, true) && mock_dev.acquire_calls == 1,
        "retry backoff suppresses immediate Acquire spam");

  // Wait past backoff, release priority contention, verify 1-axis wheel + 1-effect fallback.
  mock_dev.acquire_hr = S_OK;
  Sleep(2050);
  Check(edtrace::DInputFfbPoll(true, true) && edtrace::DInputFfbActive() &&
        edtrace::DInputFfbGetStats().axes == 1 && edtrace::DInputFfbGetStats().effects == 1 &&
        mock_dev.created_effects == 1 && mock_dev.effects[0].directions[0] == 0,
        "recovers cleanly after contention and falls back to 1-axis single periodic effect");

  // Mid-playback DIERR_INPUTLOST automatically reacquires once and delivers the pulse.
  mock_dev.effects[0].next_set_params_hr = DIERR_INPUTLOST;
  edtrace::DInputFfbPublish({0.5f, 1.0f, 0.0f, 0.0f});
  Check(edtrace::DInputFfbPoll(true, true) && mock_dev.effects[0].running &&
        mock_dev.effects[0].periodic.dwMagnitude == 4000u,
        "DIERR_INPUTLOST reacquires once and drives single-effect combined magnitude");

  edtrace::DInputFfbStop();
  Check(mock_di.references == 1 && mock_di.adds == mock_di.releases &&
        mock_dev.references == 1 && mock_dev.adds == mock_dev.releases &&
        mock_dev.effects[0].references == 1 && mock_dev.effects[0].adds == mock_dev.effects[0].releases &&
        unexpected_calls == 0,
        "contention/fallback session leaves balanced COM references and zero forbidden calls");

  // L4 regression: refusing to double-drive the same physical VID:PID already claimed by GameInput FFB.
  edtrace::DInputFfbConfigure(id, false, {0.30f, 20.0f, 52.0f}, 0x1209u, 0x5050u);
  Check(edtrace::DInputFfbStartControlled(&MockDirectInput8Create, fake_hwnd) == ERROR_SUCCESS,
        "L4 conflict check fixture starts");
  Check(!edtrace::DInputFfbPoll(true, true) && !edtrace::DInputFfbActive() &&
        edtrace::DInputFfbGetStats().error == ERROR_SHARING_VIOLATION &&
        mock_dev.created_effects == 1,
        "L4: DirectInput FFB refuses to double-drive a stick matching GameInput FFB VID:PID");
  edtrace::DInputFfbStop();
  Check(mock_di.references == 1 && mock_di.adds == mock_di.releases &&
        mock_dev.references == 1 && mock_dev.adds == mock_dev.releases && unexpected_calls == 0,
        "L4 conflict rejection leaves balanced COM references");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  const wchar_t* result_path = nullptr;
  try {
    Check(argc == 2 || (argc == 3 && std::wstring_view(argv[1]) == L"contention"), "result-file argument");
    result_path = argv[argc - 1];
    if (argc == 3) VerifyContentionAndSingleEffectFallback();
    else VerifyDualAxisPrimary();
    Check(WriteResult(result_path, "PASS"), "result file written");
    std::puts("PASS dinput_ffb");
    return 0;
  } catch (const std::exception& error) {
    if (result_path) WriteResult(result_path, std::string("FAIL: ") + error.what());
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
  }
}
