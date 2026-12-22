#include "controller.hpp"
#include "edtrace/steam_controller.hpp"
#include "edtrace/sdl_controller.hpp"
#include "edtrace/linux_ursa.hpp"
#include <SDL.h>
#include <chrono>
#include <ctime>
#include <stdexcept>

namespace nhoe {
bool detailed_device_logging() {
    std::error_code ec;
    const auto stamp = fs::last_write_time(cache_directory() / "device-logging",ec);
    return !ec && stamp > fs::file_time_type::clock::now() - std::chrono::hours(24);
}

bool set_detailed_device_logging(bool enabled, const fs::path& diagnostics) try {
    if (!diagnostics.empty()) {
        const auto runtime = diagnostics / "detailed-devices.enable";
        if (enabled) {
            fs::create_directory(diagnostics);
            atomic_write(runtime,{},false,true,true);
        }
        else fs::remove(runtime);
    }
    const auto marker = cache_directory() / "device-logging";
    if (enabled) {
        fs::create_directories(marker.parent_path());
        atomic_write(marker,{},false,true,true);
    } else fs::remove(marker);
    return true;
} catch (...) { return false; }

static void log_devices(const std::string& action, std::string_view versions) noexcept {
    try {
        const auto dir = cache_directory();
        fs::create_directories(dir);
        const Lock lock(dir / "installer-devices.lock");
        const auto path = dir / "installer-devices.log";
        const auto backup = dir / "installer-devices.log.1";
        const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24 * 30);
        for (const auto& file : {path, backup})
            if (plain_file(file) && fs::last_write_time(file) < cutoff) fs::remove(file);
        const auto now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        char stamp[32]{};
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S ", &local);
        const auto line = stamp + action + std::string(versions) + "\n";
        constexpr auto limit = 256 * 1024;
        if (plain_file(path) && fs::file_size(path) + line.size() > limit) fs::rename(path, backup);
        atomic_write(path, read_if_exists(path, limit).value_or("") + line, false, false, true);
    } catch (...) {}
}

void log_audio(const std::string& action, std::string_view versions) noexcept {
    log_devices(action, versions);
}

std::vector<edtrace::ControllerChoice> controllers(const fs::path&, std::string_view, std::string_view versions) {
    auto result = edtrace::SdlControllers();
    std::string diagnostics;
    edtrace::AppendSteamControllers(result, diagnostics);
    edtrace::AppendLinuxUrsaSticks(result, diagnostics);
    auto summary = "scan controllers=" + std::to_string(result.size()) + diagnostics;
    if (detailed_device_logging()) for (const auto& pad : result)
        summary += " output={name=" + pad.name + " motor_mask=" + std::to_string(pad.motors) + "}";
    log_devices(summary, versions);
    return result;
}
ControllerTestResult test_controller(const fs::path&, std::string_view, std::string_view id, std::string_view versions, int motor, float gain) try {
    require_game_stopped(GameCheck::TestPulse);
    if (edtrace::SteamMotorMask(id)) {
        const auto motors = edtrace::TestSteamController(id,motor,gain);
        if (!motors) throw std::runtime_error("Steam Controller unavailable or HID output rejected. Check the connection and refresh.");
        log_devices("test-sent id=" + std::string(id) + " motor_mask=" + std::to_string(motors), versions);
        return {std::string(id),motors};
    }
    std::string target(id);
    if (id == "auto") {
        const auto found = edtrace::SdlControllers();
        if (found.empty()) throw std::runtime_error("No connected controller found. Refresh the list.");
        if (found.size() != 1) throw std::runtime_error("Multiple controllers found. Select one from the list to test vibration.");
        target = found.front().id;
    }
    if (edtrace::IsLinuxControllerId(target) && edtrace::FlightStickForId(target)) {
        edtrace::LinuxUrsaOutput stick;
        if (!stick.Select(target)) {
            const auto& model = *edtrace::FlightStickForId(target);
            throw std::runtime_error(model.mtp() ? "Check the MTP USB serial port and close any other app using it."
                : model.linuxDriver() ? "Check USB input permissions and driver rumble support."
                : "Check the flight control connection and USB hidraw access.");
        }
        const auto mask = stick.MotorMask();
        if (motor >= 0 && (motor > 1 || !(mask & (1u << motor)))) throw std::runtime_error("This motor is unavailable.");
        const auto duration = motor < 0 ? 240u : edtrace::kMotorPulseMs;
        const float level = edtrace::HapticUnit(gain) * (motor < 0 ? 110.f / 255.f : 1.f);
        for (int i = 0; i < 2; ++i) {
            if (!(mask & (1u << i)) || (motor >= 0 && motor != i)) continue;
            if (i && motor < 0) SDL_Delay(200);
            const auto start = SDL_GetTicks();
            do {
                if (!stick.Apply({i ? 0.f : level, i ? level : 0.f}, duration))
                    throw std::runtime_error("The flight control rejected the vibration test.");
                SDL_Delay(20);
            } while (SDL_GetTicks()-start < duration);
            if (!stick.Apply({}, 0)) throw std::runtime_error("Could not stop the flight control vibration test.");
        }
        log_devices("test-sent id=" + target + " motor_mask=" + std::to_string(mask), versions);
        return {std::move(target), mask};
    }
    edtrace::SdlOutput output;
    if (!output.Select(target)) throw std::runtime_error("The selected controller is unavailable. Refresh the list.");
    if (motor >= 0 && !(output.MotorMask() & (1u << motor))) throw std::runtime_error("This motor is unavailable.");
    const auto pulse = [&](int i) { return motor < 0 || motor == i ? gain * (motor >= 0 ? 1.f : i < 2 ? .45f : .6f) : 0.f; };
    const auto duration = motor < 0 ? 450u : edtrace::kMotorPulseMs;
    const bool sent = output.Apply({pulse(0),pulse(1),pulse(2),pulse(3)}, duration);
    if (motor >= 0 && !(output.MotorMask() & (1u << motor))) {
        output.Apply({}, 0);
        throw std::runtime_error("This motor is unavailable.");
    }
    if (!sent) throw std::runtime_error("The controller rejected the vibration test.");
    SDL_Delay(duration);
    output.Apply({}, 0);
    log_devices("test-sent motor_mask=" + std::to_string(output.MotorMask()), versions);
    return {std::move(target), output.MotorMask()};
} catch (...) {
    log_devices("test-failed", versions);
    throw;
}
}
