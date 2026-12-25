#include "edtrace/feedback_mix.hpp"
#include "edtrace/flight_stick.hpp"
#include "hotas_neo.hpp"
#include "turtle_beach_report.hpp"
#include <setupapi.h>
#include <devguid.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <future>
#include <condition_variable>
#include <thread>
#include <vector>

namespace edtrace {
namespace {
constexpr DWORD max_report_size = 1031;

using StickHandles = std::array<HANDLE, std::size(kFlightStickModels)>;

struct DeviceStatus {
  const char* state = nullptr;
  DWORD error = 0;
  BYTE report_id = 0;
};
std::array<DeviceStatus, std::size(kFlightStickModels)> status{};

bool WriteReport(HANDLE file, const BYTE* report, DWORD report_size) noexcept;

// WINCTRL REQUEST_DEVICE_HW, addressed to all parts of this base.
USHORT QueryThrottle(HANDLE file, const HIDP_CAPS& caps, OrionGrip& grip) {
  const BYTE request[64]{2, 1, 0, 0, 0, 1, 1};
  if (!WriteReport(file, request, caps.OutputReportByteLength)) return 0;
  const auto deadline = GetTickCount64() + 120;
  BYTE report[max_report_size];
  for (unsigned n = 0; n < 256; ++n) {
    const auto now = GetTickCount64();
    if (now >= deadline) break;
    OVERLAPPED pending{};
    DWORD bytes = 0;
    if (!ReadFile(file, report, caps.InputReportByteLength, &bytes, &pending)) {
      if (GetLastError() != ERROR_IO_PENDING) break;
      if (WaitForSingleObject(file, static_cast<DWORD>(deadline - now)) != WAIT_OBJECT_0)
        CancelIoEx(file, &pending);
      if (!GetOverlappedResult(file, &pending, &bytes, TRUE)) break;
    }
    // Discard other report IDs without decoding any controller inputs.
    if (const auto part = grip.receive(report, bytes)) return part;
  }
  return 0;
}

struct ThrottleMatch {
  HANDLE raw = nullptr;
  DWORD product = 0;
  const char* source = "";
  ULONGLONG expires = 0;
  bool missed = false;
};
using ThrottleMatches = std::array<ThrottleMatch, std::size(kFlightStickModels)>;
struct StickScan {
  StickHandles devices{};
  ThrottleMatches throttles{};
  struct ClosePort { void operator()(HANDLE file) const { CloseHandle(file); } };
  std::unique_ptr<void, ClosePort> mtp;
  DeviceStatus mtp_status{};
  std::string inventory;
};
StickScan current;
std::future<StickScan> pending_scan;
bool discard_scan = false;

NTSTATUS ValidateReport(const FlightStickModel& model, HIDP_REPORT_TYPE type,
                        const HIDP_CAPS& caps, PHIDP_PREPARSED_DATA data) {
  const bool input = type == HidP_Input;
  const USHORT bytes = input ? caps.InputReportByteLength : caps.OutputReportByteLength;
  char report[max_report_size]{};
  const auto rc = HidP_InitializeReportForID(type, model.report_id, data, report, bytes);
  // Some drivers initialize only the controls ID even when the command array is advertised.
  const bool check_array = !input && model.navos() && caps.NumberOutputValueCaps && rc == HIDP_STATUS_SUCCESS;
  if (!check_array && (rc != HIDP_STATUS_REPORT_DOES_NOT_EXIST || (!model.winwing() && !model.pxn()))) return rc;
  const auto failure = HIDP_STATUS_REPORT_DOES_NOT_EXIST;
  const USHORT expected = input ? caps.NumberInputValueCaps : caps.NumberOutputValueCaps;
  if (!expected || (!input && (caps.NumberOutputButtonCaps || (!model.throttle() && !model.orionGrip() && !model.navos() && expected != 1)))) return failure;
  std::vector<HIDP_VALUE_CAPS> values(expected);
  USHORT count = expected;
  if (HidP_GetValueCaps(type, values.data(), &count, data) != HIDP_STATUS_SUCCESS || count != expected) return failure;
  bool found = false;
  for (const auto& value : values) {
    if (value.ReportID != model.report_id) continue;
    if (found || value.BitSize != 8 || value.ReportCount >= bytes) return failure;
    // The ViperAce reply shares the input buffer with longer joystick reports.
    // Throttle output buffers may include a longer report alongside the motor array.
    if (input ? value.ReportCount < 10 :
        value.ReportCount + 1 != bytes && !((model.winwing() && (model.throttle() || model.orionGrip()) && value.ReportCount == 13) ||
            (model.navos() && value.ReportCount == 54))) return failure;
    found = true;
  }
  return found ? HIDP_STATUS_SUCCESS : failure;
}

// A second joystick collection on the same base can be input-only.
bool ThrottleInterface(HANDLE raw, const FlightStickModel& model) {
  UINT size = 0;
  if (GetRawInputDeviceInfoW(raw, RIDI_PREPARSEDDATA, nullptr, &size) == UINT(-1) || !size) return true;
  std::vector<BYTE> buffer(size);
  if (GetRawInputDeviceInfoW(raw, RIDI_PREPARSEDDATA, buffer.data(), &size) == UINT(-1)) return true;
  auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(buffer.data());
  HIDP_CAPS caps{};
  return HidP_GetCaps(data, &caps) != HIDP_STATUS_SUCCESS ||
      (model.outputSize(caps.OutputReportByteLength) && ValidateReport(model, HidP_Output, caps, data) == HIDP_STATUS_SUCCESS);
}

USHORT ThrottleDevice(HANDLE raw, DWORD product, const FlightStickModel& model, const char*& detail) {
  wchar_t path[1024]{};
  UINT length = 1024;
  if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path, &length) == UINT(-1)) return 0;
  const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
  HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, share, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  const bool can_query = file != INVALID_HANDLE_VALUE;
  if (!can_query) file = CreateFileW(path, 0, share, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) { detail = " probe=open-failed"; return 0; }
  HIDD_ATTRIBUTES attr{};
  attr.Size = sizeof(attr);
  PHIDP_PREPARSED_DATA data = nullptr;
  HIDP_CAPS caps{};
  const bool supported = can_query && HidD_GetAttributes(file, &attr) &&
      attr.VendorID == model.vendor && attr.ProductID == product &&
      HidD_GetPreparsedData(file, &data) && HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
      model.acceptsUsage(caps.UsagePage, caps.Usage) && model.outputSize(caps.OutputReportByteLength) &&
      caps.InputReportByteLength >= 11 && caps.InputReportByteLength <= max_report_size &&
      ValidateReport(model, HidP_Output, caps, data) == HIDP_STATUS_SUCCESS &&
      ValidateReport(model, HidP_Input, caps, data) == HIDP_STATUS_SUCCESS;
  if (data) HidD_FreePreparsedData(data);
  OrionGrip grip;
  const auto detected = supported ? QueryThrottle(file, caps, grip) : 0;
  wchar_t name[128]{};
  const auto named = !grip.replied && HidD_GetProductString(file, name, sizeof(name) - sizeof(wchar_t))
      ? OrionGripName(name) : 0;
  CloseHandle(file);
  detail = detected == 0xbe0f ? " match=component-be0f" : detected == 0xb965 ? " match=component-b965" : detected ? " match=components-b955-b954" :
           grip.replied ? " probe=other-component" : named ? " match=product-name" :
           !can_query ? " probe=read-write-unavailable" : !supported ? " probe=unsupported-report" : " probe=no-reply";
  return detected ? detected : named;
}

// These USB IDs are also sold as unrelated gamepads.
bool ProductNameMatches(const FlightStickModel& model, const wchar_t* path) {
  if (model.vendor != 0x0079 && model.product != 0x083a) return true;
  HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  wchar_t name[128]{};
  HidD_GetProductString(file, name, sizeof(name) - sizeof(wchar_t));
  CloseHandle(file);
  CharUpperBuffW(name, 127);
  return model.vendor == 0x0079 ? wcsstr(name, L"2113") != nullptr :
      wcsstr(name, L"F16") || wcsstr(name, L"F-16") || wcsstr(name, L"2106");
}

std::string ReportDetails(HANDLE raw) {
  UINT size = 0;
  if (GetRawInputDeviceInfoW(raw, RIDI_PREPARSEDDATA, nullptr, &size) == UINT(-1))
    return " size_error=" + std::to_string(GetLastError());
  if (!size) return " no_descriptor";
  std::vector<BYTE> buffer(size);
  if (GetRawInputDeviceInfoW(raw, RIDI_PREPARSEDDATA, buffer.data(), &size) == UINT(-1))
    return " descriptor_error=" + std::to_string(GetLastError());
  auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(buffer.data());
  HIDP_CAPS caps{};
  const auto rc = HidP_GetCaps(data, &caps);
  if (rc != HIDP_STATUS_SUCCESS) return " caps_error=" + std::to_string(static_cast<DWORD>(rc));
  std::string result;
  auto reports = [&](const char* name, HIDP_REPORT_TYPE type, USHORT bytes) {
    result += std::string(" ") + name + "_bytes=" + std::to_string(bytes);
    if (!bytes) return;
    std::vector<char> report(bytes);
    std::string ids;
    for (unsigned id = 0; id <= 255; ++id) {
      if (HidP_InitializeReportForID(type, static_cast<UCHAR>(id), data, report.data(), bytes)
          != HIDP_STATUS_SUCCESS) continue;
      if (!ids.empty()) ids += ',';
      ids += std::to_string(id);
    }
    result += std::string(" ") + name + "_init_ids=" + (ids.empty() ? "none" : ids);
  };
  reports("input", HidP_Input, caps.InputReportByteLength);
  reports("output", HidP_Output, caps.OutputReportByteLength);
  result += " output_value_caps=" + std::to_string(caps.NumberOutputValueCaps) +
            " output_button_caps=" + std::to_string(caps.NumberOutputButtonCaps);
  HIDP_VALUE_CAPS values[8]{};
  if (caps.NumberOutputValueCaps && caps.NumberOutputValueCaps <= std::size(values)) {
    USHORT count = std::size(values);
    if (HidP_GetValueCaps(HidP_Output, values, &count, data) == HIDP_STATUS_SUCCESS && count == caps.NumberOutputValueCaps) {
      for (USHORT i = 0; i < count; ++i) {
        const auto& v = values[i];
        result += " output_value_id=" + std::to_string(v.ReportID) +
                  " page=" + std::to_string(v.UsagePage) +
                  (v.IsRange ? " usage_range=" + std::to_string(v.Range.UsageMin) + "-" + std::to_string(v.Range.UsageMax)
                             : " usage=" + std::to_string(v.NotRange.Usage)) +
                  " bits=" + std::to_string(v.BitSize) + " count=" + std::to_string(v.ReportCount) +
                  " logical_min=" + std::to_string(v.LogicalMin) + " logical_max=" + std::to_string(v.LogicalMax);
      }
    }
  }
  reports("feature", HidP_Feature, caps.FeatureReportByteLength);
  return result;
}

StickScan FindSticks(bool probe_throttle, const ThrottleMatches& previous = {}, bool detailed = false) {
  StickScan result;
  auto& inventory = result.inventory;
  auto& found = result.devices;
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
  std::vector<std::pair<HANDLE, RID_DEVICE_INFO_HID>> collections;
  for (UINT i = 0; i < n; ++i) {
    if (devices[i].dwType != RIM_TYPEHID) continue;
    RID_DEVICE_INFO info{};
    UINT size = info.cbSize = sizeof(info);
    if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &info, &size) == UINT(-1)) continue;
    const auto& hid = info.hid;
    if (detailed) {
      collections.emplace_back(devices[i].hDevice, hid);
      continue;
    }
    if (hid.dwVendorId != 0x4098 && hid.usUsagePage != 2 &&
        (hid.usUsagePage != 1 || (hid.usUsage != 4 && hid.usUsage != 5 && hid.usUsage != 8))) continue;
    const char* match = hid.dwVendorId == 0x10f5 && hid.dwProductId == 0x7085 ? "flightdeck-throttle-detents-only" : "unmatched";
    const char* detail = "";
    const auto raw = devices[i].hDevice;
    USHORT part = 0;
    ThrottleMatch probe;
    for (std::size_t j = 0; j < found.size(); ++j) {
      const auto& model = kFlightStickModels[j];
      if (model.linuxDriver() && !model.neo()) continue;
      if (hid.dwVendorId != model.vendor || !model.acceptsUsage(hid.usUsagePage, hid.usUsage)) continue;
      if (!model.matches(hid.dwVendorId, hid.dwProductId)) {
        if (!probe_throttle || !model.modular() || (model.orionGrip() && hid.dwProductId != 0xbea1)) continue;
        if (!probe.raw) {
          const auto now = GetTickCount64();
          const auto cached = std::find_if(previous.begin(), previous.end(), [&](const auto& entry) {
            return entry.raw == raw && entry.product == hid.dwProductId;
          });
          if (cached != previous.end() && now < cached->expires) {
            probe = *cached;
            detail = probe.source;
            part = kFlightStickModels[cached - previous.begin()].part;
          } else {
            part = ThrottleDevice(raw, hid.dwProductId, model, detail);
            probe = {raw, hid.dwProductId, detail, now + 3000};
            // One lost reply does not mean the part was removed.
            if (!part && !std::strcmp(detail, " probe=no-reply") && cached != previous.end() && !cached->missed) {
              part = kFlightStickModels[cached - previous.begin()].part;
              probe.source = cached->source;
              probe.expires = now;
              probe.missed = true;
            }
          }
        }
        if (part != model.part) continue;
      }
      if ((model.orionGrip() || model.navos() || (model.winwing() && model.throttle())) && !ThrottleInterface(raw, model)) {
        match = "non-motor-interface";
        break;
      }
      if (probe.raw) result.throttles[j] = probe;
      if (model.combatThrottle() || model.pxn()) {
        wchar_t path[1024]{};
        UINT length = 1024;
        if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICENAME, path, &length) != UINT(-1)) {
          CharUpperBuffW(path, std::size(path) - 1);
          // SimAppPro treats &ColNN channels as virtual inputs, separate from the physical throttle.
          if (model.combatThrottle() && wcsstr(path, L"&COL")) { match = "split-input"; break; }
          const auto* mi = wcsstr(path, L"&MI_");
          if (model.pxn() && ((model.navos() && !mi) || (mi && wcsncmp(mi + 4, L"00", 2) != 0))) continue;
          if (!ProductNameMatches(model, path)) { match = "other-product"; break; }
        }
      }
      match = model.id;
      if (!model.mtp() || !found[j]) found[j] = found[j] ? INVALID_HANDLE_VALUE : raw;
      break;
    }
    if (inventory.size() < 2048) {
      char item[144];
      std::snprintf(item, sizeof(item), " usb={vid:pid=%04lx:%04lx usage=%u profile=%s%s}",
                    hid.dwVendorId, hid.dwProductId, unsigned(hid.usUsage), match, detail);
      inventory += item;
    }
  }
  for (const auto& [raw, hid] : collections) {
    const auto controller = [&](const auto& item) {
      const auto& other = item.second;
      return other.dwVendorId == hid.dwVendorId && other.dwProductId == hid.dwProductId &&
          ((other.usUsagePage == 1 && (other.usUsage == 4 || other.usUsage == 5 || other.usUsage == 8)) ||
           other.usUsagePage == 2);
    };
    const auto model = std::find_if(std::begin(kFlightStickModels), std::end(kFlightStickModels),
        [&](const auto& m) { return m.matches(hid.dwVendorId, hid.dwProductId); });
    if (hid.dwVendorId != 0x4098 && model == std::end(kFlightStickModels) && !std::any_of(collections.begin(), collections.end(), controller)) continue;
    if (inventory.size() >= 32768) { inventory += " truncated=1"; break; }
    char item[128];
    std::snprintf(item, sizeof(item), " hid={vid:pid=%04lx:%04lx revision=%lu page=%u usage=%u",
                  hid.dwVendorId, hid.dwProductId, hid.dwVersionNumber, unsigned(hid.usUsagePage), unsigned(hid.usUsage));
    inventory += item;
    wchar_t path[1024]{};
    UINT length = std::size(path);
    if (GetRawInputDeviceInfoW(raw, RIDI_DEVICENAME, path, &length) != UINT(-1)) {
      CharUpperBuffW(path, std::size(path) - 1);
      if (auto mi = wcsstr(path, L"&MI_")) inventory += " interface=" + std::to_string(wcstoul(mi + 4, nullptr, 16));
      if (auto col = wcsstr(path, L"&COL")) inventory += " collection=" + std::to_string(wcstoul(col + 4, nullptr, 16));
    }
    if (model != std::end(kFlightStickModels) && model->mtp()) inventory += " profile=moza-mtp transport=serial";
    else if (hid.dwVendorId == 0x10f5 && hid.dwProductId == 0x7085) inventory += " profile=flightdeck-throttle-detents-only";
    else if (model != std::end(kFlightStickModels) && !model->neo())
      inventory += std::string(" profile=") + model->id + " expected_output_bytes=" + std::to_string(model->report_size) +
                   " expected_output_id=" + std::to_string(model->report_id) + (model->originalVelocityOne() ? ",1" : "");
    inventory += ReportDetails(raw) + "}";
  }
  return result;
}

bool Selected(const FlightStickModel& selected, const FlightStickModel& model) {
  return &selected == &model || (&selected == &kWinwingAll && model.winwing());
}

struct Output {
  HANDLE file = INVALID_HANDLE_VALUE;
  USHORT length = 0;
  BYTE report_id = 0;
};

Output OpenMtp(DeviceStatus& diagnostic) {
  diagnostic = {"mtp-port-missing"};
  auto list = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
  if (list == INVALID_HANDLE_VALUE) return {};
  SP_DEVINFO_DATA info{};
  info.cbSize = sizeof(info);
  std::wstring path;
  for (DWORD i = 0; SetupDiEnumDeviceInfo(list, i, &info); ++i) {
    wchar_t instance[256]{}, port[32]{};
    if (!SetupDiGetDeviceInstanceIdW(list, &info, instance, 256, nullptr) ||
        _wcsnicmp(instance, L"USB\\VID_346E&PID_1100", 21) || (instance[21] != '&' && instance[21] != '\\')) continue;
    HKEY key = SetupDiOpenDevRegKey(list, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
    if (key == INVALID_HANDLE_VALUE) continue;
    DWORD size = sizeof(port);
    const auto rc = RegGetValueW(key, nullptr, L"PortName", RRF_RT_REG_SZ, nullptr, port, &size);
    RegCloseKey(key);
    if (rc || wcsncmp(port, L"COM", 3) || !port[3] || port[3+wcsspn(port+3,L"0123456789")]) continue;
    if (!path.empty()) { diagnostic = {"ambiguous"}; path.clear(); break; }
    path = std::wstring(L"\\\\.\\") + port;
  }
  SetupDiDestroyDeviceInfoList(list);
  if (path.empty()) return {};
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (file == INVALID_HANDLE_VALUE) { diagnostic = {"mtp-port-unavailable", GetLastError()}; return {}; }
  DCB dcb{};
  dcb.DCBlength = sizeof(dcb);
  COMMTIMEOUTS timeout{MAXDWORD, 0, 0, 0, 25};
  if (BuildCommDCBW(L"baud=115200 parity=N data=8 stop=1", &dcb) && SetCommState(file, &dcb) &&
      SetCommTimeouts(file, &timeout) && WriteReport(file, kMtpIdentify, sizeof(kMtpIdentify))) {
    BYTE data[512];
    DWORD used = 0;
    const auto deadline = GetTickCount64() + 120;
    while (used < sizeof(data) && GetTickCount64() < deadline) {
      OVERLAPPED pending{};
      DWORD n = 0;
      if (!ReadFile(file, data+used, sizeof(data)-used, &n, &pending)) {
        if (GetLastError() != ERROR_IO_PENDING) break;
        if (WaitForSingleObject(file, 25) != WAIT_OBJECT_0) CancelIoEx(file, &pending);
        if (!GetOverlappedResult(file, &pending, &n, TRUE)) break;
      }
      used += n;
      if (MtpIdentified(data, used)) { diagnostic = {"ready"}; return {file, 12}; }
      Sleep(2);
    }
  }
  diagnostic = {"mtp-no-t00-reply"};
  CloseHandle(file);
  return {};
}

Output OpenStick(const FlightStickModel& model, HANDLE raw, DeviceStatus& diagnostic) {
  if (model.mtp()) return OpenMtp(diagnostic);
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
    if ((model.navos() && !mi) || (mi && wcsncmp(mi + 4, L"00", 2) != 0)) return {};
  }
  HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    diagnostic = {"open-failed", GetLastError()};
    return {};
  }
  HIDD_ATTRIBUTES attr{};
  attr.Size = sizeof(attr);
  PHIDP_PREPARSED_DATA data = nullptr;
  HIDP_CAPS caps{};
  Output out;
  const auto& throttle = current.throttles[&model - kFlightStickModels];
  if (!HidD_GetAttributes(file, &attr))
    diagnostic = {"attributes-failed", GetLastError()};
  else if (!(throttle.raw ? attr.VendorID == model.vendor && raw == throttle.raw && attr.ProductID == throttle.product
                                   : model.matches(attr.VendorID, attr.ProductID)))
    diagnostic = {"identity-mismatch"};
  else if (!HidD_GetPreparsedData(file, &data))
    diagnostic = {"preparsed-data-failed", GetLastError()};
  else if (const auto rc = HidP_GetCaps(data, &caps); rc != HIDP_STATUS_SUCCESS)
    diagnostic = {"caps-failed", static_cast<DWORD>(rc)};
  else if (!model.acceptsUsage(caps.UsagePage, caps.Usage))
    diagnostic = {"usage-mismatch"};
  else if (!model.outputSize(caps.OutputReportByteLength))
    diagnostic = {"output-length-mismatch"};
  else if (model.turtleBeach()) {
    HIDP_VALUE_CAPS values[2]{};
    USHORT count = std::size(values);
    const auto rc = HidP_GetValueCaps(HidP_Output, values, &count, data);
    if (rc != HIDP_STATUS_SUCCESS)
      diagnostic = {"output-value-failed", static_cast<DWORD>(rc)};
    else if (const auto id = TurtleBeachMotorReport(model, caps, values, count))
      out = {file, caps.OutputReportByteLength, id};
    else
      diagnostic = {"output-value-mismatch"};
  } else if (const auto rc = ValidateReport(model, HidP_Output, caps, data); rc != HIDP_STATUS_SUCCESS)
    diagnostic = {"output-id-failed", static_cast<DWORD>(rc)};
  else
    out = {file, caps.OutputReportByteLength, model.report_id};
  if (data) HidD_FreePreparsedData(data);
  if (out.file != INVALID_HANDLE_VALUE) {
    diagnostic = {"ready", 0, out.report_id};
    return out;
  }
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
  return WriteStickMotors(model, out.report_id, base, grip, [&](const BYTE* report, BYTE) {
    return WriteReport(out.file, report, out.length);
  });
}

// A two-report HID write may take longer than the entire control tick.
// Keep only the latest levels and one unseen peak for each motor.
struct StickWriter {
  std::mutex mutex;
  std::condition_variable wake;
  std::atomic<DWORD> error{0};
  bool quit=false, pending=false;
  HapticFrame latest{};
  routing::PulseWindow peaks;
  std::thread thread;

  StickWriter(Output out,const FlightStickModel& model) : thread([this,out,&model] {
    std::unique_lock<std::mutex> lock(mutex);
    while (!quit) {
      wake.wait(lock,[&]{return quit || pending;});
      if (quit) break;
      auto f=peaks.Take(latest,GetTickCount64());
      const bool transient=f.low>latest.low || f.high>latest.high;
      pending=false;
      lock.unlock();
      if (!WriteMotors(out,model,static_cast<BYTE>(f.low*255),static_cast<BYTE>(f.high*255))) {
        const auto code=GetLastError();
        error=code ? code : ERROR_WRITE_FAULT;
        return;
      }
      lock.lock();
      if (transient && !wake.wait_for(lock,std::chrono::milliseconds(8),[&]{return quit || pending;}))
        pending=true;
    }
  }) {}
  ~StickWriter() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      quit=true;
    }
    wake.notify_one();
    thread.join();
  }
  void Send(BYTE base,BYTE grip,bool mute) {
    std::lock_guard<std::mutex> lock(mutex);
    latest={base/255.f,grip/255.f};
    if (mute) peaks={};
    peaks.Record(latest,GetTickCount64());
    pending=true;
    wake.notify_one();
  }
};

struct StickState {
  std::unique_ptr<StickWriter> writer;
  Output out{};
  HANDLE raw = nullptr;
  bool active = false, sampling = false, silenced = false;
  ComfortLimiter limiter;
  HapticFrame levels{};

  void Stop(const FlightStickModel& model) {
    if (model.neo()) HotasNeoStop();
    writer.reset();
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
routing::PulseWindow pulses;
std::uint64_t published = 0;

bool TestDevice(const FlightStickModel& model, HANDLE raw, DeviceStatus& diagnostic, int motor, float gain) {
  if (model.neo()) {
    const bool ok = HotasNeoTest(motor < 0 ? .43f * gain : gain, motor < 0 ? 260 : kMotorPulseMs);
    diagnostic = {ok ? "ready" : "sdk-test-failed"};
    return ok;
  }
  const auto out = OpenStick(model, raw, diagnostic);
  if (out.file == INVALID_HANDLE_VALUE) return false;
  auto pulse = [&](BYTE first, BYTE second) {
    const auto duration = motor >= 0 ? kMotorPulseMs : model.winwing() ? 240u : 250u;
    const bool refresh = model.winwing() || model.mtp() || (motor >= 0 && model.single());
    const auto end = GetTickCount64() + duration;
    do {
      if (!WriteMotors(out, model, first, second)) return false;
      Sleep(refresh ? 20 : duration);
    } while (refresh && GetTickCount64() < end);
    return true;
  };
  bool ok = true;
  const auto level = static_cast<BYTE>((motor < 0 ? 110 : model.originalVelocityOne() ? 250 : 255) * gain);
  if (!model.single() && motor <= 0) {
    ok = pulse(level, 0) && WriteMotors(out, model, 0, 0);
    if (ok && motor < 0) Sleep(200);
  }
  if (ok && (model.single() || motor != 0)) ok = pulse(0, level);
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

bool FlightStickTest(const FlightStickModel& selected, int motor, float gain) {
  status = {};
  current = FindSticks(selected.modular() || &selected == &kWinwingAll);
  const auto& devices = current.devices;
  bool any = false;
  for (std::size_t i = 0; i < devices.size(); ++i) {
    const auto& model = kFlightStickModels[i];
    if (!Selected(selected, model)) continue;
    if (!devices[i] || devices[i] == INVALID_HANDLE_VALUE) {
      if (devices[i] || &selected == &model) status[i] = {devices[i] ? "ambiguous" : "missing"};
      continue;
    }
    if (!TestDevice(model, devices[i], status[i], motor, HapticUnit(gain))) return false;
    any = true;
  }
  return any;
}

std::string ControllerHidDiagnostics() {
  const auto scan = FindSticks(false, {}, true);
  return " detailed=1" + (scan.inventory.empty() ? std::string(" hid=none") : scan.inventory);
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
    if (kFlightStickModels[i].turtleBeach() && status[i].report_id)
      result += " output_id=" + std::to_string(status[i].report_id);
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
    pulses.Record(frame,published);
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

bool FlightStickPoll(const FlightStickModel& selected, bool enabled, const HapticsConfig& config, std::uint32_t di_product, bool muted) {
  const auto* sample = FlightStickForId(routing::pulse_id);
  if (!enabled && !sample) {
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
    const bool probe = std::any_of(std::begin(kFlightStickModels), std::end(kFlightStickModels), [&](const auto& model) {
      return model.modular() && config.sticks[&model - kFlightStickModels].enabled &&
          (routing::enabled.load() ? routing::plan.Find(model.id) >= 0 : Selected(selected, model));
    });
    {
      // Only this task owns the query handles and buffers. Never wait for USB on the control worker.
      const auto* mtp = FlightStickForId("moza-mtp");
      const auto slot = mtp - kFlightStickModels;
      const bool connect_mtp = !sticks[slot].active && config.sticks[slot].enabled &&
          (routing::enabled.load() ? routing::plan.Find(mtp->id) >= 0 : &selected == mtp);
      std::packaged_task<StickScan()> task([probe, previous = current.throttles, connect_mtp, slot] {
        auto scan = FindSticks(probe, previous);
        if (connect_mtp && scan.devices[slot] && scan.devices[slot] != INVALID_HANDLE_VALUE) {
          const auto port = OpenMtp(scan.mtp_status);
          if (port.file != INVALID_HANDLE_VALUE) scan.mtp.reset(port.file);
        }
        return scan;
      });
      pending_scan = task.get_future();
      discard_scan = false;
      try { std::thread(std::move(task)).detach(); }
      catch (const std::system_error&) {
        pending_scan={};
        current.inventory=" scan_error=thread-failed";
      }
    }
  }
  const auto& devices = current.devices;
  const float elapsed = static_cast<float>(now - last_poll);
  last_poll = now;
  AcquireSRWLockExclusive(&frame_lock);
  const auto poll=GetTickCount64();
  if (!enabled || routing::paused || muted) { pulses={}; latest={}; }
  const auto frame=pulses.Take(FfbSourceFresh(published!=0,poll,published) ? latest : HapticFrame{},poll);
  ReleaseSRWLockExclusive(&frame_lock);
  bool connected = false;
  for (std::size_t i = 0; i < std::size(sticks); ++i) {
    const auto& model = kFlightStickModels[i];
    const bool multi = routing::enabled.load();
    const int route_index=multi ? routing::plan.Find(model.id) : -1;
    if (multi ? route_index<0 : !Selected(selected, model)) continue;
    const auto& profile = config.sticks[i];
    auto& state = sticks[i];
    if (!profile.enabled || (!enabled && sample != &model)) {
      status[i] = {"disabled"};
      if (state.raw) state.Stop(model);
      continue;
    }
    if (const auto& throttle = current.throttles[i]; throttle.raw && (scan || state.active)) {
      const auto same_device = [&](std::string_view id) {
        std::uint16_t vendor{}, product{};
        return ExtractControllerVidPid(id, vendor, product) && vendor == model.vendor && product == throttle.product;
      };
      bool conflict = LOWORD(di_product) == model.vendor && HIWORD(di_product) == throttle.product;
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
        else if (model.mtp()) {
          status[i] = current.mtp_status;
          if (current.mtp) state.out = {current.mtp.release(), model.report_size};
        } else state.out = OpenStick(model, raw, status[i]);
      }
    }
    if (model.neo()) {
      if (!HotasNeoReady()) {
        if (state.active) { state.Stop(model); status[i] = {"sdk-disconnected"}; }
        continue;
      }
    } else if (state.out.file == INVALID_HANDLE_VALUE) continue;
    if (!state.active) {
      if (!model.neo()) {
        try { state.writer=std::make_unique<StickWriter>(state.out,model); }
        catch (const std::system_error&) {
          status[i]={"thread-failed"};
          state.Stop(model);
          continue;
        }
      }
      status[i] = {"connected", 0, state.out.report_id};
      state.active = connected = true;
      continue;
    }
    if (state.writer && state.writer->error) {
      status[i]={"write-failed",state.writer->error.load()};
      state.Stop(model);
      continue;
    }
    const bool silence=(muted || routing::paused) && sample!=&model;
    const bool flush=silence && !state.silenced;
    state.silenced=silence;
    const auto base_source=silence ? HapticFrame{} : multi ? routing::motor_frames[route_index][0] : frame;
    const auto grip_source=multi && !silence && !model.single() ? routing::motor_frames[route_index][1] : base_source;
    auto& levels = state.levels;
    const bool running = HapticNonzero(levels);
    state.limiter.SetConfig(config.comfort);
    const auto translated = TranslateStickFrame(model, profile, base_source, grip_source, levels, elapsed);
    // The mixer already limits added effects separately when native output is exempt.
    levels = config.comfort.apply_to_native ? state.limiter.Apply({}, translated, now) : translated;
    if (flush || running || HapticNonzero(levels) || sample == &model || state.sampling) {
      const auto& motors = routing::stick_levels[i];
      const int mode = routing::context;
      state.sampling = sample == &model;
      const auto pulse = routing::pulse.Pad(3);
      const float base = state.sampling ? pulse.low : levels.low * motors.gain(mode,0);
      const float grip = state.sampling ? (model.single() ? pulse.low : pulse.high) : levels.high * motors.gain(mode,model.single() ? 0 : 1);
      const float scale = model.originalVelocityOne() ? 250.0f : 255.0f;
      const auto encode=[scale](float v) { return static_cast<BYTE>(v>0 ? std::max(1.f,v*scale) : 0.f); };
      const BYTE a=encode(base);
      BYTE b=encode(grip);
      if (model.dragonRise() && b && b<16 && profile.grip.maximum>=16.f/255 &&
          (!config.comfort.enabled || config.comfort.peak_ceiling>=16.f/255) && !state.sampling) b=16;
      const bool sent=!model.neo() || HotasNeoWrite(grip);
      if (state.writer) state.writer->Send(a,b,muted || routing::paused || state.sampling);
      if (routing::trace.enabled)
        routing::trace.sticks[i]={HapticMaximum(base_source,grip_source),a,b,sent};
      if (!sent) {
        status[i] = {"write-failed", model.neo() ? ERROR_WRITE_FAULT : GetLastError()};
        state.Stop(model);
        continue;
      }
    }
    connected = true;
  }
  const char* output = routing::enabled.load() ? "multi" : selected.winwing() ? "winwing-hid" : selected.product == 0x3331 ? "speedlink-hid" : selected.pxn() ? "pxn-hid" :
                       selected.neo() ? "thrustmaster-sdk" : selected.mtp() ? "moza-serial" : "velocityone-hid";
  if (connected && !FlightStickRoute()) {
    AcquireSRWLockExclusive(&frame_lock);
    published = 0;
    pulses = {};
    ReleaseSRWLockExclusive(&frame_lock);
  }
  route.store(connected ? output : nullptr, std::memory_order_release);
  return connected;
}
}
