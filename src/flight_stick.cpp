#include "edtrace/feedback_mix.hpp"
#include "edtrace/flight_stick.hpp"
#include "hotas_neo.hpp"
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}
#include <atomic>
#include <cstdio>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

namespace edtrace {
namespace {
constexpr DWORD max_report_size = 1031;

bool MatchesUsage(const FlightStickModel& model, USHORT page, USHORT usage) {
  return page == 1 && (usage == 4 || (model.pxn() && usage == 5));
}

using StickHandles = std::array<HANDLE, std::size(kFlightStickModels)>;

struct DeviceStatus {
  const char* state = nullptr;
  DWORD error = 0;
};
std::array<DeviceStatus, std::size(kFlightStickModels)> status{};

bool WriteReport(HANDLE file, const BYTE* report, DWORD report_size) noexcept;

// WINCTRL REQUEST_DEVICE_HW, addressed to all parts of this base.
bool QueryThrottle(HANDLE file, const FlightStickModel& model, USHORT input_size,
                   bool& replied) {
  const BYTE request[14]{model.report_id, 1, 0, 0, 0, 1, 1};
  if (!WriteReport(file, request, sizeof(request))) return false;
  const auto deadline = GetTickCount64() + 120;
  BYTE report[max_report_size];
  for (unsigned n = 0; n < 256; ++n) {
    const auto now = GetTickCount64();
    if (now >= deadline) break;
    OVERLAPPED pending{};
    DWORD bytes = 0;
    if (!ReadFile(file, report, input_size, &bytes, &pending)) {
      if (GetLastError() != ERROR_IO_PENDING) break;
      if (WaitForSingleObject(file, static_cast<DWORD>(deadline - now)) != WAIT_OBJECT_0)
        CancelIoEx(file, &pending);
      if (!GetOverlappedResult(file, &pending, &bytes, TRUE)) break;
    }
    // Discard other report IDs without decoding any controller inputs.
    if (bytes < 11 || report[0] != model.report_id || report[5] != 5 || report[6] != 1) continue;
    DWORD address;
    std::memcpy(&address, report + 1, sizeof(address));
    if (address < 0x1000 || address > 0x10fff) continue;
    replied = true;
    if (address - 0x1000 == model.part) return true;
  }
  return false;
}

bool ViperGrip(HANDLE file) {
  wchar_t name[128]{};
  if (!HidD_GetProductString(file, name, sizeof(name) - sizeof(wchar_t))) return false;
  CharUpperBuffW(name, 127);
  auto* end = name;
  for (const auto ch : name) {
    if (!ch) break;
    if ((ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9')) *end++ = ch;
  }
  *end = 0;
  return wcsstr(name, L"VIPERACETHROTTLEGRIPMETAL2") || wcsstr(name, L"VIPERTGMET2") ||
      wcsstr(name, L"VIPERACETGMET2") || wcsstr(name, L"VIPERTGMETAL2") ||
      wcsstr(name, L"VIPERACETGMETAL2") || wcsstr(name, L"VIPERACEMETALTHROTTLEGRIP2");
}

struct ViperMatch {
  HANDLE raw = nullptr;
  DWORD product = 0;
  const char* source = "";
  ULONGLONG expires = 0;
};
struct StickScan {
  StickHandles devices{};
  ViperMatch viper;
  std::string inventory;
};
StickScan current;
std::future<StickScan> pending_scan;
bool discard_scan = false;

bool ViperDevice(HANDLE raw, DWORD product, const FlightStickModel& model, const char*& detail) {
  wchar_t path[1024]{};
  UINT length = 1024;
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path, &length) == UINT(-1)) return false;
  const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
  HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, share, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  const bool can_query = file != INVALID_HANDLE_VALUE;
  if (!can_query) file = CreateFileW(path, 0, share, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) { detail = " probe=open-failed"; return false; }
  HIDD_ATTRIBUTES attr{};
  attr.Size = sizeof(attr);
  PHIDP_PREPARSED_DATA data = nullptr;
  HIDP_CAPS caps{};
  char report[max_report_size]{};
  const bool supported = can_query && HidD_GetAttributes(file, &attr) &&
      attr.VendorID == model.vendor && attr.ProductID == product &&
      HidD_GetPreparsedData(file, &data) && HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
      MatchesUsage(model, caps.UsagePage, caps.Usage) && caps.OutputReportByteLength == model.report_size &&
      caps.InputReportByteLength >= 11 && caps.InputReportByteLength <= sizeof(report) &&
      HidP_InitializeReportForID(HidP_Output, model.report_id, data, report, caps.OutputReportByteLength) == HIDP_STATUS_SUCCESS &&
      HidP_InitializeReportForID(HidP_Input, model.report_id, data, report, caps.InputReportByteLength) == HIDP_STATUS_SUCCESS;
  if (data) HidD_FreePreparsedData(data);
  bool replied = false;
  const bool detected = supported && QueryThrottle(file, model, caps.InputReportByteLength, replied);
  const bool named = !detected && !replied && ViperGrip(file);
  CloseHandle(file);
  detail = detected ? " match=component-b965" : replied ? " probe=other-component" : named ? " match=product-name" :
           !can_query ? " probe=read-write-unavailable" : !supported ? " probe=unsupported-report" : " probe=no-reply";
  return detected || named;
}

StickScan FindSticks(bool probe_throttle, ViperMatch previous = {}) {
  StickScan result;
  auto& inventory = result.inventory;
  auto& found = result.devices;
  auto& viper = result.viper;
  UINT count = 0;
  if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0) {
    inventory = " scan_error=" + std::to_string(GetLastError());
    return result;
  }
  if (!count) return result;
  std::vector<RAWINPUTDEVICELIST> devices(count);
  const UINT n = GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST));
  if (n == UINT(-1)) {
    inventory = " scan_error=" + std::to_string(GetLastError());
    return result;
  }
  for (UINT i = 0; i < n; ++i) {
    if (devices[i].dwType != RIM_TYPEHID) continue;
    RID_DEVICE_INFO info{};
    UINT size = info.cbSize = sizeof(info);
    if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &info, &size) == UINT(-1)) continue;
    const auto& hid = info.hid;
    if (hid.usUsagePage != 1 || (hid.usUsage != 4 && hid.usUsage != 5)) continue;
    const char* match = "unmatched";
    const char* detail = "";
    for (std::size_t j = 0; j < found.size(); ++j) {
      const auto& model = kFlightStickModels[j];
      if (!MatchesUsage(model, hid.usUsagePage, hid.usUsage)) continue;
      if (model.viperThrottle()) {
        if (!probe_throttle || hid.dwVendorId != model.vendor) continue;
        const auto raw = devices[i].hDevice;
        if (raw == previous.raw && hid.dwProductId == previous.product && GetTickCount64() < previous.expires) {
          viper = previous;
          detail = previous.source;
        } else {
          if (!ViperDevice(raw, hid.dwProductId, model, detail)) continue;
          viper = {raw, hid.dwProductId, detail, GetTickCount64() + 3000};
        }
      } else if (!model.matches(hid.dwVendorId, hid.dwProductId)) continue;
      match = model.id;
      found[j] = found[j] ? INVALID_HANDLE_VALUE : devices[i].hDevice;
      break;
    }
    if (inventory.size() < 2048) {
      char item[144];
      std::snprintf(item, sizeof(item), " usb={vid:pid=%04lx:%04lx usage=%u profile=%s%s}",
                    hid.dwVendorId, hid.dwProductId, unsigned(hid.usUsage), match, detail);
      inventory += item;
    }
  }
  return result;
}

bool Selected(const FlightStickModel& selected, const FlightStickModel& model) {
  return &selected == &model || (&selected == &kWinwingAll && model.winwing());
}

struct Output {
  HANDLE file = INVALID_HANDLE_VALUE;
  USHORT length = 0;
};

Output OpenStick(const FlightStickModel& model, HANDLE raw, DeviceStatus& diagnostic) {
  diagnostic = {"profile-mismatch"};
  wchar_t path[1024]{};
  UINT length = 1024;
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path, &length) == UINT(-1)) {
    diagnostic = {"path-failed", GetLastError()};
    return {};
  }
  if (model.pxn()) {
    const auto* mi = wcsstr(path, L"&MI_");
    if (!mi) mi = wcsstr(path, L"&mi_");
    if (mi && wcsncmp(mi + 4, L"00", 2) != 0) return {};
  }
  HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    diagnostic = {"open-failed", GetLastError()};
    return {};
  }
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
  const bool valid = HidD_GetAttributes(file, &attr) &&
      (model.viperThrottle() ? attr.VendorID == model.vendor && raw == current.viper.raw && attr.ProductID == current.viper.product
                             : model.matches(attr.VendorID, attr.ProductID)) &&
      HidD_GetPreparsedData(file, &data) && HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
      MatchesUsage(model, caps.UsagePage, caps.Usage) &&
      (caps.OutputReportByteLength == model.report_size ||
       (model.part == 0xb910 && caps.OutputReportByteLength == 14)) &&
      HidP_InitializeReportForID(HidP_Output, model.report_id, data, report, caps.OutputReportByteLength) == HIDP_STATUS_SUCCESS;
  if (data) HidD_FreePreparsedData(data);
  if (valid) {
    diagnostic = {"ready"};
    return {file, caps.OutputReportByteLength};
  }
  diagnostic = {"report-mismatch", ERROR_REVISION_MISMATCH};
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
    if (model.single()) return send(model.part, model.motor_index, grip);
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

bool TestDevice(const FlightStickModel& model, HANDLE raw, DeviceStatus& diagnostic) {
  if (model.neo()) {
    const bool ok = HotasNeoTest();
    diagnostic = {ok ? "ready" : "sdk-test-failed"};
    return ok;
  }
  const auto out = OpenStick(model, raw, diagnostic);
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
  if (!ok) diagnostic = {"pulse-failed", GetLastError()};
  const bool stopped = WriteMotors(out, model, 0, 0);
  if (!stopped) diagnostic = {"stop-failed", GetLastError()};
  CloseHandle(out.file);
  return ok && stopped;
}

}

std::array<bool, std::size(kFlightStickModels)> FlightStickAvailability() {
  status = {};
  current = FindSticks(true);
  const auto& devices = current.devices;
  std::array<bool, std::size(kFlightStickModels)> available{};
  for (std::size_t i = 0; i < devices.size(); ++i) {
    if (!devices[i]) continue;
    if (devices[i] == INVALID_HANDLE_VALUE) { status[i] = {"ambiguous"}; continue; }
    const auto& model = kFlightStickModels[i];
    if (!model.neo()) {
      const auto out = OpenStick(model, devices[i], status[i]);
      if (out.file == INVALID_HANDLE_VALUE) continue;
      CloseHandle(out.file);
    }
    available[i] = true;
  }
  return available;
}

bool FlightStickTest(const FlightStickModel& selected) {
  status = {};
  current = FindSticks(selected.viperThrottle() || &selected == &kWinwingAll);
  const auto& devices = current.devices;
  bool any = false;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& model = kFlightStickModels[i];
    if (!Selected(selected, model)) continue;
    if (!devices[i] || devices[i] == INVALID_HANDLE_VALUE) {
      if (devices[i] || &selected == &model) status[i] = {devices[i] ? "ambiguous" : "missing"};
      continue;
    }
    if (!TestDevice(model, devices[i], status[i])) return false;
    any = true;
  }
  return any;
}

std::string FlightStickDiagnostics() {
  std::string result = current.inventory;
  for (std::size_t i = 0; i < status.size(); ++i) {
    if (!status[i].state) continue;
    result += " stick={id=";
    result += kFlightStickModels[i].id;
    result += " state=";
    result += status[i].state;
    if (status[i].error) result += " error=" + std::to_string(status[i].error);
    result += "}";
  }
  return result;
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
  for (std::size_t i = 0; i < std::size(sticks); ++i) {
    if (sticks[i].active) status[i] = {"stopped"};
    sticks[i].Stop(kFlightStickModels[i]);
  }
  current = {};
  discard_scan = pending_scan.valid();
  next_scan = 0;
}

bool FlightStickPoll(const FlightStickModel& selected, bool enabled, const HapticsConfig& config, std::uint32_t di_product) {
  if (!enabled) {
    if (next_scan) FlightStickStop();
    return false;
  }
  const auto now = GetTickCount64();
  bool scan = false;
  if (pending_scan.valid() && !discard_scan && now >= next_scan + 1000) {
    discard_scan = true;
    current = {};
    current.inventory = " scan_error=timeout";
    scan = true;
  }
  if (pending_scan.valid() && pending_scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto completed = pending_scan.get();
    if (!discard_scan) {
      current = std::move(completed);
      scan = true;
    }
  }
  if (!pending_scan.valid() && now >= next_scan) {
    next_scan = now + 1000;
    const auto* throttle = FlightStickForId(kViperThrottleId);
    const bool probe = config.sticks[throttle - kFlightStickModels].enabled &&
        (routing::enabled.load() ? routing::plan.Find(throttle->id) >= 0 : Selected(selected, *throttle));
    if (probe) {
      // Only this task owns the query handles and buffers. Never wait for USB on the control worker.
      std::packaged_task<StickScan()> task([previous = current.viper] { return FindSticks(true, previous); });
      pending_scan = task.get_future();
      discard_scan = false;
      std::thread(std::move(task)).detach();
    } else {
      current = FindSticks(false);
      scan = true;
    }
  }
  const auto& devices = current.devices;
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
      status[i] = {"disabled"};
      if (state.raw) state.Stop(model);
      continue;
    }
    if (model.viperThrottle() && current.viper.raw && (scan || state.active)) {
      const auto same_device = [&](std::string_view id) {
        std::uint16_t vendor{}, product{};
        return ExtractControllerVidPid(id, vendor, product) && vendor == model.vendor && product == current.viper.product;
      };
      bool conflict = LOWORD(di_product) == model.vendor && HIWORD(di_product) == current.viper.product;
      if (multi && scan) {
        for (unsigned row = 0; row < routing::plan.count; ++row)
          conflict |= same_device(routing::plan.rows[row].id);
      } else if (!multi && scan) conflict |= same_device(config.ffb_mirror_device.data());
      if (conflict) {
        if (state.raw) state.Stop(model);
        status[i] = {"duplicate-output"};
        continue;
      }
    }
    if (scan) {
      const bool duplicate = devices[i] == INVALID_HANDLE_VALUE;
      const HANDLE raw = duplicate ? nullptr : devices[i];
      if (!raw) status[i] = {duplicate ? "ambiguous" : "missing"};
      if (raw != state.raw) state.Stop(model);
      state.raw = raw;
      if (raw && !state.active) {
        if (model.neo()) status[i] = {HotasNeoStart() ? "sdk-waiting" : "sdk-unavailable"};
        else state.out = OpenStick(model, raw, status[i]);
      }
    }
    if (model.neo()) {
      if (!HotasNeoReady()) {
        if (state.active) { state.Stop(model); status[i] = {"sdk-disconnected"}; }
        continue;
      }
    } else if (state.out.file == INVALID_HANDLE_VALUE) continue;
    if (!state.active) {
      status[i] = {"connected"};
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
        status[i] = {"write-failed", model.neo() ? ERROR_WRITE_FAULT : GetLastError()};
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
