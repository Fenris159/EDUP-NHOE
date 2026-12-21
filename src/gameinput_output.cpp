#include "edtrace/feedback_mix.hpp"
#include "edtrace/gameinput_output.hpp"
#include "edtrace/haptic_frame.hpp"
#include "edtrace/gameinput_compat.hpp"
#include "edtrace/gameinput_controller_id.hpp"
#ifndef ED_CROSSOVER_COMPAT
#include "edtrace/linux_controller_output.hpp"
#endif
#include <GameInput.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gi = GameInput::v4;
namespace edtrace { namespace {
SRWLOCK cache_lock = SRWLOCK_INIT;
struct ConnectedDevice {
  gi::IGameInputDevice* device = nullptr;
  unsigned connection = 0;
  std::string id;
  std::string ffb_id;
};
std::array<ConnectedDevice, GameInputRoutingSnapshot::device_capacity> devices{};
unsigned next_connection = 0;
gi::IGameInput* input = nullptr;
gi::IGameInputDevice* selected = nullptr;  // Separate owned reference.
gi::GameInputCallbackToken token = 0;
std::atomic<DWORD> error{ERROR_NOT_READY};
std::atomic<bool> initialized{false};
std::atomic<std::uintptr_t> runtime_base{0};
std::atomic<std::size_t> runtime_size{0};
bool enabled = false, foreground = false, stopped = false, sampling = false;
bool controlled = false;
bool overflowed = false;
unsigned connected_slots = 1;
MotorBackend native_output = nullptr;
unsigned matches = 0;
std::string selection = "auto";
bool explicit_choice = false, steam_virtual_fallback = false, vid_pid_fallback = false;
bool saved_vid_pid_valid = false;
std::uint16_t saved_vendor = 0, saved_product = 0;
#ifndef ED_CROSSOVER_COMPAT
bool windows_choice = false;
#endif
bool linux_output = false;
bool linux_direct_hid = false;
#ifndef ED_CROSSOVER_COMPAT
SRWLOCK linux_lock = SRWLOCK_INIT;
std::wstring linux_directory;
bool linux_running = false, linux_ever_polled = false;
unsigned linux_launch_attempts = 0;
std::uint64_t linux_retry_at = 0;
DWORD linux_last_error = ERROR_SUCCESS;
std::atomic<unsigned> linux_motors_active{0};
#endif
std::atomic<bool> stopping_flag{false};
std::atomic<GameInputVrFocusQuery> vr_focus_query{nullptr};
static_assert(std::atomic<GameInputVrFocusQuery>::is_always_lock_free);
unsigned linux_motors = 0, linux_backend_error = 0;
DWORD linux_error = ERROR_SUCCESS;
std::uint64_t submissions = 0, stops = 0;
std::uint64_t trigger_submissions = 0;

// GameInput Force Feedback state.
// Lock order: cache_lock and ffb_io_lock are NEVER nested; ffb_frame_lock is a
// leaf lock held only for nanoseconds to copy HapticFrame / ForceFeedbackConfig.
SRWLOCK ffb_frame_lock = SRWLOCK_INIT;
SRWLOCK ffb_io_lock = SRWLOCK_INIT;
std::string ffb_target_id;
bool ffb_configured = false, ffb_primary = false, ffb_mirror = false, ffb_vid_pid_fallback = false;
bool ffb_vid_pid_valid = false;
std::uint16_t ffb_vendor = 0, ffb_product = 0;
bool auto_rumble_allowed = true;
std::atomic<bool> ffb_configured_atomic{false};
std::atomic<bool> ffb_active_atomic{false};
HapticFrame ffb_latest_frame{};
routing::PulseWindow ffb_peaks;
std::uint64_t ffb_frame_ms = 0;
bool ffb_frame_known = false;
ForceFeedbackConfig ffb_config{};
gi::IGameInputDevice* ffb_selected_device = nullptr;  // Under cache_lock; separate owned ref.
unsigned ffb_matches = 0;
bool ffb_active_cached = false;
unsigned ffb_motors_cached = 0, ffb_effects_cached = 0;
DWORD ffb_error_cached = ERROR_NOT_READY;
std::uint64_t ffb_submissions_cached = 0, ffb_stops_cached = 0;

struct FfbEffectSlot {
  gi::IGameInputForceFeedbackEffect* effect = nullptr;
  bool running = false;
  std::uint64_t started_ms = 0;
  float last_mag = 0.0f;
  float last_hz = 0.0f;
};
gi::IGameInputDevice* ffb_io_device = nullptr;  // Under ffb_io_lock; separate owned ref.
std::uint32_t ffb_motor_count = 0;
std::uint32_t ffb_motor_index = 0;
std::uint32_t ffb_axis_mask = 0;
gi::GameInputForceFeedbackEffectKind ffb_effect_kind = gi::GameInputForceFeedbackSineWave;
bool ffb_motor_supported = false;
bool ffb_single_effect_mode = false;
std::uint64_t ffb_retry_at = 0;
FfbEffectSlot ffb_low_slot{};
FfbEffectSlot ffb_high_slot{};
DWORD ffb_io_error = ERROR_NOT_READY;
std::uint64_t ffb_io_submissions = 0, ffb_io_stops = 0;

std::string NormalizeId(std::string_view value) {
  std::string out(value);
  std::transform(out.begin(), out.end(), out.begin(), ControllerLower);
  return out;
}

bool DesktopFocused() noexcept {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}
bool VrFocused() noexcept {
  const auto query = vr_focus_query.load(std::memory_order_acquire);
  return query && query();
}

void ClearFfbFrame() noexcept {
  AcquireSRWLockExclusive(&ffb_frame_lock);
  ffb_latest_frame = {};
  ffb_peaks = {};
  ffb_frame_ms = 0;
  ffb_frame_known = false;
  ReleaseSRWLockExclusive(&ffb_frame_lock);
}

void RecordFfbFrame(HapticFrame frame) noexcept {
  const auto now = GetTickCount64();
  AcquireSRWLockExclusive(&ffb_frame_lock);
  ffb_latest_frame = frame;
  ffb_peaks.Record(frame,now);
  ffb_frame_ms = now;
  ffb_frame_known = true;
  ReleaseSRWLockExclusive(&ffb_frame_lock);
}

gi::GameInputForceFeedbackParams BuildPeriodicParams(
    gi::GameInputForceFeedbackEffectKind kind, std::uint32_t axis_mask,
    float magnitude, float frequency) noexcept {
  gi::GameInputForceFeedbackParams params{};
  params.kind = kind;
  gi::GameInputForceFeedbackPeriodicParams periodic{};
  periodic.envelope.attackDuration = 0;
  periodic.envelope.sustainDuration = kFfbEffectDurationUs;
  periodic.envelope.releaseDuration = 0;
  periodic.envelope.attackGain = 1.0f;
  periodic.envelope.sustainGain = 1.0f;
  periodic.envelope.releaseGain = 1.0f;
  periodic.envelope.playCount = 1;
  periodic.envelope.repeatDelay = 0;
  const auto axes = MapFfbAxes(axis_mask, magnitude);
  periodic.magnitude.linearX = axes.linear_x;
  periodic.magnitude.linearY = axes.linear_y;
  periodic.magnitude.linearZ = axes.linear_z;
  periodic.magnitude.angularX = axes.angular_x;
  periodic.magnitude.angularY = axes.angular_y;
  periodic.magnitude.angularZ = axes.angular_z;
  periodic.magnitude.normal = axes.normal;
  periodic.frequency = frequency;
  periodic.phase = 0.0f;
  periodic.bias = 0.0f;
  switch (kind) {
    case gi::GameInputForceFeedbackTriangleWave: params.data.triangleWave = periodic; break;
    case gi::GameInputForceFeedbackSquareWave: params.data.squareWave = periodic; break;
    default: params.data.sineWave = periodic; break;
  }
  return params;
}

void StopFfbSlotLocked(FfbEffectSlot& slot) noexcept {
  if (slot.effect && slot.running) {
    slot.effect->SetState(gi::GameInputFeedbackStopped);
    slot.running = false;
    slot.started_ms = 0;
    slot.last_mag = 0.0f;
    ++ffb_io_stops;
  }
}

void ReleaseFfbEffectsLocked() noexcept {
  StopFfbSlotLocked(ffb_low_slot);
  StopFfbSlotLocked(ffb_high_slot);
  if (ffb_low_slot.effect) { ffb_low_slot.effect->Release(); ffb_low_slot = {}; }
  if (ffb_high_slot.effect) { ffb_high_slot.effect->Release(); ffb_high_slot = {}; }
  ffb_single_effect_mode = false;
}

void TeardownFfbIoLocked() noexcept {
  ReleaseFfbEffectsLocked();
  if (ffb_io_device) { ffb_io_device->Release(); ffb_io_device = nullptr; }
  ffb_motor_count = 0;
  ffb_motor_index = 0;
  ffb_axis_mask = 0;
  ffb_motor_supported = false;
  ffb_retry_at = 0;
  ffb_active_atomic.store(false, std::memory_order_release);
}

bool SelectFfbMotorLocked(gi::IGameInputDevice& device) noexcept {
  ffb_motor_count = device.GetForceFeedbackMotorCount();
  ffb_motor_supported = false;
  ffb_motor_index = 0;
  ffb_axis_mask = 0;
  if (!ffb_motor_count) return false;
  std::array<gi::GameInputForceFeedbackMotorInfo, 8> infos{};
  const auto limit = std::min<std::uint32_t>(ffb_motor_count, static_cast<std::uint32_t>(infos.size()));
  const auto reported = std::min(limit, device.GetForceFeedbackMotorInfo(limit, infos.data()));
  for (std::uint32_t i = 0; i < reported; ++i) {
    const auto axes = static_cast<std::uint32_t>(infos[i].supportedAxes);
    if (!axes) continue;
    if (infos[i].isSineWaveEffectSupported) {
      ffb_effect_kind = gi::GameInputForceFeedbackSineWave;
    } else if (infos[i].isTriangleWaveEffectSupported) {
      ffb_effect_kind = gi::GameInputForceFeedbackTriangleWave;
    } else if (infos[i].isSquareWaveEffectSupported) {
      ffb_effect_kind = gi::GameInputForceFeedbackSquareWave;
    } else {
      continue;
    }
    ffb_motor_index = i;
    ffb_axis_mask = axes;
    ffb_motor_supported = true;
    return true;
  }
  return false;
}

bool UpdateFfbSlotLocked(FfbEffectSlot& slot, float mag, float hz, std::uint64_t now) noexcept {
  if (!slot.effect) return true;
  if (mag <= 0.0f) {
    StopFfbSlotLocked(slot);
    return true;
  }
  const bool hardware_running = slot.running && slot.effect->GetState() == gi::GameInputFeedbackRunning;
  const bool needs_refresh = !hardware_running || now < slot.started_ms ||
                             now - slot.started_ms >= kFfbRefreshIntervalMs;
  const bool params_changed = std::fabs(mag - slot.last_mag) >= 0.004f ||
                              std::fabs(hz - slot.last_hz) >= 0.25f;
  if (!needs_refresh && !params_changed) {
    return true;
  }
  const auto params = BuildPeriodicParams(ffb_effect_kind, ffb_axis_mask, mag, hz);
  bool ok = slot.effect->SetParams(&params);
  if (!ok && slot.running) {
    slot.effect->SetState(gi::GameInputFeedbackStopped);
    slot.running = false;
    ok = slot.effect->SetParams(&params);
  }
  if (!ok) return false;
  if (!slot.running || needs_refresh) {
    slot.effect->SetState(gi::GameInputFeedbackRunning);
    slot.running = true;
    slot.started_ms = now;
  }
  slot.last_mag = mag;
  slot.last_hz = hz;
  ++ffb_io_submissions;
  return true;
}

struct FfbPollResult {
  bool active = false;
  unsigned motors = 0, effects = 0;
  DWORD error = ERROR_NOT_READY;
  std::uint64_t submissions = 0, stops = 0;
};

// Consumes one owned reference to candidate (may be nullptr).
FfbPollResult ServiceGameInputFfb(gi::IGameInputDevice* candidate) noexcept {
  FfbPollResult result{};
  AcquireSRWLockExclusive(&ffb_io_lock);
  if (stopping_flag.load(std::memory_order_acquire) || !candidate) {
    if (candidate) candidate->Release();
    TeardownFfbIoLocked();
    ffb_io_error = candidate ? ERROR_OPERATION_ABORTED : ERROR_DEVICE_NOT_CONNECTED;
    result = {false, 0, 0, ffb_io_error, ffb_io_submissions, ffb_io_stops};
    ReleaseSRWLockExclusive(&ffb_io_lock);
    return result;
  }
  const auto now = GetTickCount64();
  if (candidate != ffb_io_device) {
    TeardownFfbIoLocked();
    ffb_io_device = candidate;  // Takes ownership of caller's AddRef.
    if (!SelectFfbMotorLocked(*ffb_io_device)) {
      ffb_io_error = ERROR_NOT_SUPPORTED;
      ffb_retry_at = now + 2000;
    } else {
      ffb_io_error = ERROR_SUCCESS;
    }
  } else {
    candidate->Release();
  }
  if (!ffb_motor_supported) {
    if (now >= ffb_retry_at) {
      if (SelectFfbMotorLocked(*ffb_io_device)) {
        ffb_io_error = ERROR_SUCCESS;
      } else {
        ffb_io_error = ERROR_NOT_SUPPORTED;
        ffb_retry_at = now + 2000;
      }
    }
    if (!ffb_motor_supported) {
      ffb_active_atomic.store(false, std::memory_order_release);
      result = {false, ffb_motor_count, 0, ffb_io_error, ffb_io_submissions, ffb_io_stops};
      ReleaseSRWLockExclusive(&ffb_io_lock);
      return result;
    }
  }
  if (!ffb_io_device->IsForceFeedbackMotorPoweredOn(ffb_motor_index)) {
    StopFfbSlotLocked(ffb_low_slot);
    StopFfbSlotLocked(ffb_high_slot);
    ffb_io_error = ERROR_NOT_READY;
    ffb_active_atomic.store(false, std::memory_order_release);
    const unsigned effects = (ffb_low_slot.effect ? 1u : 0u) + (ffb_high_slot.effect ? 1u : 0u);
    result = {false, ffb_motor_count, effects, ffb_io_error, ffb_io_submissions, ffb_io_stops};
    ReleaseSRWLockExclusive(&ffb_io_lock);
    return result;
  }
  HapticFrame frame{};
  std::uint64_t frame_ms = 0;
  std::uint64_t frame_now = now;
  bool frame_known = false;
  ForceFeedbackConfig cfg{};
  AcquireSRWLockExclusive(&ffb_frame_lock);
  frame_ms = ffb_frame_ms;
  frame_known = ffb_frame_known;
  cfg = ffb_config;
  frame_now = GetTickCount64();
  if (routing::Muted()) { ffb_peaks={}; ffb_latest_frame={}; }
  frame = ffb_peaks.Take(ffb_latest_frame,frame_now);
  ReleaseSRWLockExclusive(&ffb_frame_lock);
  cfg.SelectBase(ffb_io_device->GetVendorId(), ffb_io_device->GetProductId());

  if (!ffb_low_slot.effect) {
    if (now < ffb_retry_at) {
      ffb_active_atomic.store(false, std::memory_order_release);
      result = {false, ffb_motor_count, 0, ffb_io_error, ffb_io_submissions, ffb_io_stops};
      ReleaseSRWLockExclusive(&ffb_io_lock);
      return result;
    }
    const auto init_low = BuildPeriodicParams(
        ffb_effect_kind, ffb_axis_mask, 0.0f,
        ClampFfbFrequency(cfg.low_hz, kFfbMinLowHz, kFfbMaxLowHz, 20.0f));
    const HRESULT hr_low = ffb_io_device->CreateForceFeedbackEffect(
        ffb_motor_index, &init_low, &ffb_low_slot.effect);
    if (FAILED(hr_low) || !ffb_low_slot.effect) {
      if (ffb_low_slot.effect) { ffb_low_slot.effect->Release(); ffb_low_slot.effect = nullptr; }
      ffb_io_error = FAILED(hr_low) ? static_cast<DWORD>(hr_low) : ERROR_GEN_FAILURE;
      ffb_retry_at = now + 2000;
      ffb_active_atomic.store(false, std::memory_order_release);
      result = {false, ffb_motor_count, 0, ffb_io_error, ffb_io_submissions, ffb_io_stops};
      ReleaseSRWLockExclusive(&ffb_io_lock);
      return result;
    }
    const auto init_high = BuildPeriodicParams(
        ffb_effect_kind, ffb_axis_mask, 0.0f,
        ClampFfbFrequency(cfg.high_hz, kFfbMinHighHz, kFfbMaxHighHz, 52.0f));
    const HRESULT hr_high = ffb_io_device->CreateForceFeedbackEffect(
        ffb_motor_index, &init_high, &ffb_high_slot.effect);
    if (FAILED(hr_high) || !ffb_high_slot.effect) {
      if (ffb_high_slot.effect) { ffb_high_slot.effect->Release(); ffb_high_slot.effect = nullptr; }
      ffb_single_effect_mode = true;
    } else {
      ffb_single_effect_mode = false;
    }
    ffb_io_error = ERROR_SUCCESS;
  }

  const bool fresh = FfbSourceFresh(frame_known, frame_now, frame_ms);
  const FfbSignal sig = fresh ? MapHapticFrameToFfb(frame,cfg,routing::FfbCue(false)) : FfbSignal{};
  bool ok = true;
  if (ffb_single_effect_mode) {
    ok = UpdateFfbSlotLocked(ffb_low_slot, sig.combined_mag, sig.combined_hz, frame_now);
  } else {
    ok = UpdateFfbSlotLocked(ffb_low_slot, sig.low_mag, sig.low_hz, frame_now) &&
         UpdateFfbSlotLocked(ffb_high_slot, sig.high_mag, sig.high_hz, frame_now);
  }
  if (!ok) {
    ReleaseFfbEffectsLocked();
    ffb_io_error = ERROR_WRITE_FAULT;
    ffb_retry_at = now + 2000;
    ffb_active_atomic.store(false, std::memory_order_release);
    result = {false, ffb_motor_count, 0, ffb_io_error, ffb_io_submissions, ffb_io_stops};
    ReleaseSRWLockExclusive(&ffb_io_lock);
    return result;
  }
  ffb_io_error = ERROR_SUCCESS;
  ffb_active_atomic.store(true, std::memory_order_release);
  const unsigned effects = (ffb_low_slot.effect ? 1u : 0u) + (ffb_high_slot.effect ? 1u : 0u);
  result = {true, ffb_motor_count, effects, ffb_io_error, ffb_io_submissions, ffb_io_stops};
  ReleaseSRWLockExclusive(&ffb_io_lock);
  return result;
}

// A changed port can identify a route only if both the plan and hardware are unambiguous.
gi::IGameInputDevice* MovedRouteLocked(std::string_view id, bool ffb) noexcept {
  std::uint16_t vid{}, pid{};
  if (!ExtractControllerVidPid(id, vid, pid)) return nullptr;
  for (unsigned i = 0; i < routing::plan.count; ++i) {
    const std::string_view other(routing::plan.rows[i].id);
    std::uint16_t v{}, p{};
    if (other != id && ExtractControllerVidPid(other, v, p) && v == vid && p == pid) return nullptr;
  }
  gi::IGameInputDevice* match = nullptr;
  for (const auto& entry : devices) {
    auto* dev = entry.device;
    if (!dev || !dev->IsConnected() || dev->GetVendorId() != vid || dev->GetProductId() != pid) continue;
    if (ffb ? !dev->GetForceFeedbackMotorCount() : !(dev->GetSupportedRumbleMotors() & 3u)) continue;
    if (match || routing::plan.Find(entry.id) >= 0 || routing::plan.Find(entry.ffb_id) >= 0) return nullptr;
    match = dev;
  }
  return match;
}

gi::IGameInputDevice* UniqueFfbLocked() noexcept {
  ffb_matches = 0;
  ffb_vid_pid_fallback = false;
  if (!ffb_configured || overflowed || ffb_target_id.empty()) return nullptr;
  gi::IGameInputDevice* candidate = nullptr;
  for (const auto& entry : devices) {
    if (!entry.device || !entry.device->IsConnected()) continue;
    if (entry.ffb_id != ffb_target_id) continue;
    ++ffb_matches;
    candidate = entry.device;
  }
  if (ffb_matches == 1) return candidate;
  if (ffb_matches > 1) return nullptr;
  if (selection == "multi") {
    candidate = MovedRouteLocked(ffb_target_id, true);
    ffb_vid_pid_fallback = candidate != nullptr;
    ffb_matches = candidate ? 1 : 0;
    return candidate;
  }
  if (ffb_vid_pid_valid) {
    unsigned vid_pid_matches = 0;
    gi::IGameInputDevice* vid_pid_candidate = nullptr;
    for (const auto& entry : devices) {
      if (!entry.device || !entry.device->IsConnected()) continue;
      if (!entry.device->GetForceFeedbackMotorCount()) continue;
      if (entry.device->GetVendorId() != ffb_vendor || entry.device->GetProductId() != ffb_product) continue;
      ++vid_pid_matches;
      vid_pid_candidate = entry.device;
    }
    if (vid_pid_matches == 1) {
      ffb_matches = 1;
      ffb_vid_pid_fallback = true;
      return vid_pid_candidate;
    }
    if (vid_pid_matches > 1) {
      ffb_matches = vid_pid_matches;
    }
  }
  return nullptr;
}

void DetachSelected(gi::IGameInputDevice*& prev, bool& zero_native) noexcept {
  prev = selected;
  selected = nullptr;
  steam_virtual_fallback = false;
  vid_pid_fallback = false;
  zero_native = false;
  if (!prev) return;
  std::uint32_t index = 99;
  if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned && prev->IsConnected() &&
      prev->GetXInputDeviceIndex(&index) && index == 0) {
    zero_native = true;
  }
}
void FinalizeStopSelected(gi::IGameInputDevice* prev, bool zero_native) noexcept {
  if (!prev) return;
  const gi::GameInputRumbleParams zero{};
  prev->SetRumbleState(&zero);
  if (zero_native && native_output) {
    XINPUT_VIBRATION native_zero{};
    native_output(0, &native_zero);
  }
  prev->Release();
}
struct UniqueMatch {
  gi::IGameInputDevice* device = nullptr;
  bool steam_virtual = false;
  bool vid_pid = false;
};
UniqueMatch Unique() noexcept {
  matches = 0;
  if (overflowed) return {};
  if (explicit_choice) {
    if (ffb_primary || selection == "multi") return {};
    gi::IGameInputDevice* candidate = nullptr;
#ifndef ED_CROSSOVER_COMPAT
    unsigned connected_rumble_count = 0;
    gi::IGameInputDevice* sole_rumble_device = nullptr;
#endif
    for (const auto& entry : devices) {
      if (!entry.device || !entry.device->IsConnected()) continue;
      const auto motors = entry.device->GetSupportedRumbleMotors();
#ifndef ED_CROSSOVER_COMPAT
      if ((motors & 3u) && (entry.device->GetSupportedInput() & gi::GameInputKindGamepad)) {
        ++connected_rumble_count;
        sole_rumble_device = entry.device;
      }
#endif
      if (entry.id != selection) continue;
      ++matches;
      if (motors & 3u) candidate = entry.device;
    }
    if (matches == 1) return {candidate, false, false};
    if (matches > 1) return {};
    // When the same saved controller reconnects on a different USB port or
    // between USB cable and Xbox Wireless Adapter, its Windows PnP path changes
    // while VID:PID stays identical. Fall back only when that VID:PID matches
    // uniquely across connected devices.
    if (saved_vid_pid_valid) {
      unsigned vid_pid_matches = 0;
      gi::IGameInputDevice* vid_pid_candidate = nullptr;
      for (const auto& entry : devices) {
        if (!entry.device || !entry.device->IsConnected()) continue;
        if (entry.device->GetVendorId() != saved_vendor || entry.device->GetProductId() != saved_product) continue;
        ++vid_pid_matches;
        if (entry.device->GetSupportedRumbleMotors() & 3u) vid_pid_candidate = entry.device;
      }
      if (vid_pid_matches == 1) {
        matches = 1;
        return {vid_pid_candidate, false, vid_pid_candidate != nullptr};
      }
      if (vid_pid_matches > 1) {
        matches = vid_pid_matches;
        return {};
      }
    }
#ifndef ED_CROSSOVER_COMPAT
    // On Windows, Steam Input can hide a saved physical controller from the game
    // and present only Valve's virtual gamepad (28de:11ff) on XInput slot 0.
    // Non-rumble peripherals (flight sticks, throttles) do not disqualify it.
    if (!linux_output && windows_choice && connected_rumble_count == 1 && connected_slots == 1u && sole_rumble_device) {
      std::uint32_t index = 99;
      if (sole_rumble_device->GetVendorId() == 0x28de && sole_rumble_device->GetProductId() == 0x11ff &&
          sole_rumble_device->GetXInputDeviceIndex(&index) && index == 0 &&
          (sole_rumble_device->GetSupportedRumbleMotors() & 3u) == 3u) {
        matches = 1;
        return {sole_rumble_device, true, false};
      }
    }
#endif
    return {};
  }
  if (!auto_rumble_allowed) return {};
  // Use the matching controller when the independently verified Xbox HID
  // transport is active. The compatibility policy owns any secondary-slot
  // exception for an Elite displaced by a virtual controller.
  if (auto* compat = static_cast<gi::IGameInputDevice*>(GameInputCompatSelectedDevice()); compat && connected_slots) {
    for (const auto& entry : devices) {
      auto* device = entry.device;
      if (device == compat && device->IsConnected() && (device->GetSupportedRumbleMotors() & 15) == 15) {
        matches = 1;
        return {device, false, false};
      }
    }
  }
  // An enumerated controller is only an ordinary output target when it
  // belongs to Elite's live primary XInput slot.
  if (!(connected_slots & 1u)) return {};
  gi::IGameInputDevice* candidate = nullptr;
  for (const auto& entry : devices) {
    auto* device = entry.device;
    if (!device || !device->IsConnected()) continue;
    std::uint32_t index = 99;
    if (!device->GetXInputDeviceIndex(&index) || index != 0) continue;
    ++matches;
    if ((device->GetSupportedRumbleMotors() & 3u) == 3u) candidate = device;
  }
  // A motor capability difference cannot resolve two devices claiming one slot.
  return {matches == 1 ? candidate : nullptr, false, false};
}
void CALLBACK Device(gi::GameInputCallbackToken, void*, gi::GameInputDeviceEvent event, gi::IGameInputDevice* device) noexcept {
  gi::IGameInputDevice* released = nullptr;
  AcquireSRWLockExclusive(&cache_lock);
  if (!stopped) {
    if (event == gi::GameInputDeviceEventConnected || event == gi::GameInputDeviceEventXInputIndexUpdated) {
      bool found = false; for (const auto& item : devices) if (item.device == device) found = true;
      if (!found && (event == gi::GameInputDeviceEventConnected || device->IsConnected())) {
        std::string id;
        std::string ffb_id;
        if (explicit_choice) {
          try { id = GameInputControllerId(*device); } catch (...) { overflowed = true; }
        }
        if (ffb_configured) {
          try { ffb_id = GameInputFfbControllerId(*device); } catch (...) { overflowed = true; }
        }
        // Filter out unrelated non-output peripherals (button boxes, MFDs,
        // pedals, vJoy devices) so sim pits with >16 HID devices never
        // overflow the output device table.
        bool relevant = (device->GetSupportedRumbleMotors() & 3u) != 0 ||
                        device->GetForceFeedbackMotorCount() > 0 ||
                        (explicit_choice && !id.empty() && id == selection) ||
                        (ffb_configured && !ffb_id.empty() && ffb_id == ffb_target_id);
        if (!relevant) {
          std::uint32_t xslot = 99;
          if (device->GetXInputDeviceIndex(&xslot) && xslot == 0) relevant = true;
        }
        if (!relevant && (saved_vid_pid_valid || ffb_vid_pid_valid)) {
          const auto vid = device->GetVendorId();
          const auto pid = device->GetProductId();
          if ((saved_vid_pid_valid && vid == saved_vendor && pid == saved_product) ||
              (ffb_vid_pid_valid && vid == ffb_vendor && pid == ffb_product)) {
            relevant = true;
          }
        }
        if (relevant) {
          bool added = false;
          for (auto& slot : devices) {
            if (slot.device) continue;
            device->AddRef(); slot = {device, ++next_connection, std::move(id), std::move(ffb_id)}; added = true; break;
          }
          if (!added) overflowed = true;  // Untracked duplicates must never look unique.
        }
      }
    } else if (event == gi::GameInputDeviceEventDisconnected) {
      for (auto& slot : devices) if (slot.device == device) { released = slot.device; slot = {}; break; }
    }
  }
  ReleaseSRWLockExclusive(&cache_lock);
  if (released) released->Release();
}
DWORD Start(GameInputFactory factory) noexcept {
  if (input || initialized.load()) return ERROR_ALREADY_INITIALIZED;
  if (!factory) { error.store(ERROR_PROC_NOT_FOUND); return ERROR_PROC_NOT_FOUND; }
  void* object = nullptr;
  const HRESULT result = factory(gi::IID_IGameInput, &object);
  if (FAILED(result) || !object) {
    if (object) static_cast<gi::IGameInput*>(object)->Release();
    const DWORD failure = FAILED(result) ? static_cast<DWORD>(result) : ERROR_INVALID_DATA;
    error.store(failure); return failure;
  }
  input = static_cast<gi::IGameInput*>(object);
  const HRESULT registration = input->RegisterDeviceCallback(nullptr, kGameInputControllerKinds, nullptr, Device, &token);
  if (FAILED(registration)) {
    input->Release(); input = nullptr;
    error.store(static_cast<DWORD>(registration)); return static_cast<DWORD>(registration);
  }
  initialized.store(true, std::memory_order_release); error.store(ERROR_SUCCESS);
  return ERROR_SUCCESS;
}
}}

namespace edtrace {
void GameInputOutputConfigure(std::string_view id, const std::wstring& directory) {
  // Configuration precedes callback registration and is fixed for this session.
  selection = NormalizeId(id);
  explicit_choice = selection != "auto";
  steam_virtual_fallback = false;
  vid_pid_fallback = false;
  saved_vendor = 0;
  saved_product = 0;
  saved_vid_pid_valid = IsGameInputRumbleId(selection) && ExtractControllerVidPid(selection, saved_vendor, saved_product);
#ifdef ED_CROSSOVER_COMPAT
  // CrossOver polls GameInput under mixer_lock; keep FFB disabled there so
  // Wwise audio threads never wait on driver effect calls.
  ffb_primary = false;
#else
  ffb_primary = IsGameInputFfbId(selection);
#endif
  ffb_mirror = false;
  ffb_vid_pid_fallback = false;
  auto_rumble_allowed = true;
  ffb_target_id = ffb_primary ? selection : std::string{};
  ffb_vendor = 0;
  ffb_product = 0;
  ffb_vid_pid_valid = ffb_primary && ExtractControllerVidPid(ffb_target_id, ffb_vendor, ffb_product);
  ffb_configured = ffb_primary;
  ffb_configured_atomic.store(ffb_configured, std::memory_order_release);
#ifndef ED_CROSSOVER_COMPAT
  windows_choice = IsGameInputRumbleId(selection);
  linux_output = IsLinuxControllerId(selection);
  if (linux_output) linux_directory = directory;
#else
  (void)directory;
#endif
}

void GameInputOutputConfigureFfb(std::string_view mirror_id, const ForceFeedbackConfig& config,
                                 bool allow_auto_rumble) {
  GameInputOutputSetFfbConfig(config);
  auto_rumble_allowed = allow_auto_rumble;
#ifdef ED_CROSSOVER_COMPAT
  (void)mirror_id;
#else
  const std::string normalized = NormalizeId(mirror_id);
  if (!ffb_primary && IsGameInputFfbId(normalized)) {
    ffb_mirror = true;
    ffb_target_id = normalized;
    ffb_vendor = 0;
    ffb_product = 0;
    ffb_vid_pid_valid = ExtractControllerVidPid(ffb_target_id, ffb_vendor, ffb_product);
    ffb_configured = true;
    ffb_configured_atomic.store(true, std::memory_order_release);
  }
#endif
}

void GameInputOutputSetFfbConfig(const ForceFeedbackConfig& config) noexcept {
  AcquireSRWLockExclusive(&ffb_frame_lock);
  ffb_config = config;
  ReleaseSRWLockExclusive(&ffb_frame_lock);
}

void GameInputOutputPublishFfb(HapticFrame frame) noexcept {
  if (!ffb_configured_atomic.load(std::memory_order_acquire)) return;
  RecordFfbFrame(frame);
}

bool GameInputOutputFfbActive() noexcept {
  return ffb_active_atomic.load(std::memory_order_acquire);
}

void GameInputOutputSetVrFocusQuery(GameInputVrFocusQuery query) noexcept {
  vr_focus_query.store(query, std::memory_order_release);
  GameInputCompatSetVrFocusQuery(query);
}

DWORD GameInputOutputStart(const std::wstring& path, MotorBackend original) noexcept {
  native_output = original;
  // The host verifies the exact provided runtime/helper SHA-256 before this.
  HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!module) { const auto failure = GetLastError(); error.store(failure); return failure; }
  const auto base = reinterpret_cast<std::uintptr_t>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  runtime_size.store(nt->OptionalHeader.SizeOfImage, std::memory_order_release);
  runtime_base.store(base, std::memory_order_release);
  const auto raw = GetProcAddress(module, "GameInputInitialize"); GameInputFactory factory{};
  std::memcpy(&factory, &raw, sizeof(factory));
  // Keep the runtime loaded through process exit: its own asynchronous output
  // workers can still call the original XInput path after callback removal.
  const DWORD result = Start(factory);
  if (!result && !explicit_choice && auto_rumble_allowed) GameInputCompatStart(module, input);
  return result;
}
DWORD GameInputOutputStartControlled(GameInputFactory factory) noexcept { controlled = true; return Start(factory); }
bool GameInputOutputPoll(bool requested, bool focused, unsigned slots) noexcept {
  if (!explicit_choice && auto_rumble_allowed) GameInputCompatPoll();
#ifndef ED_CROSSOVER_COMPAT
  unsigned polled_linux_motors = 0, polled_linux_backend_error = 0;
  bool polled_linux_direct_hid = false;
  DWORD polled_linux_error = ERROR_SUCCESS;
  bool has_linux_update = false;
  if (linux_output && !stopping_flag.load(std::memory_order_acquire)) {
    AcquireSRWLockExclusive(&linux_lock);
    if (!stopping_flag.load(std::memory_order_acquire)) {
      const auto now = GetTickCount64();
      const unsigned attempt_limit = linux_ever_polled ? 20u : 3u;
      if (!linux_running && linux_last_error != ERROR_NOT_SUPPORTED && now >= linux_retry_at &&
          linux_launch_attempts < attempt_limit) {
        ++linux_launch_attempts;
        try { linux_last_error = StartLinuxControllerOutput(linux_directory, selection); }
        catch (...) { linux_last_error = ERROR_NOT_ENOUGH_MEMORY; }
        linux_running = linux_last_error == ERROR_SUCCESS;
        linux_retry_at = now + 10000;
      }
      polled_linux_error = linux_last_error;
      const bool linux_focused = focused || VrFocused();
      const auto status = PollLinuxControllerOutput(requested && linux_focused && !stopping_flag.load(std::memory_order_acquire));
      if (status.polled) linux_ever_polled = true;
      polled_linux_motors = status.motors;
      polled_linux_backend_error = status.error;
      polled_linux_direct_hid = status.direct_hid;
      if (status.timed_out) {
        StopLinuxControllerOutput();
        linux_running = false;
        linux_last_error = ERROR_TIMEOUT;
        polled_linux_error = linux_last_error;
        linux_retry_at = now + 10000;
      }
      linux_motors_active.store(polled_linux_motors, std::memory_order_release);
      has_linux_update = true;
    }
    ReleaseSRWLockExclusive(&linux_lock);
  }
#endif
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  bool new_zero_native = false;
  gi::IGameInputDevice* prev_ffb_selected = nullptr;
  gi::IGameInputDevice* ffb_candidate_ref = nullptr;
  bool run_ffb_poll = false;
  bool ffb_primary_local = false;
  AcquireSRWLockExclusive(&cache_lock);
#ifndef ED_CROSSOVER_COMPAT
  if (has_linux_update && !stopped) {
    linux_motors = polled_linux_motors;
    linux_backend_error = polled_linux_backend_error;
    linux_direct_hid = polled_linux_direct_hid;
    linux_error = polled_linux_error;
  }
#endif
  enabled = requested && initialized.load(std::memory_order_acquire) && !stopped;
  foreground = focused;
  const bool live_focused = foreground || VrFocused();
  connected_slots = slots;
  const auto match = enabled ? Unique() : UniqueMatch{};
  const bool sample = match.device && routing::Pulsing(selection);
  auto* candidate = live_focused || sample ? match.device : nullptr;
  if (!enabled) matches = 0;
  if (candidate != selected) {
    DetachSelected(prev_selected, prev_zero_native);
    if (prev_selected) ++stops;
    if (candidate) {
      std::uint32_t index = 99;
      if (!explicit_choice && native_output && !GameInputCompatGetStats().output_owned &&
          candidate->GetXInputDeviceIndex(&index) && index == 0) {
        new_zero_native = true;
      }
      candidate->AddRef(); selected = candidate;
    }
  }
  if (selected && (sample || sampling)) {
    const auto f = sample ? routing::pulse.Pad(selected->GetSupportedRumbleMotors()) : HapticFrame{};
    const gi::GameInputRumbleParams value{f.low,f.high,f.left,f.right};
    gameinput_preview = sample ? &value : nullptr;
    selected->SetRumbleState(&value);
    gameinput_preview = nullptr;
  }
  sampling = sample;
  steam_virtual_fallback = selected != nullptr && match.steam_virtual;
  vid_pid_fallback = selected != nullptr && match.vid_pid;

  if (ffb_configured) {
    run_ffb_poll = true;
    ffb_primary_local = ffb_primary;
    auto* ffb_match = enabled ? UniqueFfbLocked() : nullptr;
    auto* ffb_candidate = live_focused ? ffb_match : nullptr;
    if (!enabled) { ffb_matches = 0; ffb_vid_pid_fallback = false; }
    if (!ffb_candidate) ffb_vid_pid_fallback = false;
    if (ffb_candidate != ffb_selected_device) {
      prev_ffb_selected = ffb_selected_device;
      ffb_selected_device = nullptr;
      if (ffb_candidate) {
        ffb_candidate->AddRef();
        ffb_selected_device = ffb_candidate;
      }
    }
    if (ffb_selected_device) {
      ffb_selected_device->AddRef();
      ffb_candidate_ref = ffb_selected_device;
    }
  }
  const bool rumble_active = selected != nullptr || (linux_motors && requested && live_focused);
  ReleaseSRWLockExclusive(&cache_lock);
  FinalizeStopSelected(prev_selected, prev_zero_native);
  if (prev_ffb_selected) prev_ffb_selected->Release();
  if (new_zero_native && native_output) {
    XINPUT_VIBRATION zero{};
    native_output(0, &zero);
  }
  bool ffb_active_now = false;
  if (run_ffb_poll) {
    if (!ffb_candidate_ref) ClearFfbFrame();
    const auto ffb_res = ServiceGameInputFfb(ffb_candidate_ref);
    ffb_active_now = ffb_res.active;
    AcquireSRWLockExclusive(&cache_lock);
    if (!stopped) {
      ffb_active_cached = ffb_res.active;
      ffb_motors_cached = ffb_res.motors;
      ffb_effects_cached = ffb_res.effects;
      ffb_error_cached = ffb_res.error;
      ffb_submissions_cached = ffb_res.submissions;
      ffb_stops_cached = ffb_res.stops;
    }
    ReleaseSRWLockExclusive(&cache_lock);
  }
  return rumble_active || (ffb_primary_local && ffb_active_now);
}
GameInputSubmission GameInputOutputSubmit(DWORD index, const XINPUT_VIBRATION& vibration, float left, float right) noexcept {
#ifndef ED_CROSSOVER_COMPAT
  if (index == 0 && linux_output) {
    const bool focused = DesktopFocused() || VrFocused();
    PublishLinuxControllerOutput(focused ?
      routing::PadOutput({vibration.wLeftMotorSpeed / 65535.f, vibration.wRightMotorSpeed / 65535.f, left, right},
                         linux_motors_active.load(),routing::pad_levels,routing::pad_main,routing::pad_triggers) : HapticFrame{});
    return (focused && linux_motors_active.load(std::memory_order_acquire))
               ? GameInputSubmission::Submitted
               : GameInputSubmission::Quiet;
  }
#endif
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  bool record_ffb = false;
  bool clear_ffb = false;
  HapticFrame ffb_frame{};
  AcquireSRWLockExclusive(&cache_lock);
  GameInputSubmission result = GameInputSubmission::NativeFallback;
  if (index == 0 && explicit_choice) result = GameInputSubmission::Quiet;
  if (enabled && index == 0) {
    if (!controlled) foreground = DesktopFocused();
    const bool live_focused = foreground || VrFocused();
    if (sampling && selected) result = GameInputSubmission::Submitted;
    else if (!live_focused) {
      DetachSelected(prev_selected, prev_zero_native);
      if (prev_selected) ++stops;
      if (ffb_primary) clear_ffb = true;
      result = GameInputSubmission::Quiet;
    } else if (ffb_primary) {
      const auto ffb_match = UniqueFfbLocked();
      if (ffb_match && ffb_match == ffb_selected_device && ffb_active_atomic.load(std::memory_order_acquire)) {
        ffb_frame = {vibration.wLeftMotorSpeed / 65535.0f, vibration.wRightMotorSpeed / 65535.0f, left, right};
        record_ffb = true;
        result = GameInputSubmission::Submitted;
      } else {
        clear_ffb = true;
        result = GameInputSubmission::Quiet;
      }
    } else if (selected) {
      const auto match = Unique();
      if (match.device == selected) {
        steam_virtual_fallback = match.steam_virtual;
        vid_pid_fallback = match.vid_pid;
        const auto motors = selected->GetSupportedRumbleMotors();
        const auto f = routing::PadOutput({vibration.wLeftMotorSpeed / 65535.f, vibration.wRightMotorSpeed / 65535.f,
                                           HapticUnit(left),HapticUnit(right)},motors,routing::pad_levels,
                                           routing::pad_main,routing::pad_triggers);
        const gi::GameInputRumbleParams value{f.low,f.high,f.left,f.right};
        if (value.leftTrigger || value.rightTrigger) ++trigger_submissions;
        selected->SetRumbleState(&value); ++submissions;
        if (!value.lowFrequency && !value.highFrequency && !value.leftTrigger && !value.rightTrigger) ++stops;
        result = GameInputSubmission::Submitted;
      } else {
        DetachSelected(prev_selected, prev_zero_native);
        if (prev_selected) ++stops;
      }
    }
  }
  ReleaseSRWLockExclusive(&cache_lock);
  if (record_ffb) RecordFfbFrame(ffb_frame);
  else if (clear_ffb) ClearFfbFrame();
  FinalizeStopSelected(prev_selected, prev_zero_native);
  return result;
}
bool GameInputOutputOwnsCaller(std::uintptr_t caller) noexcept {
  const auto base = runtime_base.load(std::memory_order_acquire);
  return base && caller >= base && caller - base < runtime_size.load(std::memory_order_acquire);
}
#ifndef ED_CROSSOVER_COMPAT
#include "route_gamepads.inl"
#endif
void GameInputOutputStop() noexcept {
#ifndef ED_CROSSOVER_COMPAT
  for (auto& dest : routed) dest.Reset();
#endif
  stopping_flag.store(true, std::memory_order_release);
  vr_focus_query.store(nullptr, std::memory_order_release);
  GameInputCompatStop();
  // Unregister waits for callbacks only when called outside a callback. Never
  // hold cache_lock while waiting for a callback that needs that same lock.
  gi::IGameInputDevice* prev_selected = nullptr;
  bool prev_zero_native = false;
  gi::IGameInputDevice* prev_ffb_selected = nullptr;
  gi::IGameInput* runtime = nullptr;
  bool had_init = false;
  AcquireSRWLockExclusive(&cache_lock);
  stopped = true; enabled = false;
  DetachSelected(prev_selected, prev_zero_native);
  if (prev_selected) ++stops;
  prev_ffb_selected = ffb_selected_device;
  ffb_selected_device = nullptr;
  ffb_active_cached = false;
  ffb_effects_cached = 0;
  ffb_matches = 0;
  ffb_vid_pid_fallback = false;
  runtime = input;
  had_init = initialized.load(std::memory_order_acquire);
  linux_motors = 0;
  ReleaseSRWLockExclusive(&cache_lock);
#ifndef ED_CROSSOVER_COMPAT
  linux_motors_active.store(0, std::memory_order_release);
  if (linux_output) {
    AcquireSRWLockExclusive(&linux_lock);
    StopLinuxControllerOutput();
    linux_running = false;
    ReleaseSRWLockExclusive(&linux_lock);
  }
#endif
  ClearFfbFrame();
  AcquireSRWLockExclusive(&ffb_io_lock);
  TeardownFfbIoLocked();
  const auto final_ffb_submissions = ffb_io_submissions;
  const auto final_ffb_stops = ffb_io_stops;
  ReleaseSRWLockExclusive(&ffb_io_lock);
  if (prev_ffb_selected) prev_ffb_selected->Release();
  FinalizeStopSelected(prev_selected, prev_zero_native);
  const bool unregistered = !runtime || !had_init || runtime->UnregisterCallback(token);
  std::array<ConnectedDevice, GameInputRoutingSnapshot::device_capacity> released{};
  gi::IGameInput* released_input = nullptr;
  AcquireSRWLockExclusive(&cache_lock);
  if (unregistered) {
    released = std::move(devices);
    devices = {};
    released_input = input;
    input = nullptr;
  } else {
    error.store(ERROR_OPERATION_ABORTED, std::memory_order_release);
  }
  ffb_submissions_cached = final_ffb_submissions;
  ffb_stops_cached = final_ffb_stops;
  initialized.store(false, std::memory_order_release); matches = 0; steam_virtual_fallback = false; vid_pid_fallback = false;
  ReleaseSRWLockExclusive(&cache_lock);
  for (auto& entry : released) if (entry.device) entry.device->Release();
  if (released_input) released_input->Release();
}
GameInputOutputStats GameInputOutputGetStats() noexcept {
  AcquireSRWLockShared(&cache_lock);
  const GameInputOutputStats stats{
      error.load(), initialized.load(), selected != nullptr, foreground || VrFocused(),
      matches, submissions, stops,
      selected ? static_cast<DWORD>(selected->GetSupportedRumbleMotors()) : 0, trigger_submissions,
      ffb_active_cached, ffb_error_cached, ffb_motors_cached, ffb_effects_cached,
      ffb_submissions_cached, ffb_stops_cached};
  ReleaseSRWLockShared(&cache_lock);
  return stats;
}
GameInputRoutingSnapshot GameInputOutputGetRoutingSnapshot() noexcept {
  GameInputRoutingSnapshot result{};
  AcquireSRWLockShared(&cache_lock);
  result.initialized = initialized.load(std::memory_order_acquire);
  result.overflowed = overflowed;
  result.matches = matches;
  result.explicit_choice = explicit_choice;
  result.steam_virtual_fallback = steam_virtual_fallback;
  result.vid_pid_fallback = vid_pid_fallback;
  result.linux_output = linux_output;
  result.linux_direct_hid = linux_direct_hid;
  result.linux_motors = linux_motors;
  result.linux_backend_error = linux_backend_error;
  result.linux_error = linux_error;
  result.ffb_configured = ffb_configured;
  result.ffb_primary = ffb_primary;
  result.ffb_active = ffb_active_cached;
  result.ffb_vid_pid_fallback = ffb_vid_pid_fallback && ffb_active_cached;
  result.ffb_matches = ffb_matches;
  result.ffb_effects = ffb_effects_cached;
  result.ffb_error = ffb_error_cached;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& entry = devices[i];
    auto* device = entry.device;
    if (!device || !device->IsConnected()) continue;
    std::uint32_t slot = 0;
    const bool has_slot = device->GetXInputDeviceIndex(&slot) && slot < 4;
    result.devices[i] = {entry.connection, device->GetVendorId(), device->GetProductId(),
                         has_slot ? static_cast<int>(slot) : -1,
                         static_cast<DWORD>(device->GetSupportedRumbleMotors()),
                         device == selected || (selection == "multi" && routing::plan.Find(entry.id) >= 0),
                         device->GetForceFeedbackMotorCount(), device == ffb_selected_device && ffb_active_cached};
  }
  ReleaseSRWLockShared(&cache_lock);
  return result;
}
}
