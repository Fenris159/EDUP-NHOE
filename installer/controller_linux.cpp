#include "controller.hpp"
#include "edtrace/sdl_controller.hpp"
#include <SDL.h>
#include <chrono>
#include <ctime>
#include <stdexcept>

namespace nhoe {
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

std::vector<edtrace::ControllerChoice> controllers(const fs::path&, std::string_view, std::string_view versions) {
    auto result = edtrace::SdlControllers();
    log_devices("scan controllers=" + std::to_string(result.size()), versions);
    return result;
}
ControllerTestResult test_controller(const fs::path&, std::string_view, std::string_view id, std::string_view versions) try {
    require_game_stopped();
    std::string target(id);
    if (id == "auto") {
        const auto found = edtrace::SdlControllers();
        if (found.empty()) throw std::runtime_error("No connected controller found. Refresh the list.");
        if (found.size() != 1) throw std::runtime_error("Multiple controllers found. Select one from the list to test vibration.");
        target = found.front().id;
    }
    edtrace::SdlOutput output;
    if (!output.Select(target)) throw std::runtime_error("The selected controller is unavailable. Refresh the list.");
    const bool sent = output.Apply({0.45f, 0.45f, 0.6f, 0.6f}, 450);
    if (!sent) throw std::runtime_error("The controller rejected the vibration test.");
    SDL_Delay(450);
    log_devices("test-sent motor_mask=" + std::to_string(output.MotorMask()), versions);
    return {std::move(target), output.MotorMask()};
} catch (...) {
    log_devices("test-failed", versions);
    throw;
}
}
