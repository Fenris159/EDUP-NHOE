#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif

#include "edtrace/dinput_ffb.hpp"
#include "edtrace/feedback_mix.hpp"
#include <dinput.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace edtrace { namespace {

// Local DirectInput 8 GUID constants so EDUP-NHOE never links -ldinput8 or
// -ldxguid (linking -ldinput8 into our own dinput8.dll would self-import).
constexpr GUID kIidDirectInput8W = {0xBF798031, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
constexpr GUID kGuidSine         = {0x13541C23, 0x8E33, 0x11D0, {0x9A, 0xD0, 0x00, 0xA0, 0xC9, 0xA0, 0x6E, 0x35}};
constexpr GUID kGuidXAxis        = {0xA36D02E0, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidYAxis        = {0xA36D02E1, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidZAxis        = {0xA36D02E2, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidRxAxis       = {0xA36D02F4, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidRyAxis       = {0xA36D02F5, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidRzAxis       = {0xA36D02E3, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
constexpr GUID kGuidSlider       = {0xA36D02E4, 0xC9F3, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};

constexpr DWORD kOptionalAxis = DIDFT_AXIS | DIDFT_ANYINSTANCE | DIDFT_OPTIONAL;
DIOBJECTDATAFORMAT kFfbObjects[8] = {
    {&kGuidXAxis,  0,  kOptionalAxis, 0},
    {&kGuidYAxis,  4,  kOptionalAxis, 0},
    {&kGuidZAxis,  8,  kOptionalAxis, 0},
    {&kGuidRxAxis, 12, kOptionalAxis, 0},
    {&kGuidRyAxis, 16, kOptionalAxis, 0},
    {&kGuidRzAxis, 20, kOptionalAxis, 0},
    {&kGuidSlider, 24, kOptionalAxis, 0},
    {&kGuidSlider, 28, kOptionalAxis, 0},
};
const DIDATAFORMAT kFfbDataFormat = {
    sizeof(DIDATAFORMAT),
    sizeof(DIOBJECTDATAFORMAT),
    DIDF_ABSAXIS,
    32,
    8,
    kFfbObjects,
};

// Lock order: io_lock -> frame_lock -> stats_lock (frame_lock and stats_lock
// are leaf locks held only for trivial struct copies).
SRWLOCK io_lock = SRWLOCK_INIT;
SRWLOCK frame_lock = SRWLOCK_INIT;
SRWLOCK stats_lock = SRWLOCK_INIT;

bool configured = false;
bool primary_mode = false;
GUID target_guid{};
std::uint16_t conflict_vendor = 0, conflict_product = 0;
std::atomic<bool> configured_atomic{false};
std::atomic<bool> active_atomic{false};
std::atomic<bool> stopping_flag{false};

HapticFrame latest_frame{};
routing::PulseWindow ffb_peaks;
std::uint64_t frame_ms = 0;
bool frame_known = false;
ForceFeedbackConfig ffb_config{};

bool controlled = false;
HWND fixture_window = nullptr;
DInput8CreateFn system_create_fn = nullptr;
DInput8CreateFn create_fn = nullptr;
bool started = false;

IDirectInput8W* di8 = nullptr;
IDirectInputDevice8W* device = nullptr;
DWORD usb_product = 0;
HWND bound_hwnd = nullptr;
bool acquired = false;
std::array<DWORD, 2> actuator_axes{};
unsigned actuator_axis_count = 0;
bool single_effect_mode = false;
std::uint64_t retry_at = 0;

struct DInputEffectSlot {
  IDirectInputEffect* effect = nullptr;
  bool running = false;
  std::uint64_t started_ms = 0;
  DWORD last_mag = 0;
  DWORD last_period = 0;
};
DInputEffectSlot low_slot{};
DInputEffectSlot high_slot{};

DWORD io_error = ERROR_NOT_READY;
std::uint64_t io_submissions = 0;
std::uint64_t io_stops = 0;
DInputFfbStats stats_cached{};

bool GuidEqual(const GUID& a, const GUID& b) noexcept {
  return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

void ClearFrame() noexcept {
  AcquireSRWLockExclusive(&frame_lock);
  latest_frame = {};
  ffb_peaks = {};
  frame_ms = 0;
  frame_known = false;
  ReleaseSRWLockExclusive(&frame_lock);
}

void PublishStatsLocked(bool is_active) noexcept {
  active_atomic.store(is_active, std::memory_order_release);
  const unsigned effects = (low_slot.effect ? 1u : 0u) + (high_slot.effect ? 1u : 0u);
  AcquireSRWLockExclusive(&stats_lock);
  stats_cached = {configured, primary_mode, is_active, actuator_axis_count, effects,
                  io_error, io_submissions, io_stops};
  ReleaseSRWLockExclusive(&stats_lock);
}

void StopSlotLocked(DInputEffectSlot& slot) noexcept {
  if (slot.effect && slot.running) {
    slot.effect->Stop();
    slot.running = false;
    slot.started_ms = 0;
    slot.last_mag = 0;
    ++io_stops;
  }
}

void ReleaseEffectsLocked() noexcept {
  StopSlotLocked(low_slot);
  StopSlotLocked(high_slot);
  if (low_slot.effect) { low_slot.effect->Release(); low_slot = {}; }
  if (high_slot.effect) { high_slot.effect->Release(); high_slot = {}; }
  single_effect_mode = false;
}

void ReleaseDeviceLocked() noexcept {
  ReleaseEffectsLocked();
  if (device) {
    if (acquired) {
      device->Unacquire();
      acquired = false;
    }
    device->Release();
    device = nullptr;
  }
  bound_hwnd = nullptr;
  actuator_axes = {};
  actuator_axis_count = 0;
}

void ReleaseAllLocked() noexcept {
  ReleaseDeviceLocked();
  if (di8) { di8->Release(); di8 = nullptr; }
  retry_at = 0;
}

HWND CurrentProcessForegroundWindow() noexcept {
  if (controlled) return fixture_window;
  const HWND fg = GetForegroundWindow();
  if (!fg) return nullptr;
  DWORD pid = 0;
  GetWindowThreadProcessId(fg, &pid);
  if (pid != GetCurrentProcessId()) return nullptr;
  const HWND root = GetAncestor(fg, GA_ROOT);
  return root ? root : fg;
}

struct AxisCollector {
  DWORD x_type = 0;
  DWORD y_type = 0;
  bool has_x = false;
  bool has_y = false;
  std::array<DWORD, 2> fallback{};
  unsigned fallback_count = 0;
};

BOOL CALLBACK EnumActuatorAxesCallback(LPCDIDEVICEOBJECTINSTANCEW obj, LPVOID context) noexcept {
  if (!obj || !context) return DIENUM_STOP;
  auto* collector = static_cast<AxisCollector*>(context);
  if (!(obj->dwFlags & DIDOI_FFACTUATOR) && !(obj->dwType & DIDFT_FFACTUATOR)) return DIENUM_CONTINUE;
  if (GuidEqual(obj->guidType, kGuidXAxis) && !collector->has_x) {
    collector->x_type = obj->dwType;
    collector->has_x = true;
  } else if (GuidEqual(obj->guidType, kGuidYAxis) && !collector->has_y) {
    collector->y_type = obj->dwType;
    collector->has_y = true;
  } else if (collector->fallback_count < collector->fallback.size()) {
    collector->fallback[collector->fallback_count++] = obj->dwType;
  }
  return (collector->has_x && collector->has_y) ? DIENUM_STOP : DIENUM_CONTINUE;
}

DIEFFECT BuildSineEffect(DWORD* axes, LONG* directions, unsigned axis_count, DIPERIODIC& periodic) noexcept {
  DIEFFECT eff{};
  eff.dwSize = sizeof(DIEFFECT);
  eff.dwFlags = DIEFF_OBJECTIDS | DIEFF_CARTESIAN;
  eff.dwDuration = kFfbEffectDurationUs;
  eff.dwSamplePeriod = 0;
  eff.dwGain = DI_FFNOMINALMAX;
  eff.dwTriggerButton = DIEB_NOTRIGGER;
  eff.dwTriggerRepeatInterval = 0;
  eff.cAxes = axis_count;
  eff.rgdwAxes = axes;
  eff.rglDirection = directions;
  eff.lpEnvelope = nullptr;
  eff.cbTypeSpecificParams = sizeof(DIPERIODIC);
  eff.lpvTypeSpecificParams = &periodic;
  eff.dwStartDelay = 0;
  return eff;
}

void FillDirections(unsigned axis_count, LONG (&directions)[2]) noexcept {
  if (axis_count >= 2) {
    directions[0] = 1;
    directions[1] = 1;
  } else {
    directions[0] = 0;
    directions[1] = 0;
  }
}


bool TryReacquireLocked(HRESULT& out_hr) noexcept {
  if (!device) { out_hr = E_FAIL; return false; }
  const HRESULT hr = device->Acquire();
  out_hr = hr;
  if (SUCCEEDED(hr)) {
    acquired = true;
    // Losing acquisition stops every hardware effect; force a fresh Start() on
    // both slots so effects never remain silently stopped after re-acquire.
    low_slot.running = false;
    low_slot.started_ms = 0;
    high_slot.running = false;
    high_slot.started_ms = 0;
    return true;
  }
  acquired = false;
  low_slot.running = false;
  low_slot.started_ms = 0;
  high_slot.running = false;
  high_slot.started_ms = 0;
  return false;
}

enum class SlotResult { Ok, LostPrio, Error };

SlotResult UpdateSlotLocked(DInputEffectSlot& slot, float mag, float hz, std::uint64_t now, HRESULT& out_hr) noexcept {
  out_hr = S_OK;
  if (!slot.effect) return SlotResult::Ok;
  const DWORD di_mag = FfbDirectInputMagnitude(mag);
  const DWORD di_period = FfbDirectInputPeriodUs(hz);
  if (di_mag == 0) {
    StopSlotLocked(slot);
    return SlotResult::Ok;
  }
  const DWORD mag_diff = di_mag > slot.last_mag ? di_mag - slot.last_mag : slot.last_mag - di_mag;
  const DWORD period_diff = di_period > slot.last_period ? di_period - slot.last_period : slot.last_period - di_period;
  const bool needs_refresh = !slot.running || now < slot.started_ms ||
                             now - slot.started_ms >= kFfbRefreshIntervalMs;
  const bool params_changed = mag_diff >= 40 || period_diff >= 250;
  if (!needs_refresh && !params_changed) {
    return SlotResult::Ok;
  }
  DIPERIODIC periodic{di_mag, 0, 0, di_period};
  LONG directions[2]{};
  FillDirections(actuator_axis_count, directions);
  DIEFFECT eff = BuildSineEffect(actuator_axes.data(), directions, actuator_axis_count, periodic);

  const DWORD set_flags = DIEP_TYPESPECIFICPARAMS | DIEP_DURATION | (slot.running ? DIEP_NORESTART : 0u);
  HRESULT hr = slot.effect->SetParameters(&eff, set_flags);
  if (hr == DIERR_NOTACQUIRED || hr == DIERR_INPUTLOST) {
    HRESULT acq_hr = S_OK;
    if (!TryReacquireLocked(acq_hr)) {
      out_hr = acq_hr;
      return acq_hr == DIERR_OTHERAPPHASPRIO ? SlotResult::LostPrio : SlotResult::Error;
    }
    hr = slot.effect->SetParameters(&eff, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION);
  }
  if (FAILED(hr) && slot.running) {
    slot.effect->Stop();
    slot.running = false;
    slot.started_ms = 0;
    hr = slot.effect->SetParameters(&eff, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION);
  }
  if (FAILED(hr)) {
    out_hr = hr;
    return hr == DIERR_OTHERAPPHASPRIO ? SlotResult::LostPrio : SlotResult::Error;
  }
  if (!slot.running || needs_refresh) {
    // Never pass DIES_SOLO so existing centering springs and telemetry effects keep running.
    hr = slot.effect->Start(1, 0);
    if (hr == DIERR_NOTACQUIRED || hr == DIERR_INPUTLOST) {
      HRESULT acq_hr = S_OK;
      if (!TryReacquireLocked(acq_hr)) {
        out_hr = acq_hr;
        return acq_hr == DIERR_OTHERAPPHASPRIO ? SlotResult::LostPrio : SlotResult::Error;
      }
      hr = slot.effect->SetParameters(&eff, DIEP_TYPESPECIFICPARAMS | DIEP_DURATION);
      if (SUCCEEDED(hr)) hr = slot.effect->Start(1, 0);
    }
    if (FAILED(hr)) {
      out_hr = hr;
      return hr == DIERR_OTHERAPPHASPRIO ? SlotResult::LostPrio : SlotResult::Error;
    }
    slot.running = true;
    slot.started_ms = now;
  }
  slot.last_mag = di_mag;
  slot.last_period = di_period;
  ++io_submissions;
  return SlotResult::Ok;
}

DWORD LoadSystemDirectInputLocked() noexcept {
  if (create_fn) return ERROR_SUCCESS;
  if (system_create_fn) {
    create_fn = system_create_fn;
    return ERROR_SUCCESS;
  }
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&LoadSystemDirectInputLocked), &self);
  std::wstring path;
  try {
    std::wstring system_dir(MAX_PATH, L'\0');
    UINT n = GetSystemDirectoryW(system_dir.data(), static_cast<UINT>(system_dir.size()));
    if (n > system_dir.size()) {
      system_dir.resize(n);
      n = GetSystemDirectoryW(system_dir.data(), static_cast<UINT>(system_dir.size()));
    }
    if (!n || n >= system_dir.size()) return ERROR_BAD_PATHNAME;
    system_dir.resize(n);
    path = std::move(system_dir) + L"\\dinput8.dll";
  } catch (...) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  bool owned_mod = mod != nullptr && mod != self;
  if (!mod || mod == self) {
    // Under Wine basename reuse, dinput_proxy may have already loaded a private copy.
    if (mod == self) FreeLibrary(mod);
    mod = GetModuleHandleW(L"ed_real_dinput8.dll");
    owned_mod = false;
  }
  if (!mod || mod == self) return mod ? ERROR_BAD_EXE_FORMAT : GetLastError();
  const auto raw = GetProcAddress(mod, "DirectInput8Create");
  if (!raw) {
    if (owned_mod) FreeLibrary(mod);
    return ERROR_PROC_NOT_FOUND;
  }
  DInput8CreateFn fn = nullptr;
  static_assert(sizeof(fn) == sizeof(raw));
  std::memcpy(&fn, &raw, sizeof(fn));
  // Keep the system DirectInput module loaded through process exit so async
  // HID/FFB worker threads never execute unmapped code.
  system_create_fn = fn;
  create_fn = fn;
  return ERROR_SUCCESS;
}

}}  // namespace edtrace

namespace edtrace {

void DInputFfbConfigure(std::string_view device_id, bool primary, const ForceFeedbackConfig& config,
                        std::uint16_t conflict_vid, std::uint16_t conflict_pid) {
  DInputFfbSetConfig(config);
  AcquireSRWLockExclusive(&io_lock);
  conflict_vendor = conflict_vid;
  conflict_product = conflict_pid;
  GUID parsed{};
  if (DecodeDirectInputFfbId(device_id, parsed)) {
    target_guid = parsed;
    configured = true;
    primary_mode = primary;
    configured_atomic.store(true, std::memory_order_release);
  } else {
    target_guid = {};
    configured = false;
    primary_mode = false;
    configured_atomic.store(false, std::memory_order_release);
  }
  PublishStatsLocked(false);
  ReleaseSRWLockExclusive(&io_lock);
}

void DInputFfbSetConfig(const ForceFeedbackConfig& config) noexcept {
  AcquireSRWLockExclusive(&frame_lock);
  ffb_config = config;
  ReleaseSRWLockExclusive(&frame_lock);
}

DWORD DInputFfbStart() noexcept {
  AcquireSRWLockExclusive(&io_lock);
  if (!configured) {
    io_error = ERROR_NOT_SUPPORTED;
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return ERROR_NOT_SUPPORTED;
  }
  if (started) {
    ReleaseSRWLockExclusive(&io_lock);
    return ERROR_ALREADY_INITIALIZED;
  }
  stopping_flag.store(false, std::memory_order_release);
  controlled = false;
  fixture_window = nullptr;
  started = true;
  const DWORD load_err = LoadSystemDirectInputLocked();
  io_error = load_err;
  if (load_err != ERROR_SUCCESS) retry_at = GetTickCount64() + 2000;
  PublishStatsLocked(false);
  ReleaseSRWLockExclusive(&io_lock);
  return load_err;
}

DWORD DInputFfbStartControlled(DInput8CreateFn factory, HWND fixture_hwnd) noexcept {
  AcquireSRWLockExclusive(&io_lock);
  if (!configured) {
    io_error = ERROR_NOT_SUPPORTED;
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return ERROR_NOT_SUPPORTED;
  }
  if (started) {
    ReleaseSRWLockExclusive(&io_lock);
    return ERROR_ALREADY_INITIALIZED;
  }
  if (!factory) {
    io_error = ERROR_PROC_NOT_FOUND;
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return ERROR_PROC_NOT_FOUND;
  }
  stopping_flag.store(false, std::memory_order_release);
  controlled = true;
  fixture_window = fixture_hwnd;
  create_fn = factory;
  io_error = ERROR_SUCCESS;
  started = true;
  PublishStatsLocked(false);
  ReleaseSRWLockExclusive(&io_lock);
  return ERROR_SUCCESS;
}

void DInputFfbPublish(HapticFrame frame) noexcept {
  if (!configured_atomic.load(std::memory_order_acquire)) return;
  const auto now = GetTickCount64();
  AcquireSRWLockExclusive(&frame_lock);
  latest_frame = frame;
  ffb_peaks.Record(frame,now);
  frame_ms = now;
  frame_known = true;
  ReleaseSRWLockExclusive(&frame_lock);
}

bool DInputFfbPoll(bool enabled, bool desktop_focused) noexcept {
  if (!configured_atomic.load(std::memory_order_acquire)) return false;
  AcquireSRWLockExclusive(&io_lock);
  if (!started || stopping_flag.load(std::memory_order_acquire)) {
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return false;
  }
  if (!enabled || !desktop_focused) {
    StopSlotLocked(low_slot);
    StopSlotLocked(high_slot);
    if (device && acquired) {
      device->Unacquire();
      acquired = false;
    }
    ClearFrame();
    io_error = ERROR_NOT_READY;
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return false;
  }
  const HWND hwnd = CurrentProcessForegroundWindow();
  if (!hwnd) {
    StopSlotLocked(low_slot);
    StopSlotLocked(high_slot);
    if (device && acquired) {
      device->Unacquire();
      acquired = false;
    }
    ClearFrame();
    io_error = ERROR_NOT_READY;
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return false;
  }
  if (device && bound_hwnd != hwnd) {
    ReleaseDeviceLocked();
  }

  const auto now = GetTickCount64();
  if (!create_fn) {
    if (now < retry_at) {
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    const DWORD load_err = LoadSystemDirectInputLocked();
    if (load_err != ERROR_SUCCESS || !create_fn) {
      io_error = load_err;
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
  }
  if (!di8) {
    if (now < retry_at) {
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    void* obj = nullptr;
    const HRESULT hr = create_fn(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, kIidDirectInput8W, &obj, nullptr);
    if (FAILED(hr) || !obj) {
      if (obj) static_cast<IDirectInput8W*>(obj)->Release();
      io_error = FAILED(hr) ? static_cast<DWORD>(hr) : ERROR_GEN_FAILURE;
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    di8 = static_cast<IDirectInput8W*>(obj);
  }

  if (!device) {
    if (now < retry_at) {
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    HRESULT hr = di8->CreateDevice(target_guid, &device, nullptr);
    if (FAILED(hr) || !device) {
      if (device) { device->Release(); device = nullptr; }
      io_error = FAILED(hr) ? static_cast<DWORD>(hr) : ERROR_DEVICE_NOT_CONNECTED;
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    DIDEVICEINSTANCEW info{};
    info.dwSize = sizeof(info);
    usb_product = SUCCEEDED(device->GetDeviceInfo(&info)) ? DirectInputUsbProduct(info.guidProduct) : 0;
    bool conflict = conflict_vendor && conflict_product && LOWORD(usb_product) == conflict_vendor &&
                    HIWORD(usb_product) == conflict_product;
    for (unsigned i = 0; i < routing::plan.count; ++i) {
      const auto* stick = FlightStickForId(routing::plan.rows[i].id);
      if (stick && stick->matches(LOWORD(usb_product), HIWORD(usb_product))) conflict = true;
    }
    if (conflict) {
      ReleaseDeviceLocked();
      io_error = ERROR_SHARING_VIOLATION;
      retry_at = now + 5000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    hr = device->SetDataFormat(&kFfbDataFormat);
    if (FAILED(hr)) {
      ReleaseDeviceLocked();
      io_error = static_cast<DWORD>(hr);
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    AxisCollector collector{};
    hr = device->EnumObjects(&EnumActuatorAxesCallback, &collector, DIDFT_AXIS | DIDFT_FFACTUATOR);
    if (FAILED(hr)) {
      ReleaseDeviceLocked();
      io_error = static_cast<DWORD>(hr);
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    actuator_axis_count = 0;
    if (collector.has_x) actuator_axes[actuator_axis_count++] = collector.x_type;
    if (collector.has_y) actuator_axes[actuator_axis_count++] = collector.y_type;
    for (unsigned i = 0; i < collector.fallback_count && actuator_axis_count < 2; ++i) {
      actuator_axes[actuator_axis_count++] = collector.fallback[i];
    }
    if (!actuator_axis_count) {
      ReleaseDeviceLocked();
      io_error = ERROR_NOT_SUPPORTED;
      retry_at = now + 5000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    hr = device->SetCooperativeLevel(hwnd, DISCL_EXCLUSIVE | DISCL_FOREGROUND);
    if (FAILED(hr)) {
      ReleaseDeviceLocked();
      io_error = static_cast<DWORD>(hr);
      retry_at = now + 2000;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    bound_hwnd = hwnd;
  }

  if (!acquired) {
    if (now < retry_at) {
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    HRESULT hr = S_OK;
    if (!TryReacquireLocked(hr)) {
      io_error = static_cast<DWORD>(hr);
      retry_at = now + 2000;
      if (hr != DIERR_OTHERAPPHASPRIO) ReleaseDeviceLocked();
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
  }

  // Respect hardware motor power and safety kill switches when the driver exposes them.
  DWORD ff_state = 0;
  const HRESULT state_hr = device->GetForceFeedbackState(&ff_state);
  if (SUCCEEDED(state_hr)) {
    if (ff_state & DIGFFS_DEVICELOST) {
      low_slot.running = false;
      low_slot.started_ms = 0;
      high_slot.running = false;
      high_slot.started_ms = 0;
      acquired = false;
      io_error = static_cast<DWORD>(DIERR_INPUTLOST);
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    if (ff_state & (DIGFFS_POWEROFF | DIGFFS_SAFETYSWITCHOFF | DIGFFS_USERFFSWITCHOFF)) {
      StopSlotLocked(low_slot);
      StopSlotLocked(high_slot);
      io_error = ERROR_NOT_READY;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
  }

  HapticFrame frame{};
  std::uint64_t written_ms = 0;
  std::uint64_t frame_now = now;
  bool known = false;
  ForceFeedbackConfig cfg{};
  AcquireSRWLockExclusive(&frame_lock);
  written_ms = frame_ms;
  known = frame_known;
  cfg = ffb_config;
  frame_now = GetTickCount64();
  if (routing::Muted()) { ffb_peaks={}; latest_frame={}; }
  frame = ffb_peaks.Take(latest_frame,frame_now);
  ReleaseSRWLockExclusive(&frame_lock);
  cfg.SelectBase(LOWORD(usb_product), HIWORD(usb_product));

  if (!low_slot.effect) {
    if (now < retry_at) {
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    LONG directions[2]{};
    FillDirections(actuator_axis_count, directions);
    DIPERIODIC init_low{0, 0, 0, FfbDirectInputPeriodUs(cfg.low_hz)};
    DIEFFECT eff_low = BuildSineEffect(actuator_axes.data(), directions, actuator_axis_count, init_low);
    const HRESULT hr_low = device->CreateEffect(kGuidSine, &eff_low, &low_slot.effect, nullptr);
    if (FAILED(hr_low) || !low_slot.effect) {
      if (low_slot.effect) { low_slot.effect->Release(); low_slot.effect = nullptr; }
      io_error = FAILED(hr_low) ? static_cast<DWORD>(hr_low) : ERROR_GEN_FAILURE;
      retry_at = now + 2000;
      if (hr_low == DIERR_NOTACQUIRED || hr_low == DIERR_INPUTLOST) acquired = false;
      PublishStatsLocked(false);
      ReleaseSRWLockExclusive(&io_lock);
      return false;
    }
    DIPERIODIC init_high{0, 0, 0, FfbDirectInputPeriodUs(cfg.high_hz)};
    DIEFFECT eff_high = BuildSineEffect(actuator_axes.data(), directions, actuator_axis_count, init_high);
    const HRESULT hr_high = device->CreateEffect(kGuidSine, &eff_high, &high_slot.effect, nullptr);
    if (FAILED(hr_high) || !high_slot.effect) {
      if (high_slot.effect) { high_slot.effect->Release(); high_slot.effect = nullptr; }
      single_effect_mode = true;
    } else {
      single_effect_mode = false;
    }
  }

  const bool fresh = FfbSourceFresh(known, frame_now, written_ms);
  const FfbSignal sig = fresh ? MapHapticFrameToFfb(frame,cfg,routing::FfbCue(true)) : FfbSignal{};
  HRESULT slot_hr = S_OK;
  SlotResult res = SlotResult::Ok;
  if (single_effect_mode) {
    res = UpdateSlotLocked(low_slot, sig.combined_mag, sig.combined_hz, frame_now, slot_hr);
  } else {
    res = UpdateSlotLocked(low_slot, sig.low_mag, sig.low_hz, frame_now, slot_hr);
    if (res == SlotResult::Ok) {
      res = UpdateSlotLocked(high_slot, sig.high_mag, sig.high_hz, frame_now, slot_hr);
    }
  }
  if (res != SlotResult::Ok) {
    io_error = static_cast<DWORD>(slot_hr);
    retry_at = now + 2000;
    if (res == SlotResult::LostPrio) {
      low_slot.running = false;
      low_slot.started_ms = 0;
      high_slot.running = false;
      high_slot.started_ms = 0;
      acquired = false;
    } else {
      ReleaseEffectsLocked();
    }
    PublishStatsLocked(false);
    ReleaseSRWLockExclusive(&io_lock);
    return false;
  }

  io_error = ERROR_SUCCESS;
  PublishStatsLocked(true);
  ReleaseSRWLockExclusive(&io_lock);
  return true;
}

void DInputFfbStop() noexcept {
  stopping_flag.store(true, std::memory_order_release);
  ClearFrame();
  AcquireSRWLockExclusive(&io_lock);
  ReleaseAllLocked();
  started = false;
  create_fn = nullptr;
  controlled = false;
  fixture_window = nullptr;
  conflict_vendor = 0;
  conflict_product = 0;
  PublishStatsLocked(false);
  ReleaseSRWLockExclusive(&io_lock);
}

DWORD DInputFfbProduct() noexcept { return device ? usb_product : 0; }
bool DInputFfbActive() noexcept {
  return active_atomic.load(std::memory_order_acquire);
}

DInputFfbStats DInputFfbGetStats() noexcept {
  AcquireSRWLockShared(&stats_lock);
  const auto copy = stats_cached;
  ReleaseSRWLockShared(&stats_lock);
  return copy;
}

}  // namespace edtrace
