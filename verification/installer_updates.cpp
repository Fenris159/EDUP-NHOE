#include "../installer/ui.hpp"
#include "../installer/controller.hpp"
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
