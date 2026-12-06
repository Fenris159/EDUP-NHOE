#include "controller.hpp"
#include "edtrace/gameinput_controller_id.hpp"
#include "edtrace/gameinput_release.hpp"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace nhoe {
namespace {
namespace gi = GameInput::v4;
struct ComRelease {
    template<class T> void operator()(T* value) const { value->Release(); }
};
using Device = std::unique_ptr<gi::IGameInputDevice, ComRelease>;
using Input = std::unique_ptr<gi::IGameInput, ComRelease>;
using Factory = HRESULT (WINAPI*)(REFIID, void**);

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

struct Row {
    gi::IGameInputDevice* device;
    edtrace::ControllerChoice choice;
};

template<class Visit>
void with_controllers(const fs::path& package, std::string_view checksum, Visit visit) {
    const auto factory = gameinput_factory(package, checksum);
    void* value = nullptr;
    const auto result = factory(gi::IID_IGameInput, &value);
    const Input input(static_cast<gi::IGameInput*>(value));
    if (FAILED(result) || !input) throw std::runtime_error("Windows could not start GameInput.");

    Snapshot snapshot;
    gi::GameInputCallbackToken token{};
    if (FAILED(input->RegisterDeviceCallback(nullptr, gi::GameInputKindGamepad, &snapshot, connected, &token)))
        throw std::runtime_error("Windows could not enumerate game controllers.");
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
        auto id = edtrace::GameInputControllerId(*device);
        if (id.empty()) continue;
        char label[256]{};
        device->GetDisplayName(sizeof(label), label);
        label[sizeof(label) - 1] = '\0';
        rows.push_back({device.get(), {std::move(id), *label ? label : "Game controller",
                         static_cast<unsigned>(device->GetSupportedRumbleMotors()) & 15u}});
    }
    std::vector<Row> selectable;
    for (const auto& row : rows) {
        if ((row.choice.motors & 3u) && std::count_if(rows.begin(), rows.end(), [&](const Row& other) {
            return row.choice.id == other.choice.id;
        }) == 1) selectable.push_back(row);
    }
    visit(selectable);
}
}

std::vector<edtrace::ControllerChoice> controllers(const fs::path& package, std::string_view checksum) {
    std::vector<edtrace::ControllerChoice> result;
    with_controllers(package, checksum, [&](const std::vector<Row>& rows) {
        result.reserve(rows.size());
        for (const auto& row : rows) result.push_back(row.choice);
    });
    return result;
}
ControllerTestResult test_controller(const fs::path& package, std::string_view checksum, std::string_view id) {
    require_game_stopped();
    ControllerTestResult result;
    with_controllers(package, checksum, [&](const std::vector<Row>& rows) {
        const Row* target = nullptr;
        if (id == "auto") {
            unsigned connected_count = 0, slot0_count = 0;
            const Row* sole = nullptr;
            const Row* slot0 = nullptr;
            for (const auto& row : rows) {
                if (!row.device->IsConnected()) continue;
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
        const gi::GameInputRumbleParams pulse{0.45f, 0.45f, target->choice.motors & 4u ? 0.6f : 0.f,
            target->choice.motors & 8u ? 0.6f : 0.f};
        target->device->SetRumbleState(&pulse);
        Sleep(450);
        const gi::GameInputRumbleParams stop{};
        target->device->SetRumbleState(&stop);
        result = {target->choice.id, target->choice.motors};
    });
    if (!result.motors) throw std::runtime_error("The selected controller is unavailable. Refresh the list.");
    return result;
}
}
