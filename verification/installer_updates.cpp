#include "../installer/ui.hpp"
#include "../installer/controller.hpp"
#include "edtrace/haptics_config.hpp"
#include "edtrace/seat.hpp"
#include <iostream>

using namespace nhoe;

int main() try {
    const auto dir = executable_path().parent_path();
    const auto data = read(dir / "releases.json");
    auto chosen = select_release(data, "0.13.0", false, true);
    if (!chosen || chosen->version != "0.14.0" || chosen->sha256 != std::string(64, 'a'))
        throw std::runtime_error("Expected the newer stable installer with a digest.");
    std::cout << chosen->asset << '\n';
    if (select_release(data, "0.14.0", false, true))
        throw std::runtime_error("Selected a downgrade, preview or unverified installer.");
    chosen->version = "0.0.0";
    try {
        download_installer(*chosen);
        throw std::runtime_error("Accepted a downgrade.");
    } catch (const std::runtime_error& e) {
        if (std::string_view(e.what()) != "The installer is already current.") throw;
    }
    InstallStatus status;
    std::cout << device_versions(status, false, "") << '\n';
    std::cout << device_versions(status, true, "0.14.0") << '\n';
    status.proxy = "chain";
    std::cout << device_versions(status, true, "0.14.0") << '\n';
    status.receipt = true;
    status.version = "0.13.0";
    const auto versions = device_versions(status, true, "0.14.0");
    try {
        test_controller(dir / "missing.zip", {}, "invalid", versions);
        throw std::logic_error("Accepted an invalid controller.");
    } catch (const std::runtime_error&) {}
#ifdef _WIN32
    const auto logs = fs::temp_directory_path() / "EDRumbleRestoration";
#else
    const auto logs = cache_directory();
#endif
    const auto log = read(logs / "installer-devices.log");
    const auto record = log.rfind("test-failed");
    if (record == log.npos) throw std::runtime_error("Missing controller failure log.");
    std::cout << log.substr(log.find(" installer_version=", record));
    if (!portable_installer()) throw std::runtime_error("Writable installer not recognized.");
    {
        const auto tuning_dir = dir / "tuning-check";
        fs::create_directories(tuning_dir);
        atomic_write(tuning_dir / "nhoe.ini", "[OnFoot]\r\nEnabled=1\r\nStrength=72\r\n");
        std::vector<TuningSetting> items = {
            {"OnFoot", "Enabled", ""},
            {"OnFoot", "Strength", ""},
            {"Space", "Enabled", ""},
            {"SRV", "Strength", ""},
            {"Space", "FlightDynamics", ""},
            {"ShipCombat.Weapons", "TriggerStrength", ""},
        };
        read_tuning(tuning_dir, items);
        if (items[0].value != "1" || items[1].value != "72" ||
            items[2].value != "1" || items[3].value != "72" ||
            !items[4].value.empty() || !items[5].value.empty())
            throw std::runtime_error("read_tuning did not preserve inherited vs absent INI entries.");
        fs::remove_all(tuning_dir);
    }
    // Moving settings into the shipped nhoe.ini must not change what an older file does.
    for (const std::string old : {"", "[SCO]\nEnabled=0\n", "[OnFoot]\nEnabled=1\nStrength=45\n",
                                  "[OnFoot]\nEnabled=0\n[Space]\nEnabled=1\nStrength=20\n[ShipCombat]\nEnabled=1\n",
                                  "[OnFoot]\nEnabled=1\n[SRV]\nEnabled=0\n[Space]\nManifestScanner=100\n"}) {
        const auto upgraded = upgrade_config(read(dir / "nhoe.ini"), old);
        const auto before = edtrace::ParseHapticsConfigIni(old.data(), old.size());
        const auto after = edtrace::ParseHapticsConfigIni(upgraded.data(), upgraded.size());
        const auto levels = [](const edtrace::HapticsConfig& c) {
            const auto foot = c.EffectiveOnFootScales();
            const auto weapons = c.EffectiveShipWeaponScales();
            return std::vector<float>{foot.onfoot_group_scale, foot.space_group_scale, foot.srv_group_scale,
                foot.ship_shield_group_scale, foot.footsteps, foot.manifest_scanner, foot.flight_dynamics,
                weapons.master_scale, weapons.trigger_strength, weapons.beam_lasers, c.EffectiveScoScales().master_scale,
                c.native.strength, c.comfort.peak_ceiling, c.ffb.strength};
        };
        if (levels(before) != levels(after)) throw std::runtime_error("Upgraded settings changed feedback levels: " + old);
    }
    {
        // Seat & audio shaker minimum-version gating (0.19.0 / 0.19.1 / 0.19.3)
        if (!seat_minimum_version("off").empty())
            throw std::runtime_error("off seat profile should not require a minimum version.");
        edtrace::seat::Profile v1{};
        v1.model = edtrace::seat::HF8;
        v1.gain = 25;
        v1.zones = "PPPPBBBB";
        v1.id = "hf8-id";
        if (seat_minimum_version(v1.Encode()) != "0.19.0")
            throw std::runtime_error("v1 single seat should require 0.19.0.");
        v1.motors.activity[0][0] = 50;
        if (seat_minimum_version(v1.Encode()) != "0.19.1")
            throw std::runtime_error("seat with per-motor tuning should require 0.19.1.");
        edtrace::seat::Profile v2{};
        v2.model = edtrace::seat::Custom;
        v2.gain = 10;
        v2.zones = "XXXAXXXX";
        v2.id = "lfe-dac";
        v2.shared = true;
        v2.layout = "LRCWBDST";
        v2.locations = "00030000";
        v2.activity = {100, 100, 0};
        if (seat_minimum_version(v2.Encode()) != "0.19.3")
            throw std::runtime_error("v2 shared audio shaker should require 0.19.3.");
        edtrace::seat::Profile plain1 = v1;
        plain1.motors = {};
        edtrace::seat::Profile plain2 = plain1;
        plain2.id = "hf8-id-2";
        if (seat_minimum_version(edtrace::seat::EncodeOutputs({plain1, plain2})) != "0.19.3")
            throw std::runtime_error("multi-output seat profile should require 0.19.3.");
    }
    try {
        restart_installer(read(dir / "candidate"), "0.13.0-preview.2");
    } catch (const std::runtime_error& e) {
        std::cout << e.what() << '\n';
        return 0;
    }
    throw std::runtime_error("Started an invalid replacement.");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
