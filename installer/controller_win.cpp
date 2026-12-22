#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif

#include "controller.hpp"
#include "edtrace/steam_controller.hpp"
#include "edtrace/dinput_ffb.hpp"
#include "edtrace/ffb_mapping.hpp"
#include "edtrace/gameinput_controller_id.hpp"
#include "edtrace/gameinput_release.hpp"
#include "edtrace/flight_stick.hpp"
#include "edtrace/device_log.hpp"
#include <cstdio>

#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace nhoe {
bool detailed_device_logging() {
    std::error_code ec;
    const auto temp = fs::temp_directory_path(ec);
    return !ec && edtrace::DetailedDeviceLogging((temp / "EDRumbleRestoration").native());
}

bool set_detailed_device_logging(bool enabled, const fs::path&) {
    std::error_code ec;
    const auto temp = fs::temp_directory_path(ec);
    if (ec) return false;
    const auto dir = temp / "EDRumbleRestoration";
    fs::create_directory(dir, ec);
    if (ec || (GetFileAttributesW(dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    const auto marker = dir.native() + edtrace::detail_marker;
    if (!DeleteFileW(marker.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    if (!enabled) return true;
    HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

namespace {
namespace gi = GameInput::v4;

void log_devices(std::string_view action, std::string_view id = {}, unsigned motors = 0,
                 bool scan = false, std::string_view versions = {}) noexcept {
    try {
        const auto dir = fs::temp_directory_path() / "EDRumbleRestoration";
        fs::create_directory(dir);
        if (GetFileAttributesW(dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return;
        if (scan) {
            const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24 * 30);
            for (const auto* name : {"installer-devices.log", "installer-devices.log.1"}) {
                const auto file = dir / name;
                std::error_code ec;
                if (fs::is_regular_file(fs::symlink_status(file, ec)) &&
                    fs::last_write_time(file, ec) < cutoff && !ec) fs::remove(file, ec);
            }
        }
        SYSTEMTIME t{};
        GetLocalTime(&t);
        char stamp[40];
        std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02u %02u:%02u:%02u ",
                      t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        std::string line = stamp + std::string(action);
        const auto* stick = edtrace::FlightStickForId(id);
        if (!id.empty()) {
            line += " device=";
            line += edtrace::SteamMotorMask(id) ? std::string(id) : stick ? stick->id : id == "auto" ? "auto" : edtrace::IsDirectInputFfbId(id) ?
                "directinput-ffb" : edtrace::IsGameInputFfbId(id) ? "gameinput-ffb" : "gamepad";
            std::uint16_t vid{}, pid{};
            if (edtrace::ExtractControllerVidPid(id, vid, pid)) {
                char usb[32];
                std::snprintf(usb, sizeof(usb), " vid:pid=%04x:%04x", unsigned(vid), unsigned(pid));
                line += usb;
            }
            line += " motor_mask=" + std::to_string(motors);
        }
        line += versions;
        if (scan || (stick && action != "available")) line += edtrace::FlightStickDiagnostics();
        if (scan && edtrace::DetailedDeviceLogging(dir.native())) line += edtrace::ControllerHidDiagnostics();
        edtrace::AppendDeviceLog((dir / "installer-devices.log").native(), {}, line + "\n");
    } catch (...) {}
}

struct ComRelease {
    template<class T> void operator()(T* value) const { value->Release(); }
};
using Device = std::unique_ptr<gi::IGameInputDevice, ComRelease>;
using Input = std::unique_ptr<gi::IGameInput, ComRelease>;
using FfbEffect = std::unique_ptr<gi::IGameInputForceFeedbackEffect, ComRelease>;
using Factory = HRESULT (WINAPI*)(REFIID, void**);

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

struct ModuleRelease {
    void operator()(HMODULE mod) const { if (mod) FreeLibrary(mod); }
};
using ScopedModule = std::unique_ptr<std::remove_pointer_t<HMODULE>, ModuleRelease>;
using DirectInput = std::unique_ptr<IDirectInput8W, ComRelease>;
using DirectInputDevice = std::unique_ptr<IDirectInputDevice8W, ComRelease>;
using DirectInputEffect = std::unique_ptr<IDirectInputEffect, ComRelease>;

struct LoadedDirectInput {
    ScopedModule module;
    DirectInput api;
};

LoadedDirectInput load_directinput() {
    std::array<wchar_t, 32768> system_dir{};
    const UINT n = GetSystemDirectoryW(system_dir.data(), static_cast<UINT>(system_dir.size()));
    if (!n || n >= system_dir.size()) throw std::runtime_error("Windows system directory unavailable.");
    const std::wstring path = std::wstring(system_dir.data(), n) + L"\\dinput8.dll";
    ScopedModule module(LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!module) throw std::runtime_error("Windows could not load DirectInput 8.");
    const auto raw = GetProcAddress(module.get(), "DirectInput8Create");
    if (!raw) throw std::runtime_error("DirectInput8Create was not found in system dinput8.dll.");
    edtrace::DInput8CreateFn create = nullptr;
    std::memcpy(&create, &raw, sizeof(create));
    void* value = nullptr;
    const HRESULT hr = create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, kIidDirectInput8W, &value, nullptr);
    DirectInput api(static_cast<IDirectInput8W*>(value));
    if (FAILED(hr) || !api) throw std::runtime_error("Windows could not initialize DirectInput 8.");
    return {std::move(module), std::move(api)};
}

std::string wide_to_utf8(const wchar_t* text) {
    if (!text || !*text) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<std::size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

BOOL CALLBACK enum_dinput_ffb_cb(LPCDIDEVICEINSTANCEW inst, LPVOID context) {
    if (!inst || !context) return DIENUM_STOP;
    auto* list = static_cast<std::vector<edtrace::ControllerChoice>*>(context);
    auto id = edtrace::EncodeDirectInputFfbId(inst->guidInstance);
    if (id.empty()) return DIENUM_CONTINUE;
    auto name = wide_to_utf8(inst->tszProductName);
    if (name.empty()) name = wide_to_utf8(inst->tszInstanceName);
    if (name.empty()) name = "Force Feedback controller";
    try {
        const auto usb = edtrace::DirectInputUsbProduct(inst->guidProduct);
        list->push_back({std::move(id), std::move(name), edtrace::kControllerMotorFfb, LOWORD(usb), HIWORD(usb)});
    } catch (...) {
        return DIENUM_STOP;
    }
    return DIENUM_CONTINUE;
}

std::vector<edtrace::ControllerChoice> enumerate_dinput_ffb() {
    std::vector<edtrace::ControllerChoice> result;
    try {
        auto di = load_directinput();
        const auto hr = di.api->EnumDevices(DI8DEVCLASS_GAMECTRL, enum_dinput_ffb_cb, &result,
                                            DIEDFL_ATTACHEDONLY | DIEDFL_FORCEFEEDBACK);
        if (FAILED(hr)) log_devices("directinput-enumeration-failed error=" + std::to_string(hr));
        else if (detailed_device_logging()) log_devices("directinput ffb_devices=" + std::to_string(result.size()));
    } catch (...) {
        log_devices("directinput-init-failed");
        return {};
    }
    return result;
}

HWND installer_foreground_window() {
    const DWORD self_pid = GetCurrentProcessId();
    const HWND fg = GetForegroundWindow();
    if (!fg) return nullptr;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid != self_pid) return nullptr;
    const HWND root = GetAncestor(fg, GA_ROOT);
    return root ? root : fg;
}

struct AxisCollector {
    DWORD x_type = 0, y_type = 0;
    bool has_x = false, has_y = false;
    std::array<DWORD, 2> fallback{};
    unsigned fallback_count = 0;
};

BOOL CALLBACK enum_actuator_axes(LPCDIDEVICEOBJECTINSTANCEW obj, LPVOID context) {
    if (!obj || !context) return DIENUM_STOP;
    auto* collector = static_cast<AxisCollector*>(context);
    if (!(obj->dwFlags & DIDOI_FFACTUATOR) && !(obj->dwType & DIDFT_FFACTUATOR)) return DIENUM_CONTINUE;
    if (std::memcmp(&obj->guidType, &kGuidXAxis, sizeof(GUID)) == 0 && !collector->has_x) {
        collector->x_type = obj->dwType;
        collector->has_x = true;
    } else if (std::memcmp(&obj->guidType, &kGuidYAxis, sizeof(GUID)) == 0 && !collector->has_y) {
        collector->y_type = obj->dwType;
        collector->has_y = true;
    } else if (collector->fallback_count < collector->fallback.size()) {
        collector->fallback[collector->fallback_count++] = obj->dwType;
    }
    return (collector->has_x && collector->has_y) ? DIENUM_STOP : DIENUM_CONTINUE;
}

ControllerTestResult test_dinput_ffb(std::string_view id) {
    GUID guid{};
    if (!edtrace::DecodeDirectInputFfbId(id, guid))
        throw std::runtime_error("Choose a valid Force Feedback controller.");
    const HWND hwnd = installer_foreground_window();
    if (!hwnd) throw std::runtime_error("Bring the installer window to the foreground before testing Force Feedback.");
    auto di = load_directinput();
    IDirectInputDevice8W* raw_dev = nullptr;
    if (FAILED(di.api->CreateDevice(guid, &raw_dev, nullptr)) || !raw_dev)
        throw std::runtime_error("The selected Force Feedback controller is unavailable. Refresh the list.");
    DirectInputDevice dev(raw_dev);
    if (FAILED(dev->SetDataFormat(&kFfbDataFormat)))
        throw std::runtime_error("Could not configure Force Feedback data format on this controller.");
    AxisCollector collector{};
    if (FAILED(dev->EnumObjects(enum_actuator_axes, &collector, DIDFT_AXIS | DIDFT_FFACTUATOR)))
        throw std::runtime_error("Could not inspect Force Feedback axes on this controller.");
    std::array<DWORD, 2> axes{};
    unsigned axis_count = 0;
    if (collector.has_x) axes[axis_count++] = collector.x_type;
    if (collector.has_y) axes[axis_count++] = collector.y_type;
    for (unsigned i = 0; i < collector.fallback_count && axis_count < 2; ++i) axes[axis_count++] = collector.fallback[i];
    if (!axis_count)
        throw std::runtime_error("This DirectInput device does not expose any Force Feedback actuator axes.");
    if (FAILED(dev->SetCooperativeLevel(hwnd, DISCL_EXCLUSIVE | DISCL_FOREGROUND)))
        throw std::runtime_error("Could not obtain exclusive foreground Force Feedback access. Keep the installer focused.");
    const HRESULT acq = dev->Acquire();
    if (FAILED(acq)) {
        if (acq == DIERR_OTHERAPPHASPRIO)
            throw std::runtime_error("Another application has exclusive control of this Force Feedback controller.");
        throw std::runtime_error("Could not acquire this Force Feedback controller.");
    }
    LONG directions[2] = {axis_count >= 2 ? 1 : 0, axis_count >= 2 ? 1 : 0};
    DIDEVICEINSTANCEW info{};
    info.dwSize = sizeof(info);
    const auto usb = SUCCEEDED(dev->GetDeviceInfo(&info)) ? edtrace::DirectInputUsbProduct(info.guidProduct) : 0;
    const float strength = edtrace::FfbTestStrength(LOWORD(usb), HIWORD(usb));
    DIPERIODIC periodic{edtrace::FfbDirectInputMagnitude(strength), 0, 0, edtrace::FfbDirectInputPeriodUs(20.0f)};
    DIEFFECT eff{};
    eff.dwSize = sizeof(DIEFFECT);
    eff.dwFlags = DIEFF_OBJECTIDS | DIEFF_CARTESIAN;
    eff.dwDuration = 350000;
    eff.dwGain = DI_FFNOMINALMAX;
    eff.dwTriggerButton = DIEB_NOTRIGGER;
    eff.cAxes = axis_count;
    eff.rgdwAxes = axes.data();
    eff.rglDirection = directions;
    eff.cbTypeSpecificParams = sizeof(DIPERIODIC);
    eff.lpvTypeSpecificParams = &periodic;
    IDirectInputEffect* raw_effect = nullptr;
    if (FAILED(dev->CreateEffect(kGuidSine, &eff, &raw_effect, nullptr)) || !raw_effect) {
        dev->Unacquire();
        throw std::runtime_error("This controller rejected a periodic sine Force Feedback effect.");
    }
    DirectInputEffect effect(raw_effect);
    const HRESULT started = effect->Start(1, 0);
    if (FAILED(started)) {
        dev->Unacquire();
        throw std::runtime_error("Could not start the Force Feedback test pulse.");
    }
    Sleep(350);
    effect->Stop();
    effect.reset();
    dev->Unacquire();
    return {std::string(id), edtrace::kControllerMotorFfb};
}

// Keep the verified runtime loaded for the life of the installer. Its provider
// may still have background threads after the IGameInput session ends.
Factory gameinput_factory(const fs::path& package, std::string_view checksum) {
    static Factory factory = nullptr;
    if (factory) return factory;
    const auto payload = load_payload(package, checksum);
    const auto& runtime = payload.files.at("GameInputRedist.dll");
    const auto& helper = payload.files.at("GameInputRawInputProxy.exe");
    if (digest(runtime) != edtrace::gameinput_runtime_sha256 || digest(helper) != edtrace::gameinput_helper_sha256)
        throw std::runtime_error("Choose a current release package to detect controllers.");

    const auto cache = cache_directory();
    fs::create_directories(cache);
    const auto folder = contained(cache, std::string("controller-runtime/") + edtrace::gameinput_runtime_sha256);
    fs::create_directories(folder);
    const Lock lock(contained(folder, "runtime.lock"));
    const auto path = contained(folder, "GameInputRedist.dll");
    const auto proxy = contained(folder, "GameInputRawInputProxy.exe");
    const auto ensure = [](const fs::path& path, std::string_view bytes, std::string_view expected) {
        if (!plain_file(path) || digest_file(path) != expected) atomic_write(path, bytes);
        if (digest_file(path) != expected) throw std::runtime_error("The cached GameInput runtime changed.");
    };
    ensure(path, runtime, edtrace::gameinput_runtime_sha256);
    ensure(proxy, helper, edtrace::gameinput_helper_sha256);
    const auto existing = GetModuleHandleW(L"GameInputRedist.dll");
    if (existing) {
        wchar_t loaded[32768]{};
        const auto length = GetModuleFileNameW(existing, loaded, static_cast<DWORD>(std::size(loaded)));
        if (!length || length >= std::size(loaded) || digest_file(loaded) != edtrace::gameinput_runtime_sha256)
            throw std::runtime_error("A different GameInput runtime is already loaded in the installer.");
    }
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto initialize = module ? GetProcAddress(module, "GameInputInitialize") : nullptr;
    if (!initialize) {
        if (module) FreeLibrary(module);
        throw std::runtime_error("Windows could not load the bundled GameInput runtime.");
    }
    std::memcpy(&factory, &initialize, sizeof(factory));
    return factory;
}

struct Snapshot {
    using Clock = std::chrono::steady_clock;
    std::mutex lock;
    std::condition_variable changed;
    std::vector<Device> devices;
    Clock::time_point last_event{};
    bool failed = false;
};

void CALLBACK connected(gi::GameInputCallbackToken, void* context, gi::GameInputDeviceEvent event,
                        gi::IGameInputDevice* device) {
    auto& snapshot = *static_cast<Snapshot*>(context);
    std::lock_guard<std::mutex> guard(snapshot.lock);
    auto& devices = snapshot.devices;
    const auto existing = std::find_if(devices.begin(), devices.end(), [&](const Device& v) { return v.get() == device; });
    if (event == gi::GameInputDeviceEventConnected && existing == devices.end()) {
        device->AddRef();
        Device owned(device);
        try { devices.push_back(std::move(owned)); }
        catch (...) { snapshot.failed = true; }
    } else if (event == gi::GameInputDeviceEventDisconnected && existing != devices.end()) {
        devices.erase(existing);
    } else {
        return;
    }
    snapshot.last_event = Snapshot::Clock::now();
    snapshot.changed.notify_one();
}

struct FfbMotorPick {
    bool supported = false;
    std::uint32_t motor_index = 0;
    std::uint32_t axis_mask = 0;
    gi::GameInputForceFeedbackEffectKind kind = gi::GameInputForceFeedbackSineWave;
};

FfbMotorPick inspect_gameinput_ffb(gi::IGameInputDevice& device) {
    const auto count = device.GetForceFeedbackMotorCount();
    if (!count) return {};
    std::array<gi::GameInputForceFeedbackMotorInfo, 8> infos{};
    const auto limit = std::min<std::uint32_t>(count, static_cast<std::uint32_t>(infos.size()));
    const auto reported = std::min(limit, device.GetForceFeedbackMotorInfo(limit, infos.data()));
    for (std::uint32_t i = 0; i < reported; ++i) {
        const auto axes = static_cast<std::uint32_t>(infos[i].supportedAxes);
        if (!axes) continue;
        if (infos[i].isSineWaveEffectSupported) return {true, i, axes, gi::GameInputForceFeedbackSineWave};
        if (infos[i].isTriangleWaveEffectSupported) return {true, i, axes, gi::GameInputForceFeedbackTriangleWave};
        if (infos[i].isSquareWaveEffectSupported) return {true, i, axes, gi::GameInputForceFeedbackSquareWave};
    }
    return {};
}

struct Row {
    gi::IGameInputDevice* device = nullptr;
    edtrace::ControllerChoice choice;
    FfbMotorPick ffb{};
};

template<class Visit>
void with_controllers(const fs::path& package, std::string_view checksum, Visit visit) {
    const bool detailed = detailed_device_logging();
    const auto factory = gameinput_factory(package, checksum);
    void* value = nullptr;
    const auto result = factory(gi::IID_IGameInput, &value);
    const Input input(static_cast<gi::IGameInput*>(value));
    if (FAILED(result) || !input) {
        if (detailed) log_devices("gameinput-start-failed error=" + std::to_string(result));
        throw std::runtime_error("Windows could not start GameInput.");
    }

    Snapshot snapshot;
    gi::GameInputCallbackToken token{};
    const auto registration = input->RegisterDeviceCallback(nullptr, edtrace::kGameInputControllerKinds, &snapshot, connected, &token);
    if (FAILED(registration)) {
        if (detailed) log_devices("gameinput-enumeration-failed error=" + std::to_string(registration));
        throw std::runtime_error("Windows could not enumerate game controllers.");
    }
    // v4 has no end-of-enumeration callback. Allow a cold provider to start,
    // then wait for the initial callbacks to settle, within a fixed bound.
    {
        std::unique_lock<std::mutex> lock(snapshot.lock);
        const auto deadline = Snapshot::Clock::now() + std::chrono::milliseconds(2500);
        while (!snapshot.failed) {
            const auto quiet = snapshot.last_event == Snapshot::Clock::time_point{} ? deadline :
                std::min(deadline, snapshot.last_event + std::chrono::milliseconds(350));
            if (Snapshot::Clock::now() >= quiet) break;
            snapshot.changed.wait_until(lock, quiet);
        }
    }
    input->UnregisterCallback(token);
    if (snapshot.failed) throw std::runtime_error("Could not read the list of connected controllers.");

    std::vector<Row> rows;
    for (const auto& device : snapshot.devices) {
        if (!device->IsConnected()) continue;
        char label[256]{};
        device->GetDisplayName(sizeof(label), label);
        label[sizeof(label) - 1] = '\0';
        const std::string display = *label ? label : "Game controller";
        const auto rumble_id = edtrace::GameInputControllerId(*device);
        const auto rumble_motors = static_cast<unsigned>(device->GetSupportedRumbleMotors()) & 15u;
        if (!rumble_id.empty() && (rumble_motors & 3u)) {
            rows.push_back({device.get(), {rumble_id, display, rumble_motors}, {}});
        }
        const auto ffb = inspect_gameinput_ffb(*device);
        if (detailed) {
            char details[192];
            std::uint32_t slot = 0;
            const bool assigned = device->GetXInputDeviceIndex(&slot);
            std::snprintf(details, sizeof(details),
                "gameinput vid:pid=%04x:%04x slot=%d motor_mask=%u ffb_motors=%u periodic_ffb=%u has_id=%u",
                unsigned(device->GetVendorId()), unsigned(device->GetProductId()), assigned ? int(slot) : -1,
                rumble_motors, unsigned(device->GetForceFeedbackMotorCount()), unsigned(ffb.supported), unsigned(!rumble_id.empty()));
            log_devices(details);
        }
        if (ffb.supported) {
            const auto ffb_id = edtrace::GameInputFfbControllerId(*device);
            if (!ffb_id.empty()) {
                rows.push_back({device.get(), {ffb_id, display, edtrace::kControllerMotorFfb, device->GetVendorId(), device->GetProductId()}, ffb});
            }
        }
    }
    std::vector<Row> selectable;
    for (const auto& row : rows) {
        if (std::count_if(rows.begin(), rows.end(), [&](const Row& other) {
            return row.choice.id == other.choice.id;
        }) == 1) selectable.push_back(row);
    }
    if (detailed) log_devices("gameinput connected=" + std::to_string(snapshot.devices.size()) +
        " outputs=" + std::to_string(selectable.size()) + " ambiguous=" + std::to_string(rows.size() - selectable.size()));
    visit(selectable);
}
}

void log_audio(const std::string& action, std::string_view versions) noexcept {
    log_devices(action, {}, 0, false, versions);
}

std::vector<edtrace::ControllerChoice> controllers(const fs::path& package, std::string_view checksum, std::string_view versions) {
    std::vector<edtrace::ControllerChoice> result;
    std::exception_ptr gi_failure;
    try {
        with_controllers(package, checksum, [&](const std::vector<Row>& rows) {
            result.reserve(rows.size());
            for (const auto& row : rows) result.push_back(row.choice);
        });
    } catch (...) {
        gi_failure = std::current_exception();
    }
    std::string steam;
    edtrace::AppendSteamControllers(result,steam);
    if (!steam.empty()) log_devices("scan"+steam,{},0,false,versions);
    auto di_devices = enumerate_dinput_ffb();
    for (auto& choice : di_devices) {
        result.push_back(std::move(choice));
    }
    unsigned winwing_count = 0;
    const auto available = edtrace::FlightStickAvailability();
    for (std::size_t i = 0; i < available.size(); ++i) {
        if (!available[i]) continue;
        const auto& model = edtrace::kFlightStickModels[i];
        if (model.winwing()) ++winwing_count;
        result.push_back({model.id, std::string(model.name) + (model.neo() ? " - experimental SDK" : " - experimental USB"), model.motors()});
    }
    if (winwing_count)
        result.push_back({edtrace::kWinwingAll.id, std::string(edtrace::kWinwingAll.name) + " - experimental USB", 0});
    log_devices(gi_failure ? "scan gameinput=failed" : "scan gameinput=ok", {}, 0, true, versions);
    if (result.empty()) log_devices("no-compatible-output");
    for (const auto& choice : result) log_devices("available", choice.id, choice.motors);
    if (result.empty() && gi_failure) std::rethrow_exception(gi_failure);
    return result;
}

static ControllerTestResult send_test(const fs::path& package, std::string_view checksum, std::string_view id, int motor, float gain) {
    require_game_stopped(GameCheck::TestPulse);
    if (edtrace::SteamMotorMask(id)) {
        const auto motors = edtrace::TestSteamController(id,motor,gain);
        if (!motors) throw std::runtime_error("Steam Controller unavailable or HID output rejected. Check the connection and refresh.");
        return {std::string(id),motors};
    }
    if (const auto* model = edtrace::FlightStickForId(id)) {
        if (!edtrace::FlightStickTest(*model,motor,gain))
            throw std::runtime_error(model->neo() ? "NEO test failed. Check the TFHT driver and green PC mode LED, then close the Thrustmaster control panel and refresh."
                : model->winwing() ? "WINWING test failed. Disable SimAppPro vibration, check the USB connection and refresh."
                : model->mtp() ? "MTP test failed. Close MOZA Cockpit and check the throttle USB serial port, then refresh."
                : model->product == 0x3331 ? "Phantom Hawk test failed. Check the USB connection and refresh."
                : model->pxn() ? "PXN test failed. Check the vibration switch and USB connection, then refresh."
                : "VelocityOne test failed. Connect one matching stick in PC mode and refresh.");
        return {std::string(id), model == &edtrace::kWinwingAll ? 0u : model->motors()};
    }
    if (edtrace::IsDirectInputFfbId(id)) {
        return test_dinput_ffb(id);
    }
    ControllerTestResult result;
    with_controllers(package, checksum, [&](const std::vector<Row>& rows) {
        const Row* target = nullptr;
        if (id == "auto") {
            unsigned connected_count = 0, slot0_count = 0;
            const Row* sole = nullptr;
            const Row* slot0 = nullptr;
            for (const auto& row : rows) {
                if (!row.device->IsConnected() || !edtrace::IsGameInputRumbleId(row.choice.id)) continue;
                ++connected_count;
                sole = &row;
                std::uint32_t index = 99;
                if (row.device->GetXInputDeviceIndex(&index) && index == 0) {
                    ++slot0_count;
                    slot0 = &row;
                }
            }
            if (slot0_count == 1) target = slot0;
            else if (connected_count == 0) throw std::runtime_error("No connected controller found. Refresh the list.");
            else if (connected_count == 1) target = sole;
            else throw std::runtime_error("Multiple controllers found. Select one from the list to test vibration.");
        } else {
            for (const auto& row : rows) {
                if (row.choice.id == id && row.device->IsConnected()) {
                    target = &row;
                    break;
                }
            }
        }
        if (!target) return;
        if (edtrace::IsGameInputFfbId(target->choice.id)) {
            if (!target->device->IsForceFeedbackMotorPoweredOn(target->ffb.motor_index))
                throw std::runtime_error("The Force Feedback motor is powered off.");
            gi::GameInputForceFeedbackParams params{};
            params.kind = target->ffb.kind;
            gi::GameInputForceFeedbackPeriodicParams periodic{};
            periodic.envelope.sustainDuration = 350000;
            periodic.envelope.attackGain = 1.0f;
            periodic.envelope.sustainGain = 1.0f;
            periodic.envelope.releaseGain = 1.0f;
            periodic.envelope.playCount = 1;
            const float strength = edtrace::FfbTestStrength(target->device->GetVendorId(), target->device->GetProductId());
            const auto axes = edtrace::MapFfbAxes(target->ffb.axis_mask, strength);
            periodic.magnitude = {axes.linear_x, axes.linear_y, axes.linear_z,
                                  axes.angular_x, axes.angular_y, axes.angular_z, axes.normal};
            periodic.frequency = 20.0f;
            switch (params.kind) {
                case gi::GameInputForceFeedbackTriangleWave: params.data.triangleWave = periodic; break;
                case gi::GameInputForceFeedbackSquareWave: params.data.squareWave = periodic; break;
                default: params.data.sineWave = periodic; break;
            }
            gi::IGameInputForceFeedbackEffect* raw_effect = nullptr;
            if (FAILED(target->device->CreateForceFeedbackEffect(target->ffb.motor_index, &params, &raw_effect)) || !raw_effect)
                throw std::runtime_error("This controller rejected a periodic Force Feedback effect.");
            FfbEffect effect(raw_effect);
            effect->SetState(gi::GameInputFeedbackRunning);
            Sleep(350);
            effect->SetState(gi::GameInputFeedbackStopped);
            result = {target->choice.id, edtrace::kControllerMotorFfb};
            return;
        }
        if (motor >= 0 && !(target->choice.motors & (1u << motor))) throw std::runtime_error("This motor is unavailable.");
        const auto level = [&](int i) { return (motor < 0 || motor == i) && (target->choice.motors & (1u << i))
            ? gain * (motor >= 0 ? 1.f : i < 2 ? .45f : .6f) : 0.f; };
        const gi::GameInputRumbleParams pulse{level(0),level(1),level(2),level(3)};
        target->device->SetRumbleState(&pulse);
        Sleep(motor < 0 ? 450 : edtrace::kMotorPulseMs);
        const gi::GameInputRumbleParams stop{};
        target->device->SetRumbleState(&stop);
        result = {target->choice.id, target->choice.motors};
    });
    if (!result.motors) throw std::runtime_error("The selected controller is unavailable. Refresh the list.");
    return result;
}

ControllerTestResult test_controller(const fs::path& package, std::string_view checksum, std::string_view id, std::string_view versions, int motor, float gain) {
    try {
        auto result = send_test(package, checksum, id, motor, gain);
        log_devices("test-sent", result.id, result.motors, false, versions);
        return result;
    } catch (...) {
        log_devices("test-failed", id, 0, false, versions);
        throw;
    }
}
}
