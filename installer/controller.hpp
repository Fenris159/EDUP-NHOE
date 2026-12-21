#pragma once

#include "installer.hpp"
#include "edtrace/controller_choice.hpp"

namespace nhoe {
void log_audio(const std::string& action, std::string_view versions) noexcept;
bool detailed_device_logging();
bool set_detailed_device_logging(bool enabled, const fs::path& diagnostics);
inline std::string device_versions(const InstallStatus& status, bool selected, const std::string& package) {
    return std::string(" installer_version=" NHOE_INSTALLER_VERSION " mod_version=") +
           (!selected ? "none" : status.receipt ? status.version :
            !status.proxy.empty() || status.foreign ? "unmanaged" : "not-installed") +
           " package_version=" + (package.empty() ? "none" : package);
}
struct ControllerTestResult {
    std::string id;
    unsigned motors = 0;
};
std::vector<edtrace::ControllerChoice> controllers(const fs::path& package, std::string_view checksum, std::string_view versions);
ControllerTestResult test_controller(const fs::path& package, std::string_view checksum, std::string_view id, std::string_view versions, int motor = -1, float gain = 1);
}
