#include "edtrace/feedback_mix.hpp"
#include "edtrace/flight_stick.hpp"
#include "hotas_neo.hpp"
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}
#include <atomic>
#include <vector>

namespace edtrace {
namespace {
constexpr DWORD max_report_size = 1031;

bool MatchesUsage(const FlightStickModel& model, USHORT page, USHORT usage) {
  return page == 1 && (usage == 4 || (model.pxn() && usage == 5));
}

using StickHandles = std::array<HANDLE, std::size(kFlightStickModels)>;

StickHandles FindSticks() {
  UINT count = 0;
  if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0 || !count) return {};
  std::vector<RAWINPUTDEVICELIST> devices(count);
  const UINT n = GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST));
  if (n == UINT(-1)) return {};
  StickHandles found{};
  for (UINT i = 0; i < n; ++i) {
    if (devices[i].dwType != RIM_TYPEHID) continue;
    RID_DEVICE_INFO info{};
    UINT size = info.cbSize = sizeof(info);
    if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &info, &size) == UINT(-1)) continue;
    for (std::size_t j = 0; j < found.size(); ++j) {
      const auto& model = kFlightStickModels[j];
      if (!model.matches(info.hid.dwVendorId, info.hid.dwProductId) ||
          !MatchesUsage(model, info.hid.usUsagePage, info.hid.usUsage)) continue;
      found[j] = found[j] ? INVALID_HANDLE_VALUE : devices[i].hDevice;
      break;
    }
  }
  for (auto& raw : found) if (raw == INVALID_HANDLE_VALUE) raw = nullptr;
  return found;
}

bool Selected(const FlightStickModel& selected, const FlightStickModel& model) {
  return &selected == &model || (&selected == &kWinwingAll && model.winwing());
}

struct Output {
  HANDLE file = INVALID_HANDLE_VALUE;
  USHORT length = 0;
};

Output OpenStick(const FlightStickModel& model, HANDLE raw) {
  wchar_t path[1024]{};
  UINT length = 1024;
  if (!raw || GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path, &length) == UINT(-1)) return {};
  if (model.pxn()) {
    const auto* mi = wcsstr(path, L"&MI_");
    if (!mi) mi = wcsstr(path, L"&mi_");
    if (mi && wcsncmp(mi + 4, L"00", 2) != 0) return {};
  }
  HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (file == INVALID_HANDLE_VALUE) return {};
  // These USB IDs are also sold as unrelated gamepads.
  if (model.vendor == 0x0079 || model.product == 0x083a) {
    wchar_t name[128]{};
    HidD_GetProductString(file, name, sizeof(name) - sizeof(wchar_t));
    CharUpperBuffW(name, 127);
    const bool matches = model.vendor == 0x0079 ? wcsstr(name, L"2113") != nullptr :
                         wcsstr(name, L"F16") || wcsstr(name, L"F-16") || wcsstr(name, L"2106");
    if (!matches) {
      CloseHandle(file);
      return {};
    }
  }
  HIDD_ATTRIBUTES attr{};
  attr.Size = sizeof(attr);
  PHIDP_PREPARSED_DATA data = nullptr;
  HIDP_CAPS caps{};
  char report[max_report_size]{};
  const bool valid = HidD_GetAttributes(file, &attr) && model.matches(attr.VendorID, attr.ProductID) &&
      HidD_GetPreparsedData(file, &data) && HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
      MatchesUsage(model, caps.UsagePage, caps.Usage) &&
      (caps.OutputReportByteLength == model.report_size ||
       (model.part == 0xb910 && caps.OutputReportByteLength == 14)) &&
      HidP_InitializeReportForID(HidP_Output, model.report_id, data, report, caps.OutputReportByteLength) == HIDP_STATUS_SUCCESS;
  if (data) HidD_FreePreparsedData(data);
  if (valid) return {file, caps.OutputReportByteLength};
  CloseHandle(file);
  return {};
}

bool WriteReport(HANDLE file, const BYTE* report, DWORD report_size) noexcept {
  OVERLAPPED pending{};
  DWORD written = 0;
  if (!WriteFile(file, report, report_size, &written, &pending)) {
    if (GetLastError() != ERROR_IO_PENDING) return false;
    if (WaitForSingleObject(file, 25) != WAIT_OBJECT_0) CancelIoEx(file, &pending);
    if (!GetOverlappedResult(file, &pending, &written, TRUE)) return false;
  }
  return written == report_size;
}

bool WriteMotors(Output out, const FlightStickModel& model, BYTE base, BYTE grip) noexcept {
  const auto file = out.file;
  if (model.winwing()) {
    auto send = [&](USHORT part, BYTE index, BYTE strength) {
      BYTE report[64]{model.report_id, LOBYTE(part), HIBYTE(part), 0, 0, 3, 0x49, index, strength};
      return WriteReport(file, report, out.length);
    };
    if (model.single()) return send(model.part, 0, grip);
    const bool left = send(model.part, model.part == 0xb910 ? 14 : 0, base);
    return send(model.right_part, model.right_part == 0xb910 ? 16 : 0, grip) && left;
  }
  if (model.vendor == 0x0079) {
    if (grip < 16) {
      BYTE stop[8]{0, 0xf3};
      return WriteReport(file, stop, sizeof(stop));
    }
    BYTE levels[8]{0, 0x51, 0, grip, 0, grip};
    BYTE apply[8]{0, 0xfa, 0xfe};
    return WriteReport(file, levels, sizeof(levels)) && WriteReport(file, apply, sizeof(apply));
  }
  if (model.pxn()) {
    BYTE report[8]{0, 5, 1, grip, grip};
    return WriteReport(file, report, sizeof(report));
  }
  if (model.single()) {
    BYTE report[63]{model.report_id, 0xb1, 0x0a, 0, grip};
    report[5] = grip ? 150 : 0;
    return WriteReport(file, report, sizeof(report));
  }
  BYTE report[max_report_size]{model.report_id, 0x21, 1, base};
  const bool first = WriteReport(file, report, model.report_size);
  report[2] = 2;
  report[3] = grip;
  return WriteReport(file, report, model.report_size) && first;
}

float Translate(const MotorProfile& motor, HapticFrame frame, float previous, float elapsed) noexcept {
  const auto& w = motor.weights;
  const float target = motor.gain * std::max({frame.low * w.low, frame.high * w.high,
                                             frame.left * w.left, frame.right * w.right});
  if (!(target > 0)) return 0;
  const float alpha = motor.smoothing_ms > 0 ? 1 - std::exp(-elapsed / motor.smoothing_ms) : 1;
  return std::min(motor.maximum, std::max(motor.minimum, previous + alpha * (target - previous)));
}

struct StickState {
  Output out{};
  HANDLE raw = nullptr;
  bool active = false;
  ComfortLimiter limiter;
  HapticFrame levels{};

  void Stop(const FlightStickModel& model) {
    if (model.neo()) HotasNeoStop();
    if (out.file != INVALID_HANDLE_VALUE) {
      WriteMotors(out, model, 0, 0);
      CloseHandle(out.file);
    }
    *this = {};
  }
};

StickState sticks[std::size(kFlightStickModels)];
std::uint64_t next_scan = 0, last_poll = 0;
std::atomic<const char*> route{nullptr};
SRWLOCK frame_lock = SRWLOCK_INIT;
HapticFrame latest{};
std::uint64_t published = 0;

bool TestDevice(const FlightStickModel& model, HANDLE raw) {
  if (model.neo()) return HotasNeoTest();
  const auto out = OpenStick(model, raw);
  if (out.file == INVALID_HANDLE_VALUE) return false;
  auto pulse = [&](BYTE first, BYTE second) {
    const int repeats = model.winwing() ? 12 : 1;
    for (int i = 0; i < repeats; ++i) {
      if (!WriteMotors(out, model, first, second)) return false;
      Sleep(model.winwing() ? 20 : 250);
    }
    return true;
  };
  bool ok = true;
  if (!model.single()) {
    ok = pulse(110, 0) && WriteMotors(out, model, 0, 0);
    Sleep(200);
  }
  if (ok) ok = pulse(0, 110);
  const bool stopped = WriteMotors(out, model, 0, 0);
  CloseHandle(out.file);
  return ok && stopped;
}

}

std::array<bool, std::size(kFlightStickModels)> FlightStickAvailability() {
  const auto devices = FindSticks();
  std::array<bool, std::size(kFlightStickModels)> available{};
  for (std::size_t i = 0; i < devices.size(); ++i) {
    if (!devices[i]) continue;
    const auto& model = kFlightStickModels[i];
    if (!model.neo()) {
      const auto out = OpenStick(model, devices[i]);
      if (out.file == INVALID_HANDLE_VALUE) continue;
      CloseHandle(out.file);
    }
    available[i] = true;
  }
  return available;
}

bool FlightStickTest(const FlightStickModel& selected) {
  const auto devices = FindSticks();
  bool any = false;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& model = kFlightStickModels[i];
    if (!devices[i] || !Selected(selected, model)) continue;
    if (!TestDevice(model, devices[i])) return false;
    any = true;
  }
  return any;
}

const char* FlightStickRoute() noexcept { return route.load(std::memory_order_acquire); }

void FlightStickPublish(HapticFrame frame) noexcept {
  if (!FlightStickRoute()) return;
  AcquireSRWLockExclusive(&frame_lock);
  if (FlightStickRoute()) {
    latest = frame;
    published = GetTickCount64();
  }
  ReleaseSRWLockExclusive(&frame_lock);
}

void FlightStickStop() noexcept {
  route.store(nullptr, std::memory_order_release);
  for (std::size_t i = 0; i < std::size(sticks); ++i) sticks[i].Stop(kFlightStickModels[i]);
  next_scan = 0;
}

bool FlightStickPoll(const FlightStickModel& selected, bool enabled, const HapticsConfig& config) {
  if (!enabled) {
    if (next_scan) FlightStickStop();
    return false;
  }
  const auto now = GetTickCount64();
  const bool scan = now >= next_scan;
  const auto devices = scan ? FindSticks() : StickHandles{};
  if (scan) next_scan = now + 1000;
  const float elapsed = static_cast<float>(now - last_poll);
  last_poll = now;
  AcquireSRWLockShared(&frame_lock);
  const HapticFrame frame = FfbSourceFresh(published != 0, GetTickCount64(), published) ? latest : HapticFrame{};
  ReleaseSRWLockShared(&frame_lock);
  bool connected = false;
  for (std::size_t i = 0; i < std::size(sticks); ++i) {
    const auto& model = kFlightStickModels[i];
    const bool multi = routing::enabled.load();
    if (multi ? routing::plan.Find(model.id) < 0 : !Selected(selected, model)) continue;
    const auto& profile = config.sticks[i];
    auto& state = sticks[i];
    if (!profile.enabled) {
      if (state.raw) state.Stop(model);
      continue;
    }
    if (scan) {
      const HANDLE raw = devices[i];
      if (raw != state.raw) state.Stop(model);
      state.raw = raw;
      if (raw && !state.active) {
        if (model.neo()) HotasNeoStart();
        else state.out = OpenStick(model, raw);
      }
    }
    if (model.neo()) {
      if (!HotasNeoReady()) {
        if (state.active) state.Stop(model);
        continue;
      }
    } else if (state.out.file == INVALID_HANDLE_VALUE) continue;
    if (!state.active) {
      state.active = connected = true;
      continue;
    }
    const auto source = multi ? routing::For(model.id) : frame;
    auto& levels = state.levels;
    const bool running = HapticNonzero(levels);
    state.limiter.SetConfig(config.comfort);
    const HapticFrame translated{model.single() ? 0.0f : Translate(profile.base, source, levels.low, elapsed),
                                 Translate(profile.grip, source, levels.high, elapsed)};
    // The mixer already limits added effects separately when native output is exempt.
    levels = config.comfort.apply_to_native ? state.limiter.Apply({}, translated, now) : translated;
    if (running || HapticNonzero(levels)) {
      const float scale = model.product == 0x7055 ? 250.0f : 255.0f;
      const bool sent = model.neo() ? HotasNeoWrite(levels.high) :
          WriteMotors(state.out, model, static_cast<BYTE>(levels.low * scale), static_cast<BYTE>(levels.high * scale));
      if (!sent) {
        state.Stop(model);
        continue;
      }
    }
    connected = true;
  }
  const char* output = routing::enabled.load() ? "multi" : selected.winwing() ? "winwing-hid" : selected.pxn() ? "pxn-hid" :
                       selected.neo() ? "thrustmaster-sdk" : "velocityone-hid";
  if (connected && !FlightStickRoute()) {
    AcquireSRWLockExclusive(&frame_lock);
    published = 0;
    ReleaseSRWLockExclusive(&frame_lock);
  }
  route.store(connected ? output : nullptr, std::memory_order_release);
  return connected;
}
}
